import ImagePlayground
import Security
import SwiftUI

/// A way to redraw a photo as an illustration, and the words that ask for it.
struct Look: Identifiable, Hashable {
    let id: String
    let title: String
    let words: String

    static let all: [Look] = [
        Look(id: "comic", title: "Comic",
             words: "Redraw this photo as a comic book illustration with clean black ink outlines, flat bright colours and simple shading."),
        Look(id: "oil", title: "Oil paint",
             words: "Redraw this photo as an oil painting with thick, visible brush strokes and rich colours."),
        Look(id: "poster", title: "Vintage poster",
             words: "Redraw this photo as a vintage travel poster with large flat shapes, a few strong colours and soft grain."),
        Look(id: "popart", title: "Pop art",
             words: "Redraw this photo as a pop art screen print with bold outlines, halftone dots and saturated flat colours."),
        Look(id: "neon", title: "Neon",
             words: "Redraw this photo as glowing neon line art on a black background."),
        Look(id: "stencil", title: "Stencil",
             words: "Redraw this photo as a two-tone stencil print in black on white, like spray paint through a cut stencil."),
    ]

    /// What every look ends with: stay true to the photo, and suit a panel of six inks.
    static let ending = " Keep the people, their faces, expressions and poses, and the composition of the photo."
        + " Use bold shapes and strong contrast, with colours close to black, white, red, yellow, blue and green,"
        + " because the picture will be shown on a six-colour e-paper display. No added text and no border."
}

/// Redraws the photo of a draft, through Apple's Image Playground or through OpenAI with the person's own key.
struct RestyleView: View {
    @Binding var draft: Draft
    let hang: Hang

    @Environment(\.dismiss) private var dismiss
    @AppStorage("look") private var chosen = Look.all[0].id
    @AppStorage("ownWords") private var ownWords = ""
    @State private var key = Secrets.read(OpenAI.account) ?? ""
    @State private var entered = ""
    @State private var working = false
    @State private var problem: String?
    @State private var source: UIImage?

    /// The chosen look; none when the person describes it in their own words.
    private var look: Look? { chosen == "own" ? nil : Look.all.first { $0.id == chosen } ?? Look.all[0] }
    private var title: String { look?.title ?? "Your own" }
    private var words: String {
        (look?.words ?? ownWords.trimmingCharacters(in: .whitespacesAndNewlines)) + Look.ending
    }
    private var ready: Bool { look != nil || !ownWords.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }

    var body: some View {
        NavigationStack {
            Form {
                Section("Look") {
                    ForEach(Look.all) { look in
                        row(look.title, id: look.id)
                    }
                    row("In your own words", id: "own")
                    if chosen == "own" {
                        TextField("A watercolour with loose washes…", text: $ownWords, axis: .vertical)
                            .lineLimit(2...5)
                    }
                }
                Section {
                    if #available(iOS 18.1, *) {
                        PlaygroundButton(words: words, source: source, hang: hang) { url in
                            if let data = try? Data(contentsOf: url), let picture = Imaging.load(data) {
                                finish(picture)
                            } else {
                                problem = "The picture from Image Playground could not be read."
                            }
                        }
                        .disabled(!ready || working || source == nil)
                    } else {
                        Text("Needs iOS 18.1 or later.").foregroundStyle(.secondary)
                    }
                } header: {
                    Text("Apple Image Playground")
                } footer: {
                    Text("Opens Apple's own sheet with your photo and this look; you pick the result there. Apple takes the photo as inspiration, so faces can change.")
                }
                Section {
                    if key.isEmpty {
                        SecureField("OpenAI API key", text: $entered)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                        Button("Save key") {
                            key = entered.trimmingCharacters(in: .whitespacesAndNewlines)
                            Secrets.write(OpenAI.account, key)
                            entered = ""
                        }
                        .disabled(entered.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                    } else {
                        Button {
                            askOpenAI()
                        } label: {
                            HStack {
                                Label("Redraw with OpenAI", systemImage: "paintbrush.pointed")
                                if working {
                                    Spacer()
                                    ProgressView()
                                }
                            }
                        }
                        .disabled(!ready || working || source == nil)
                        Button("Remove the key from this iPhone", role: .destructive) {
                            Secrets.write(OpenAI.account, nil)
                            key = ""
                        }
                        .disabled(working)
                    }
                } header: {
                    Text("OpenAI, with your own key")
                } footer: {
                    Text("Sends the cropped photo and the look to OpenAI, billed to your key. It can take a minute or two. The key stays in this iPhone's keychain.")
                }
                if let problem {
                    Section {
                        Text(problem).foregroundStyle(.red)
                    }
                }
                if draft.original != nil {
                    Section {
                        Button("Back to the photo as taken") {
                            draft.backToThePhoto()
                            dismiss()
                        }
                        .disabled(working)
                    }
                }
            }
            .navigationTitle("Redraw")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Close") { dismiss() }
                }
            }
            .interactiveDismissDisabled(working)
        }
        .task {
            // always start from the photo as taken, cropped the way it was
            let image = draft.original?.image ?? draft.image, crop = draft.original?.crop ?? draft.crop, hang = self.hang
            source = await Task.detached(priority: .userInitiated) {
                Imaging.jpeg(image, crop: crop, hang: hang).flatMap { UIImage(data: $0) }
            }.value
        }
    }

    private func row(_ title: String, id: String) -> some View {
        Button {
            chosen = id
        } label: {
            HStack {
                Text(title).foregroundStyle(.primary)
                Spacer()
                if id == "own" ? look == nil : look?.id == id {
                    Image(systemName: "checkmark")
                }
            }
        }
    }

    private func finish(_ picture: CGImage) {
        draft.redrawn(as: picture, look: title)
        dismiss()
    }

    private func askOpenAI() {
        guard let jpeg = source?.jpegData(compressionQuality: 0.9) else { return }
        working = true
        problem = nil
        let words = self.words, key = self.key, hang = self.hang
        Task {
            do {
                finish(try await OpenAI.redraw(jpeg: jpeg, words: words, width: hang.width, height: hang.height, key: key))
            } catch {
                problem = error.localizedDescription
            }
            working = false
        }
    }
}

