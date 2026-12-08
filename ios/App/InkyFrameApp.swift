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
    @State private var about = false
    @State private var opened = false

    var body: some View {
        NavigationStack(path: $path) {
            Group {
                if library.frames.isEmpty {
                    ContentUnavailableView {
                        Label("No frame yet", systemImage: "photo.artframe")
                    } description: {
                        Text("Pair this iPhone with your inkyFrame over Bluetooth. No frame at hand? The demo frame lives inside the app, with a few sample pictures.")
                    } actions: {
                        Button("Add a frame") { pairing = true }
                            .buttonStyle(.borderedProminent)
                        Button("Try a demo frame") { path = [library.addDemo()] }
                    }
                } else {
                    List(library.frames) { frame in
                        NavigationLink(value: frame) {
                            Label(frame.name, systemImage: "photo.artframe")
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
                FrameView(saved: frame, link: link, library: library) { path = [] }
            }
        }
        .sheet(isPresented: $pairing) {
            PairView { frame in
                path = [frame]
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
