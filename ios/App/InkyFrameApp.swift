import SwiftUI

@main
struct InkyFrameApp: App {
    @StateObject private var link = FrameLink()
    @StateObject private var library = Library()

    var body: some Scene {
        WindowGroup {
            FramesView()
                .environmentObject(link)
                .environmentObject(library)
        }
    }
}

/// The frames this phone is paired with. With exactly one, it opens by itself.
struct FramesView: View {
    @EnvironmentObject private var link: FrameLink
    @EnvironmentObject private var library: Library
    @State private var path: [SavedFrame] = []
    @State private var pairing = false
    @State private var justPaired: SavedFrame?
    @State private var forgetting: SavedFrame?
    @State private var about = false
    @State private var opened = false

    var body: some View {
        NavigationStack(path: $path) {
            Group {
                if library.frames.isEmpty {
                    ContentUnavailableView {
                        Label("No frame yet", systemImage: "photo.artframe")
                    } description: {
                        Text("Pair this \(Device.name) with your inkyFrame over Bluetooth. No frame at hand? The demo frame lives inside the app, with a few sample pictures.")
                    } actions: {
                        Button("Add a frame") { pairing = true }
                            .buttonStyle(.borderedProminent)
                        Button("Try a demo frame") { path = [library.addDemo()] }
                    }
                } else {
                    List {
                        Section {
                            ForEach(library.frames) { frame in
                                NavigationLink(value: frame) {
                                    Label(frame.name, systemImage: "photo.artframe")
                                }
                                .swipeActions {
                                    Button("Forget") { forgetting = frame }
                                        .tint(.red)
                                }
                            }
                        } footer: {
                            Text("Swipe a frame to the left to forget it.")
                        }
                    }
                }
            }
            .navigationTitle("inkyFrame")
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Button {
                        about = true
                    } label: {
                        Label("About", systemImage: "info.circle")
                    }
                }
                ToolbarItem(placement: .primaryAction) {
                    Button {
                        pairing = true
                    } label: {
                        Label("Add a frame", systemImage: "plus")
                    }
                }
            }
            .navigationDestination(for: SavedFrame.self) { frame in
                FrameView(saved: frame, link: link, library: library, forgotten: { path = [] }, pairAgain: {
                    path = []
                    Task {
                        // once the list is back
                        try? await Task.sleep(nanoseconds: 600_000_000)
                        pairing = true
                    }
                })
            }
            .confirmationDialog("Forget \(forgetting?.name ?? "this frame")?",
                                isPresented: Binding(get: { forgetting != nil }, set: { if !$0 { forgetting = nil } }),
                                titleVisibility: .visible) {
                Button("Forget", role: .destructive) {
                    if let frame = forgetting { library.remove(frame.id) }
                    forgetting = nil
                }
            } message: {
                Text("The app drops this frame. Nothing on the frame changes. To use it again, pair it again from Add a frame.")
            }
        }
        // the frame's screen opens once the sheet is gone: a screen that shows up under a closing sheet cannot
        // put up a sheet of its own, and a frame that was just paired starts with one, the setup
        .sheet(isPresented: $pairing, onDismiss: {
            if let frame = justPaired {
                justPaired = nil
                path = [frame]
            }
        }) {
            PairView { frame in
                justPaired = frame
            }
        }
        .sheet(isPresented: $about) {
            AboutView()
        }
        .onAppear {
            if !opened, library.frames.count == 1 {
                path = [library.frames[0]]
            }
            opened = true
        }
    }
}

extension SavedFrame: Hashable {
    func hash(into hasher: inout Hasher) {
        hasher.combine(id)
    }
}
