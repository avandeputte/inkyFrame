import ImagePlayground
import Security
import SwiftUI

/// Redraws the photo of a draft as an illustration, through Google Gemini where the person gave a key of their own
/// in the settings, or through Apple's Image Playground.
struct RestyleView: View {
    @Binding var draft: Draft
    let hang: Hang

    @Environment(\.dismiss) private var dismiss
    @AppStorage("look") private var chosen = Look.all[0].id
    @State private var mine = Look.mine
    @State private var editing: Look?
    /// The person's Gemini key, which they give in the settings; without one Gemini is not offered here.
    private let key = Secrets.read(Gemini.account) ?? ""
    @State private var working = false
    @State private var problem: String?
    @State private var source: Data?
    /// Whether the person has agreed to photos going to Google; asked before the first one is sent.
    @AppStorage(Gemini.agreed) private var agreed = false
    @State private var asking = false

    private var look: Look { Look.with(id: chosen, among: mine) }
    private var words: String { Look.opening + look.words.trimmingCharacters(in: .whitespacesAndNewlines) + Look.ending }

    var body: some View {
        NavigationStack {
            Form {
                Section("Look") {
                    Picker("Look", selection: $chosen) {
                        Section("Built in") {
                            ForEach(Look.all) { look in
                                Text(look.title).tag(look.id)
                            }
                        }
                        if !mine.isEmpty {
                            Section("Your own") {
                                ForEach(mine) { look in
                                    Text(look.title).tag(look.id)
                                }
                            }
                        }
                    }
                    .pickerStyle(.navigationLink)
                }
                Section {
                    ForEach(mine) { look in
                        Button {
                            editing = look
                        } label: {
                            HStack {
                                Text(look.title).foregroundStyle(Color.primary)
                                Spacer()
                                Image(systemName: "pencil").foregroundStyle(.secondary)
                            }
                        }
                    }
                    .onDelete { places in
                        for look in places.map({ mine[$0] }) { remove(look) }
                    }
                    Button {
                        editing = Look.fresh()
                    } label: {
                        Label("New look", systemImage: "plus")
                    }
                } header: {
                    Text("Your own looks")
                } footer: {
                    Text("Describe a style in your own words and give it a name. Your looks are kept on this \(Device.name).")
                }
                if !key.isEmpty {
                    Section {
                        Button {
                            if agreed {
                                ask()
                            } else {
                                asking = true
                            }
                        } label: {
                            HStack {
                                Label(working ? "Redrawing…" : "Redraw", systemImage: "paintbrush.pointed")
                                if working {
                                    Spacer()
                                    ProgressView()
                                }
                            }
                        }
                        .disabled(working || source == nil)
                    } header: {
                        Text("Google Gemini, with your own key")
                    } footer: {
                        Text("Sends the cropped photo and the look to Google, billed to your key. It can take a minute. [Privacy policy](https://github.com/avandeputte/inkyFrame/blob/main/docs/PRIVACY.md)")
                    }
                }
                Section {
                    if #available(iOS 18.1, *) {
                        PlaygroundButton(words: words, source: source, hang: hang) { url in
                            if let data = try? Data(contentsOf: url), let picture = Imaging.load(data) {
                                draft.redrawn(as: picture, look: look.title)
                                dismiss()
                            } else {
                                problem = "The picture from Image Playground could not be read."
                            }
                        }
                        .disabled(working || source == nil)
                    } else {
                        Text("Needs iOS 18.1 or later.").foregroundStyle(.secondary)
                    }
                } header: {
                    Text("Apple Image Playground")
                } footer: {
                    Text("Opens Apple's own sheet with your photo and the look; you pick the result there. Apple takes the photo as inspiration, so faces can change.")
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
        .onAppear {
            // a look that is gone, such as one that was deleted, gives way to the first one
            if look.id != chosen { chosen = look.id }
        }
        .alert("Send this photo to Google?", isPresented: $asking) {
            Button("Send to Google") {
                agreed = true
                ask()
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("To redraw a photo, inkyFrame sends the cropped photo and the description of the look to Google's Gemini service, with your own API key. Google handles them under its own terms and privacy policy. Nothing is sent to the makers of inkyFrame. You are asked this once; removing the key in the settings takes your agreement back.")
        }
        .sheet(item: $editing) { look in
            LookEditor(look: look, known: mine.contains { $0.id == look.id }, keep: keep) { remove(look) }
        }
        .task {
            // always start from the photo as taken, cropped the way it was
            let image = draft.original?.image ?? draft.image, crop = draft.original?.crop ?? draft.crop, hang = self.hang
            source = await Task.detached(priority: .userInitiated) {
                Imaging.jpeg(image, crop: crop, hang: hang)
            }.value
        }
    }

    private func keep(_ look: Look) {
        if let place = mine.firstIndex(where: { $0.id == look.id }) {
            mine[place] = look
        } else {
            mine.append(look)
        }
        Look.mine = mine
        chosen = look.id
    }

    private func remove(_ look: Look) {
        mine.removeAll { $0.id == look.id }
        Look.mine = mine
        if chosen == look.id { chosen = Look.all[0].id }
    }

    private func ask() {
        guard let source else { return }
        working = true
        problem = nil
        let words = self.words, key = self.key, upright = hang.upright, title = look.title
        Task {
            do {
                let picture = try await Gemini.redraw(jpeg: source, words: words, upright: upright, key: key)
                draft.redrawn(as: picture, look: title)
                dismiss()
            } catch {
                problem = error.localizedDescription
            }
            working = false
        }
    }
}

/// The name and the description of a look of a person's own.
private struct LookEditor: View {
    @State var look: Look
    let known: Bool
    let keep: (Look) -> Void
    let remove: () -> Void

    @Environment(\.dismiss) private var dismiss

    private var name: String { look.title.trimmingCharacters(in: .whitespacesAndNewlines) }
    private var said: String { look.words.trimmingCharacters(in: .whitespacesAndNewlines) }

    var body: some View {
        NavigationStack {
            Form {
                Section("Name") {
                    TextField("Watercolour", text: $look.title)
                }
                Section {
                    TextField("A watercolour with loose washes and soft edges…", text: $look.words, axis: .vertical)
                        .lineLimit(4...14)
                } header: {
                    Text("Describe the look")
                } footer: {
                    Text("Describe the style only. The app adds the request to keep faces and framing as they are in the photo.")
                }
                if known {
                    Section {
                        Button("Delete this look", role: .destructive) {
                            remove()
                            dismiss()
                        }
                    }
                }
            }
            .navigationTitle(known ? "Your look" : "New look")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Cancel") { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Save") {
                        keep(Look(id: look.id, title: name, words: said))
                        dismiss()
                    }
                    .disabled(name.isEmpty || said.isEmpty)
                }
            }
        }
    }
}

