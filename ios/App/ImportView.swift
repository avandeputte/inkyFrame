import PhotosUI
import SwiftUI

/// A picked photo before it is sent: the picture and which part of it goes on the frame.
struct Draft: Identifiable {
    let id = UUID()
    var image: CGImage
    var crop = Crop()
    var effect = Effect.none
    /// The photo as picked and its crop, kept while a redrawn picture stands in for it, and what that one is called.
    var original: (image: CGImage, crop: Crop)?
    var look: String?
    /// Counts up whenever `image` is replaced.
    var version = 0

    /// What was done to the photo besides cropping, for a label.
    var label: String? {
        switch (look, effect) {
        case (nil, .none): return nil
        case (let look?, .none): return look
        case (nil, let effect): return effect.title
        case (let look?, let effect): return look + ", " + effect.title
        }
    }

    mutating func redrawn(as picture: CGImage, look: String) {
        if original == nil { original = (image, crop) }
        image = picture
        crop = Crop()
        self.look = look
        version += 1
    }

    mutating func backToThePhoto() {
        guard let original else { return }
        image = original.image
        crop = original.crop
        self.original = nil
        look = nil
        version += 1
    }
}

/// After picking: every photo cropped to the frame's shape, adjustable, then prepared and handed over to send.
struct ImportView: View {
    let items: [PhotosPickerItem]
    let hang: Hang
    let send: ([Prepared]) -> Void

    @Environment(\.dismiss) private var dismiss
    @AppStorage("colour") private var colour = 0.5
    @State private var drafts: [Draft] = []
    @State private var loaded = false
    @State private var skipped = 0
    @State private var editing: Draft.ID?
    @State private var preparing: Int?
    @Environment(\.horizontalSizeClass) private var widthClass

    private var ratio: CGFloat { CGFloat(hang.width) / CGFloat(hang.height) }

    var body: some View {
        NavigationStack {
            Group {
                if !loaded {
                    ProgressView("Reading \(items.count) photos…")
                } else if let preparing {
                    VStack(spacing: 12) {
                        ProgressView(value: Double(preparing), total: Double(max(drafts.count, 1)))
                        Text("Preparing photo \(min(preparing + 1, drafts.count)) of \(drafts.count) for the six inks…")
                            .font(.footnote).foregroundStyle(.secondary)
                    }
                    .padding(40)
                } else {
                    ScrollView {
                        Label(skipped > 0 ? "Tap a photo to crop it or give it a look. \(skipped) could not be read."
                                          : "Tap a photo to crop it or give it a look.", systemImage: "crop")
                            .font(.subheadline).foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding([.horizontal, .top])
                        LazyVGrid(columns: [GridItem(.adaptive(minimum: widthClass == .regular ? 200 : 150), spacing: 8)], spacing: 8) {
                            ForEach(drafts) { draft in
                                CropView(image: draft.image, crop: draft.crop)
                                    .aspectRatio(ratio, contentMode: .fit)
                                    .clipShape(RoundedRectangle(cornerRadius: 4))
                                    .overlay(alignment: .bottomTrailing) {
                                        Image(systemName: draft.crop == Crop() && draft.label == nil ? "crop" : "checkmark")
                                            .font(.footnote.weight(.semibold))
                                            .padding(7)
                                            .background(.thinMaterial, in: Circle())
                                            .padding(6)
                                    }
                                    .overlay(alignment: .bottomLeading) {
                                        if let label = draft.label {
                                            Text(label)
                                                .font(.caption2.weight(.semibold))
                                                .lineLimit(1)
                                                .padding(.horizontal, 8).padding(.vertical, 4)
                                                .background(.thinMaterial, in: Capsule())
                                                .padding(6)
                                                .padding(.trailing, 40)
                                        }
                                    }
                                    .contentShape(Rectangle())
                                    .onTapGesture { editing = draft.id }
                                    .contextMenu {
                                        Button(role: .destructive) {
                                            drafts.removeAll { $0.id == draft.id }
                                        } label: {
                                            Label("Leave this one out", systemImage: "minus.circle")
                                        }
                                    }
                            }
                        }
                        .padding()
                    }
                }
            }
            .navigationTitle("Add to the frame")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Cancel") { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Send \(drafts.count)") { prepare() }
                        .disabled(drafts.isEmpty || preparing != nil)
                }
            }
            .navigationDestination(item: $editing) { id in
                if let index = drafts.firstIndex(where: { $0.id == id }) {
                    CropEditor(draft: $drafts[index], hang: hang, colour: $colour)
                }
            }
        }
        .task {
            guard !loaded else { return }
            for item in items {
                if let data = try? await item.loadTransferable(type: Data.self),
                   let image = await Task.detached(operation: { Imaging.load(data) }).value {
                    drafts.append(Draft(image: image))
                } else {
                    skipped += 1
                }
            }
            loaded = true
            // a single photo goes straight to the crop screen
            if drafts.count == 1 { editing = drafts[0].id }
        }
    }

    private func prepare() {
        let work = drafts
        let hang = self.hang, colour = self.colour
        preparing = 0
        Task {
            var ready: [Prepared] = []
            for draft in work {
                let made = await Task.detached(priority: .userInitiated) {
                    Imaging.prepare(draft.image, crop: draft.crop, hang: hang, colour: colour, effect: draft.effect)
                }.value
                // the same picture picked twice makes the same file
                if let made, !ready.contains(where: { $0.id == made.id }) { ready.append(made) }
                preparing = (preparing ?? 0) + 1
            }
            dismiss()
            send(ready)
        }
    }
}

