import SwiftUI

/// What the app is, whose it is and under which license, and where its source, privacy policy and help are.
struct AboutView: View {
    static let privacy = URL(string: "https://github.com/avandeputte/inkyFrame/blob/main/docs/PRIVACY.md")!
    static let support = URL(string: "https://github.com/avandeputte/inkyFrame/issues")!
    static let build = URL(string: "https://github.com/avandeputte/inkyFrame#readme")!
    static let source = URL(string: "https://github.com/avandeputte/inkyFrame")!
    static let license = URL(string: "https://github.com/avandeputte/inkyFrame/blob/main/LICENSE")!

    @Environment(\.dismiss) private var dismiss

    private var version: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
    }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    LabeledContent("Version", value: version)
                } footer: {
                    Text("inkyFrame puts photos on a photo frame you build yourself, an e-paper panel on a small computer, over Bluetooth. Your photos go from this \(Device.name) to your frame and nowhere else: there is no account and no server.")
                }
                Section {
                    LabeledContent("Copyright", value: "© 2026 Alex Van de Putte")
                    Link("License: GNU General Public License 3.0", destination: Self.license)
                    Link("Source code on GitHub", destination: Self.source)
                }
                Section {
                    Link("Build your own frame", destination: Self.build)
                    Link("Privacy policy", destination: Self.privacy)
                    Link("Help and contact", destination: Self.support)
                }
            }
            .navigationTitle("About inkyFrame")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done") { dismiss() }
                }
            }
        }
    }
}