/// Apple's sheet, where it exists and is switched on.
@available(iOS 18.1, *)
private struct PlaygroundButton: View {
    let words: String
    let source: Data?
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
                                  sourceImage: source.flatMap { UIImage(data: $0) }.map { Image(uiImage: $0) },
                                  onCompletion: done, onCancellation: {})
            .modifier(FrameShape(hang: hang))
        } else {
            Text("Image Playground is not available or not switched on for this \(Device.name).").foregroundStyle(.secondary)
        }
    }
}

/// Asks Image Playground for a picture in the frame's shape where the system supports it (iOS 27).
private struct FrameShape: ViewModifier {
    let hang: Hang

    func body(content: Content) -> some View {
        if #available(iOS 27.0, *) {
            var options = ImagePlaygroundOptions()
            options.sizeSpecification = .closest(to: CGSize(width: hang.width, height: hang.height))
            return AnyView(content.imagePlaygroundOptions(options))
        } else {
            return AnyView(content)
        }
    }
}

/// Google's image model, asked directly with the person's own key.
enum Gemini {
    static let account = "gemini"
    /// Where the person's agreement to send photos to Google is kept (UserDefaults).
    static let agreed = "gemini.agreed"
    static let model = "gemini-nano-banana-2.1"

    struct Failure: LocalizedError {
        let message: String
        var errorDescription: String? { message }
    }

    /// The photo redrawn as `words` say, in the frame's shape.
    static func redraw(jpeg: Data, words: String, upright: Bool, key: String) async throws -> CGImage {
        var request = URLRequest(url: URL(string: "https://generativelanguage.googleapis.com/v1beta/interactions")!)
        request.httpMethod = "POST"
        request.timeoutInterval = 300
        request.setValue(key, forHTTPHeaderField: "x-goog-api-key")
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        let body: [String: Any] = [
            "model": model,
            "input": [
                ["type": "text", "text": words],
                ["type": "image", "mime_type": "image/jpeg", "data": jpeg.base64EncodedString()],
            ],
            // 1K is about 900 by 1200: after six inks it shows the same on the frame as 2K, for less
            "response_format": ["type": "image", "aspect_ratio": upright ? "3:4" : "4:3", "image_size": "1K"],
            // not kept at Google for later retrieval
            "store": false,
        ]
        request.httpBody = try JSONSerialization.data(withJSONObject: body)
        let (data, response) = try await URLSession.shared.data(for: request)
        let json = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] ?? [:]
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        guard status == 200 else {
            let said = (json["error"] as? [String: Any])?["message"] as? String
            throw Failure(message: said ?? "Gemini answered with error \(status).")
        }
        guard let picture = picture(in: json) else {
            throw Failure(message: reason(in: json) ?? "Gemini sent no picture back.")
        }
        return picture
    }

    /// The last picture the model made: in the answer's steps, the ones of the model, their image parts.
    static func picture(in json: [String: Any]) -> CGImage? {
        let steps = (json["steps"] as? [[String: Any]] ?? []).filter { $0["type"] as? String == "model_output" }
        let parts = steps.flatMap { $0["content"] as? [[String: Any]] ?? [] } + (json["outputs"] as? [[String: Any]] ?? [])
        for part in parts.reversed() where part["type"] as? String == "image" {
            if let text = part["data"] as? String, let bytes = Data(base64Encoded: text, options: .ignoreUnknownCharacters),
               let picture = Imaging.load(bytes) {
                return picture
            }
        }
        return nil
    }

    /// Why there is no picture: an error of the answer, or what the model wrote instead.
    static func reason(in json: [String: Any]) -> String? {
        if let said = (json["errors"] as? [[String: Any]])?.first?["message"] as? String { return said }
        let steps = (json["steps"] as? [[String: Any]] ?? []).filter { $0["type"] as? String == "model_output" }
        let texts = steps.flatMap { $0["content"] as? [[String: Any]] ?? [] }.compactMap { $0["text"] as? String }
        if let last = texts.last, !last.isEmpty { return "Gemini made no picture and said: " + last }
        if let state = json["status"] as? String, state != "completed" { return "Gemini did not finish (\(state))." }
        return nil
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