/// A picture inside a frame-shaped window, placed by its crop.
struct CropView: View {
    let image: CGImage
    let crop: Crop

    var body: some View {
        GeometryReader { geometry in
            let rect = crop.rect(image: CGSize(width: image.width, height: image.height), frame: geometry.size)
            Image(decorative: image, scale: 1)
                .resizable()
                .frame(width: rect.width, height: rect.height)
                .offset(x: rect.minX, y: rect.minY)
                .frame(width: geometry.size.width, height: geometry.size.height, alignment: .topLeading)
                .clipped()
        }
    }
}

/// Drag and pinch to choose the part of the photo that shows, give it a look, and see it as the six inks will
/// make it.
struct CropEditor: View {
    @Binding var draft: Draft
    let hang: Hang
    @Binding var colour: Double

    @State private var start: Crop?
    @State private var asOnFrame = false
    @State private var preview: UIImage?
    @State private var redrawing = false

    private var ratio: CGFloat { CGFloat(hang.width) / CGFloat(hang.height) }

    /// The controls stay this wide at most, so that they do not stretch across an iPad. The picture takes the room.
    private static let controls: CGFloat = 560

    var body: some View {
        VStack(spacing: 16) {
            Picker("View", selection: $asOnFrame) {
                Text("Photo").tag(false)
                Text("On the frame").tag(true)
            }
            .pickerStyle(.segmented)
            .frame(maxWidth: Self.controls)
            GeometryReader { geometry in
                let size = fit(in: geometry.size)
                ZStack {
                    if asOnFrame, let preview {
                        Image(uiImage: preview).resizable().interpolation(.none).scaledToFit()
                    } else {
                        CropView(image: draft.image, crop: draft.crop)
                    }
                    if asOnFrame && preview == nil { ProgressView() }
                }
                .frame(width: size.width, height: size.height)
                .clipShape(Rectangle())
                .contentShape(Rectangle())
                .gesture(drag(in: size).simultaneously(with: pinch))
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
            Picker("Look", selection: $draft.effect) {
                ForEach(Effect.allCases) { effect in
                    Text(effect.title).tag(effect)
                }
            }
            .pickerStyle(.segmented)
            .frame(maxWidth: Self.controls)
            if asOnFrame && draft.effect == .none {
                VStack(alignment: .leading, spacing: 4) {
                    Text("Colour strength").font(.footnote)
                    Slider(value: $colour, in: 0...1)
                    Text("Applies to every plain photo you send.").font(.caption).foregroundStyle(.secondary)
                }
                .frame(maxWidth: Self.controls)
            } else if !asOnFrame {
                Text("Drag to move, pinch to zoom.").font(.footnote).foregroundStyle(.secondary)
            }
            Button {
                redrawing = true
            } label: {
                Label(draft.look.map { "Redrawn as \($0)" } ?? "Redraw as an illustration…", systemImage: "paintbrush.pointed")
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.bordered)
            .frame(maxWidth: Self.controls)
        }
        .padding()
        .navigationTitle("Adjust")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .primaryAction) {
                Button("Reset") {
                    draft.backToThePhoto()
                    draft.crop = Crop()
                    draft.effect = .none
                }
                .disabled(draft.crop == Crop() && draft.effect == .none && draft.original == nil)
            }
        }
        .sheet(isPresented: $redrawing) {
            RestyleView(draft: $draft, hang: hang)
        }
        .onChange(of: draft.effect) { _, effect in
            // dots only show as the frame will make them
            if effect != .none { asOnFrame = true }
            preview = nil
        }
        .onChange(of: draft.version) { _, _ in preview = nil }
        .task(id: PreviewKey(on: asOnFrame, crop: draft.crop, colour: colour, effect: draft.effect, version: draft.version)) {
            guard asOnFrame else {
                preview = nil
                return
            }
            // wait for the slider or the finger to rest
            try? await Task.sleep(nanoseconds: 250_000_000)
            guard !Task.isCancelled else { return }
            let image = draft.image, crop = draft.crop, hang = self.hang, colour = self.colour, effect = draft.effect
            let made = await Task.detached(priority: .userInitiated) {
                Imaging.preview(image, crop: crop, hang: hang, colour: colour, effect: effect)
            }.value
            if !Task.isCancelled { preview = made }
        }
    }

    private struct PreviewKey: Equatable {
        let on: Bool
        let crop: Crop
        let colour: Double
        let effect: Effect
        let version: Int
    }

    private func fit(in space: CGSize) -> CGSize {
        let width = min(space.width, space.height * ratio)
        return CGSize(width: width, height: width / ratio)
    }

    private func drag(in size: CGSize) -> some Gesture {
        DragGesture()
            .onChanged { value in
                let from = start ?? draft.crop
                start = from
                let rect = from.rect(image: CGSize(width: draft.image.width, height: draft.image.height), frame: size)
                let spareX = rect.width - size.width, spareY = rect.height - size.height
                var crop = draft.crop
                crop.x = spareX > 0.5 ? min(max(from.x - 2 * value.translation.width / spareX, -1), 1) : 0
                crop.y = spareY > 0.5 ? min(max(from.y - 2 * value.translation.height / spareY, -1), 1) : 0
                draft.crop = crop
            }
            .onEnded { _ in start = nil }
    }

    private var pinch: some Gesture {
        MagnifyGesture()
            .onChanged { value in
                let from = start ?? draft.crop
                start = from
                draft.crop.zoom = min(max(from.zoom * value.magnification, 1), 5)
            }
            .onEnded { _ in start = nil }
    }
}
