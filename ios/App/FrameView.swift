import PhotosUI
import SwiftUI

/// One frame: what it shows now, its photos, and the way to add more.
struct FrameView: View {
    @StateObject private var session: Session
    private let forgotten: () -> Void
    private let pairAgain: () -> Void

    @State private var picked: [PhotosPickerItem] = []
    @State private var importing: [PhotosPickerItem]?
    @State private var showSettings = false
    @State private var settingUp = false
    @State private var confirmForget = false
    @Environment(\.horizontalSizeClass) private var widthClass

    /// An iPad, or a wide window on one: larger pictures than on an iPhone.
    private var roomy: Bool { widthClass == .regular }
    @State private var selecting = false
    @State private var selected: Set<String> = []
    @State private var viewing: FramePhoto?

    init(saved: SavedFrame, link: FrameLink, library: Library, forgotten: @escaping () -> Void,
         pairAgain: @escaping () -> Void) {
        _session = StateObject(wrappedValue: Session(saved: saved, link: link, library: library))
        self.forgotten = forgotten
        self.pairAgain = pairAgain
    }

    var body: some View {
        Group {
            switch session.state {
            case .connecting:
                Connecting()
            case .offline(let reason):
                ContentUnavailableView {
                    Label("Not connected", systemImage: "antenna.radiowaves.left.and.right.slash")
                } description: {
                    Text(reason)
                } actions: {
                    if session.unknownToFrame {
                        // trying again cannot help: the frame was reset, or this phone was removed from it
                        Button("Pair again") { pairAgain() }
                            .buttonStyle(.borderedProminent)
                    } else {
                        Button("Try again") { Task { await session.open() } }
                            .buttonStyle(.borderedProminent)
                    }
                    // a frame that cannot be reached can still be dropped from the app
                    Button("Forget this frame", role: .destructive) { confirmForget = true }
                }
            case .ready:
                photos
            }
        }
        .navigationTitle(session.settings.name)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            if session.state == .ready {
                ToolbarItemGroup(placement: .primaryAction) {
                    if !session.photos.isEmpty {
                        Button(selecting ? "Done" : "Select") {
                            selecting.toggle()
                            selected = []
                        }
                    }
                    PhotosPicker(selection: $picked, maxSelectionCount: 60, matching: .images) {
                        Label("Add photos", systemImage: "plus")
                    }
                    .disabled(session.sending != nil)
                    Button {
                        showSettings = true
                    } label: {
                        Label("Settings", systemImage: "gearshape")
                    }
                }
            }
        }
        .safeAreaInset(edge: .bottom) {
            if let sending = session.sending {
                SendingBar(sending: sending)
            } else if selecting && !selected.isEmpty {
                Button(role: .destructive) {
                    session.delete(Array(selected))
                    selecting = false
                    selected = []
                } label: {
                    Text("Delete \(selected.count) from the frame").frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent)
                .padding()
                .background(.bar)
            }
        }
        .onChange(of: picked) { _, items in
            if !items.isEmpty {
                importing = items
                picked = []
            }
        }
        .fullScreenCover(isPresented: Binding(get: { importing != nil }, set: { if !$0 { importing = nil } })) {
            ImportView(items: importing ?? [], hang: session.settings.hang) { prepared in
                Task { await session.send(prepared) }
            }
        }
        .fullScreenCover(item: $viewing) { photo in
            PhotoView(photo: photo, session: session)
        }
        .sheet(isPresented: $showSettings) {
            SettingsView(session: session, forgotten: forgotten)
        }
        .sheet(isPresented: $settingUp) {
            SetupView(session: session) {
                Setup.finished(session.saved.id)
                settingUp = false
            }
        }
        // a frame that was just paired is set up before anything else
        .onChange(of: session.state) { _, state in
            guard state == .ready, Setup.pending(session.saved.id) else { return }
            Task {
                // this screen may only just have slid in; a sheet asked for in the middle of that can be lost
                try? await Task.sleep(nanoseconds: 600_000_000)
                settingUp = true
            }
        }
        .confirmationDialog("Forget this frame?", isPresented: $confirmForget, titleVisibility: .visible) {
            Button("Forget", role: .destructive) {
                Task {
                    await session.forget()
                    forgotten()
                }
            }
        } message: {
            Text("The app drops this frame. Nothing on the frame changes. To use it again, pair it again from Add a frame.")
        }
        .alert("That did not work", isPresented: Binding(get: { session.problem != nil }, set: { if !$0 { session.problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: {
            Text(session.problem ?? "")
        }
        .alert("Done", isPresented: Binding(get: { session.notice != nil }, set: { if !$0 { session.notice = nil } })) {
            Button("OK", role: .cancel) {}
        } message: {
            Text(session.notice ?? "")
        }
        .task { await session.open() }
        .onDisappear { session.close() }
    }

    private var ratio: CGFloat {
        CGFloat(session.settings.hang.width) / CGFloat(session.settings.hang.height)
    }

    private var photos: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                nowShowing
                if session.photos.isEmpty {
                    ContentUnavailableView("No photos on the frame", systemImage: "photo.on.rectangle",
                                           description: Text("Add some with the plus button."))
                        .padding(.top, 40)
                } else {
                    Text("\(session.photos.count) photos").font(.headline)
                    LazyVGrid(columns: [GridItem(.adaptive(minimum: roomy ? 150 : 104), spacing: 6)], spacing: 6) {
                        ForEach(session.photos) { photo in
                            cell(photo)
                        }
                    }
                }
            }
            .padding()
        }
        .refreshable { try? await session.reload() }
    }