/// Apple's sheet, where it exists and is switched on.
@available(iOS 18.1, *)
private struct PlaygroundButton: View {
    let words: String
    let source: UIImage?
    let hang: Hang
    let done: (URL) -> Void

    @Environment(\.supportsImagePlayground) private var supported
    @State private var showing = false

    var body: some View {
        if supported {
            Button {
                showing = true
            } label: {
                Label("Redraw with Image Playground", systemImage: "apple.image.playground")
            }
            .imagePlaygroundSheet(isPresented: $showing, concepts: [.text(words)],
                                  sourceImage: source.map { Image(uiImage: $0) }, onCompletion: done, onCancellation: {})
        } else {
            Text("Image Playground is not available or not switched on for this iPhone.").foregroundStyle(.secondary)
        }
    }
}

/// OpenAI's image editing, asked directly with the person's own key.
enum OpenAI {
    static let account = "openai"
    static let model = "gpt-image-2.6-sunburst"

    struct Failure: LocalizedError {
        let message: String
        var errorDescription: String? { message }
    }

    /// The photo redrawn as `words` say, at the frame's size.
    static func redraw(jpeg: Data, words: String, width: Int, height: Int, key: String) async throws -> CGImage {
        var request = URLRequest(url: URL(string: "https://api.openai.com/v1/images/edits")!)
        request.httpMethod = "POST"
        request.timeoutInterval = 300
        request.setValue("Bearer " + key, forHTTPHeaderField: "Authorization")
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        let body: [String: Any] = [
            "model": model,
            "images": [["image_url": "data:image/jpeg;base64," + jpeg.base64EncodedString()]],
            "prompt": words,
            "size": "\(width)x\(height)",
            "quality": "medium",
            "output_format": "jpeg",
            "n": 1,
        ]
        request.httpBody = try JSONSerialization.data(withJSONObject: body)
        let (data, response) = try await URLSession.shared.data(for: request)
        let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        guard status == 200 else {
            let said = (json?["error"] as? [String: Any])?["message"] as? String
            throw Failure(message: said ?? "OpenAI answered with error \(status).")
        }
        guard let first = (json?["data"] as? [[String: Any]])?.first, let text = first["b64_json"] as? String,
              let bytes = Data(base64Encoded: text), let picture = Imaging.load(bytes) else {
            throw Failure(message: "OpenAI sent no picture back.")
        }
        return picture
    }
}

/// Small secrets in the keychain of this iPhone.
enum Secrets {
    private static func query(_ account: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: "inkyFrame.keys", kSecAttrAccount as String: account]
    }

    static func read(_ account: String) -> String? {
        var item = query(account)
        item[kSecReturnData as String] = true
        var out: CFTypeRef?
        guard SecItemCopyMatching(item as CFDictionary, &out) == errSecSuccess, let data = out as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    static func write(_ account: String, _ value: String?) {
        SecItemDelete(query(account) as CFDictionary)
        guard let value, !value.isEmpty else { return }
        var item = query(account)
        item[kSecValueData as String] = Data(value.utf8)
        item[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlock
        SecItemAdd(item as CFDictionary, nil)
    }
}
