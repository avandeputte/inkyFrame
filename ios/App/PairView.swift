import SwiftUI
import UIKit

/// Finds frames nearby and pairs with one. The frame only agrees while its pairing window is open (its button held two seconds).
struct PairView: View {
    @EnvironmentObject private var link: FrameLink
    @EnvironmentObject private var library: Library
    @Environment(\.dismiss) private var dismiss
    let paired: (SavedFrame) -> Void

    @State private var chosen: FrameLink.Found?
    @State private var waitingForButton = false
    @State private var button = "the button"  // "button D" on older frame software, known once the frame has said hello
    @State private var problem: String?
    @State private var work: Task<Void, Never>?

    var body: some View {
        NavigationStack {
            List {
                if let chosen {
                    Section {
                        if waitingForButton {
                            Label("Hold \(button) on the frame for two seconds.", systemImage: "hand.point.up.left")
                        }
                        HStack {
                            ProgressView()
                            Text(waitingForButton ? "Waiting for the button…" : "Connecting to \(chosen.name)…")
                                .foregroundStyle(.secondary)
                        }
                    }
                } else if !link.bluetoothOn {
                    Label("Turn Bluetooth on, and allow it for this app in Settings.", systemImage: "exclamationmark.triangle")
                } else {
                    Section {
                        ForEach(link.found) { frame in
                            Button {
                                pair(with: frame)
                            } label: {
                                Label(frame.name, systemImage: "photo.artframe")
                            }
                        }
                        if link.found.isEmpty {
                            HStack {
                                ProgressView()
                                Text("Looking for frames nearby…").foregroundStyle(.secondary)
                            }
                        }
                    } footer: {
                        Text("The frame has to be switched on and within a few metres. A frame on a battery sleeps between photos: press the button on it to wake it.")
                    }
                }
                if let problem {
                    Section {
                        Label(problem, systemImage: "exclamationmark.triangle").foregroundStyle(.red)
                    }
                }
                if chosen == nil, !library.frames.contains(where: { $0.id == DemoFrame.id }) {
                    Section {
                        Button("Try a demo frame") {
                            let saved = library.addDemo()
                            paired(saved)
                            dismiss()
                        }
                    } footer: {
                        Text("No frame at hand? The demo frame lives inside the app, with a few sample pictures, so that you can try everything.")
                    }
                }
            }
            .navigationTitle("Add a frame")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Cancel") {
                        work?.cancel()
                        link.disconnect()
                        dismiss()
                    }
                }
            }
        }
        // while a frame is being paired, only Cancel closes this, so that the pairing is stopped with it
        .interactiveDismissDisabled(chosen != nil)
        .onAppear { link.startScan() }
        .onDisappear { link.stopScan() }
    }

    private func pair(with frame: FrameLink.Found) {
        chosen = frame
        problem = nil
        work = Task {
            do {
                var hello = try await link.connect(to: frame.id)
                button = hello.pairingButton
                // the window opens when the button is held; ask every two seconds for up to three minutes
                var tries = 0
                while !hello.pairing {
                    waitingForButton = true
                    tries += 1
                    if tries > 90 { throw FrameError(code: "pairing_closed") }
                    try await Task.sleep(nanoseconds: 2_000_000_000)
                    hello = try await link.hello()
                }
                let keys = try await link.pair(frameID: hello.frameID, phoneName: UIDevice.current.name)
                try await link.ask("status")  // proves both sides hold the same key
                let saved = SavedFrame(id: hello.frameID, name: hello.name, peripheral: frame.id,
                                       kid: keys.kid.map { String(format: "%02x", $0) }.joined())
                library.save(saved, key: keys.key)
                Setup.begin(saved.id)
                // the connection stays: the frame's own screen, which opens now, carries on with it
                paired(saved)
                dismiss()
            } catch is CancellationError {
            } catch {
                link.disconnect()
                if (error as? FrameError)?.code == "pairing_closed" {
                    problem = "Hold \(button) on the frame for two seconds, then try again."
                } else {
                    problem = error.localizedDescription
                }
                chosen = nil
                waitingForButton = false
            }
        }
    }
}