    private var nowShowing: some View {
        VStack(spacing: 12) {
            if let showing = session.status?.showing {
                Thumbnail(id: showing, session: session)
                    .aspectRatio(ratio, contentMode: .fit)
                    .frame(maxHeight: roomy ? 400 : 260)
                    .clipShape(RoundedRectangle(cornerRadius: 6))
                    .shadow(radius: 3)
                    .onTapGesture {
                        viewing = session.photos.first { $0.id == showing }
                    }
            }
            HStack(spacing: 12) {
                if let battery = session.status?.battery {
                    BatteryLabel(percent: battery)
                }
                Text(caption).font(.footnote).foregroundStyle(.secondary)
            }
            HStack(spacing: 28) {
                Button {
                    session.step("prev")
                } label: {
                    Label("Previous", systemImage: "backward.fill")
                }
                Button {
                    var changed = session.settings
                    changed.paused.toggle()
                    session.apply(changed)
                } label: {
                    Label(session.settings.paused ? "Resume" : "Pause", systemImage: session.settings.paused ? "play.fill" : "pause.fill")
                }
                Button {
                    session.step("next")
                } label: {
                    Label("Next", systemImage: "forward.fill")
                }
            }
            .labelStyle(.iconOnly)
            .font(.title2)
            .disabled(session.photos.count < 2 || session.sending != nil)
        }
        .frame(maxWidth: .infinity)
    }

    private var caption: String {
        guard let status = session.status else { return "" }
        if status.paused { return "Paused" }
        if let next = status.next {
            return "Next photo " + next.formatted(.relative(presentation: .named))
        }
        return status.photos < 2 ? "A change of photo takes the panel about half a minute." : ""
    }

    private func cell(_ photo: FramePhoto) -> some View {
        Thumbnail(id: photo.id, session: session)
            .aspectRatio(ratio, contentMode: .fit)
            .clipShape(RoundedRectangle(cornerRadius: 4))
            .overlay(alignment: .bottomTrailing) {
                if selecting {
                    Image(systemName: selected.contains(photo.id) ? "checkmark.circle.fill" : "circle")
                        .font(.title3)
                        .foregroundStyle(.white, .blue)
                        .padding(4)
                } else if session.status?.showing == photo.id {
                    Image(systemName: "eye.fill").font(.caption).padding(4).background(.thinMaterial, in: Circle()).padding(4)
                }
            }
            .contentShape(Rectangle())
            .onTapGesture {
                // a tap opens the photo; while selecting, it ticks it
                guard selecting else {
                    viewing = photo
                    return
                }
                if selected.contains(photo.id) {
                    selected.remove(photo.id)
                } else {
                    selected.insert(photo.id)
                }
            }
    }
}

/// A photo's small picture: from this phone's cache, else fetched from the frame.
struct Thumbnail: View {
    let id: String
    @ObservedObject var session: Session
    @State private var image: UIImage?

    var body: some View {
        // The picture is an overlay so that it can never make the cell larger than the cell was given: a photo
        // sent as a landscape, seen in a portrait cell, would otherwise widen the whole screen.
        Rectangle()
            .fill(.quaternary)
            .overlay {
                if let image {
                    Image(uiImage: image).resizable().scaledToFill()
                }
            }
            .clipped()
            .task(id: id) {
                image = await session.thumbnail(id)
            }
    }
}

private struct SendingBar: View {
    let sending: Sending

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(sending.title).font(.footnote)
            ProgressView(value: min(1, (Double(sending.done) + (sending.overWiFi ? 0 : sending.fraction)) / Double(max(sending.total, 1))))
            Text("Keep the app open until it is done.").font(.caption).foregroundStyle(.secondary)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding()
        .background(.bar)
    }
}

/// The frame's battery, shown only for a frame that has one. Red at 15 % and under, when the frame
/// also puts a small red battery on its panel.
struct BatteryLabel: View {
    let percent: Int

    var body: some View {
        Label("\(percent) %", systemImage: symbol)
            .font(.footnote.monospacedDigit())
            .foregroundStyle(percent <= 15 ? Color.red : Color.secondary)
            .accessibilityLabel("Battery \(percent) percent")
    }

    private var symbol: String {
        switch percent {
        case ..<13: return "battery.0percent"
        case ..<38: return "battery.25percent"
        case ..<63: return "battery.50percent"
        case ..<88: return "battery.75percent"
        default: return "battery.100percent"
        }
    }
}

/// Shown while the app reaches for the frame. A frame on a battery has its radio off until its button is pressed,
/// so after a few seconds the screen says so.
private struct Connecting: View {
    @State private var slow = false

    var body: some View {
        VStack(spacing: 16) {
            ProgressView("Connecting…")
            if slow {
                Text("A frame on a battery sleeps between photos. Press the button on the frame to wake it.")
                    .font(.footnote)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 32)
            }
        }
        .task {
            try? await Task.sleep(nanoseconds: 4_000_000_000)
            withAnimation { slow = true }
        }
    }
}
