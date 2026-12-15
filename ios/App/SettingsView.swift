import SwiftUI

/// The frame's settings, which are stored on the frame (nothing is sent until Done), the backup, and the Gemini
/// key, which stays on this iPhone.
struct SettingsView: View {
    @ObservedObject var session: Session
    let forgotten: () -> Void

    @Environment(\.dismiss) private var dismiss
    @State private var draft = FrameSettings()
    @State private var confirmForget = false
    @State private var confirmBackup = false
    @State private var geminiKey = Secrets.read(Gemini.account) ?? ""
    @State private var enteredKey = ""

    static let intervals: [(Int, String)] = [
        (5, "5 minutes"), (10, "10 minutes"), (15, "15 minutes"), (30, "30 minutes"), (60, "1 hour"), (120, "2 hours"),
        (180, "3 hours"), (240, "4 hours"), (360, "6 hours"), (720, "12 hours"), (1440, "1 day"), (2880, "2 days"),
        (10080, "1 week"),
    ]

    var body: some View {
        NavigationStack {
            Form {
                Section("Name") {
                    TextField("Name", text: $draft.name)
                }
                Section {
                    Picker("New photo every", selection: $draft.interval) {
                        ForEach(Self.intervals, id: \.0) { minutes, title in
                            Text(title).tag(minutes)
                        }
                        if !Self.intervals.contains(where: { $0.0 == draft.interval }) {
                            Text("\(draft.interval) minutes").tag(draft.interval)
                        }
                    }
                    Toggle("Shuffle", isOn: $draft.shuffle)
                    Toggle("Paused", isOn: $draft.paused)
                } header: {
                    Text("Rotation")
                } footer: {
                    Text("Each change takes the panel about half a minute, with some flashing.")
                }
                Section {
                    Toggle("Quiet hours", isOn: $draft.quiet)
                    if draft.quiet {
                        DatePicker("From", selection: clockTime($draft.quietFrom), displayedComponents: .hourAndMinute)
                        DatePicker("Until", selection: clockTime($draft.quietTo), displayedComponents: .hourAndMinute)
                    }
                } footer: {
                    Text("No photo changes by itself in quiet hours. The frame has no clock of its own: it takes the time from this \(Device.name) whenever the app connects.")
                }
                Section {
                    Picker("The frame hangs", selection: $draft.hang) {
                        ForEach(Hang.allCases) { hang in
                            Text(hang.title).tag(hang)
                        }
                    }
                    .pickerStyle(.segmented)
                } header: {
                    Text("How it hangs")
                } footer: {
                    Text("Photos are cropped and turned for this before they are sent. Photos already on the frame stay as they were sent.")
                }
                if draft.batteryText != nil {
                    Section {
                        Toggle("Battery level on the frame", isOn: Binding(get: { draft.batteryText ?? false },
                                                                         set: { draft.batteryText = $0 }))
                    } header: {
                        Text("Battery")
                    } footer: {
                        Text("Shows the battery level in very small print in the bottom corner of the picture. It is the level at the moment the picture was drawn, so it changes with each new photo.")
                    }
                }
                Section {
                    if geminiKey.isEmpty {
                        SecureField("Gemini API key", text: $enteredKey)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                        Button("Save key") {
                            geminiKey = enteredKey.trimmingCharacters(in: .whitespacesAndNewlines)
                            Secrets.write(Gemini.account, geminiKey)
                            enteredKey = ""
                        }
                        .disabled(enteredKey.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                    } else {
                        LabeledContent("Gemini API key", value: "Saved")
                        Button("Remove the key from this \(Device.name)", role: .destructive) {
                            Secrets.write(Gemini.account, nil)
                            UserDefaults.standard.removeObject(forKey: Gemini.agreed)
                            geminiKey = ""
                        }
                    }
                } header: {
                    Text("Redraw with Google Gemini")
                } footer: {
                    Text("With a key of your own, a photo can be redrawn as an illustration by Google Gemini, billed to your key. The key stays in this \(Device.name)'s keychain, not on the frame, and is saved as soon as you tap Save key. Get one at aistudio.google.com. Before the first photo is sent to Google you are asked to agree.")
                }
                Section {
                    if let backup = session.backup {
                        LabeledContent("Last backup", value: backup.made.formatted(date: .abbreviated, time: .shortened))
                        LabeledContent("Photos in it", value: "\(backup.photos.count)")
                    }
                    Button("Back up now") {
                        if session.goneFromFrame > 0 {
                            confirmBackup = true
                        } else {
                            backUp(keeping: false)
                        }
                    }
                    NavigationLink("Restore from a backup") {
                        RestoreView(session: session) { dismiss() }
                    }
                } header: {
                    Text("Backup")
                } footer: {
                    Text("Copies the frame's photos and settings. The copy is in \(Backups.place). Photos are kept the way the frame shows them, in its six inks, not as the originals: as a picture you can open, in pictures, and as the file the frame needs, in photos. A backup and a restore go over the frame's own Wi-Fi: iOS asks whether the app may join it.")
                }
                .disabled(session.sending != nil)
                if let status = session.status {
                    Section("About") {
                        LabeledContent("Photos", value: "\(status.photos)")
                        LabeledContent("Free space", value: ByteCountFormatter.string(fromByteCount: Int64(status.free), countStyle: .file))
                    }
                }
                Section {
                    Link("Privacy policy", destination: AboutView.privacy)
                    Link("Help and contact", destination: AboutView.support)
                }
                Section {
                    Button("Forget this frame", role: .destructive) { confirmForget = true }
                }
            }
            .navigationTitle("Settings")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Cancel") { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done") {
                        if draft != session.settings { session.apply(draft) }
                        dismiss()
                    }
                    .disabled(draft.name.trimmingCharacters(in: .whitespaces).isEmpty)
                }
            }
            .confirmationDialog("Forget this frame?", isPresented: $confirmForget, titleVisibility: .visible) {
                Button("Forget", role: .destructive) {
                    Task {
                        await session.forget()
                        dismiss()
                        forgotten()
                    }
                }
            } message: {
                Text("This \(Device.name) can no longer change the frame until it is paired again. The photos stay on the frame.")
            }
            .confirmationDialog("\(session.goneFromFrame) photos in the backup are no longer on the frame",
                                isPresented: $confirmBackup, titleVisibility: .visible) {
                Button("Back up and keep them in the backup") { backUp(keeping: true) }
                Button("Back up and remove them from the backup", role: .destructive) { backUp(keeping: false) }
            }
        }
        .onAppear { draft = session.settings }
    }

    /// Keeps what was changed here, closes the settings and starts the backup; its progress shows under the photos.
    private func backUp(keeping: Bool) {
        if draft != session.settings { session.apply(draft) }
        dismiss()
        Task { await session.backUp(keeping: keeping) }
    }
}

/// The backups, of this frame or of another, to put back on the frame.
private struct RestoreView: View {
    @ObservedObject var session: Session
    let close: () -> Void

    @State private var backups: [Backup] = []
    @State private var chosen: Backup?

    var body: some View {
        List {
            if backups.isEmpty {
                Text("There is no backup yet.").foregroundStyle(.secondary)
            }
            ForEach(backups) { backup in
                Button {
                    chosen = backup
                } label: {
                    VStack(alignment: .leading, spacing: 4) {
                        Text(backup.name).foregroundStyle(Color.primary)
                        Text("\(backup.made.formatted(date: .abbreviated, time: .shortened)), \(backup.photos.count) photos, \(missing(backup)) not on this frame")
                            .font(.footnote)
                            .foregroundStyle(.secondary)
                    }
                }
            }
        }
        .navigationTitle("Restore")
        .navigationBarTitleDisplayMode(.inline)
        .onAppear { backups = Backups.all() }
        .confirmationDialog(chosen.map { "Put \(missing($0)) photos from the backup of \($0.name) on this frame?" } ?? "",
                            isPresented: Binding(get: { chosen != nil }, set: { if !$0 { chosen = nil } }),
                            titleVisibility: .visible, presenting: chosen) { backup in
            Button("Photos only") { restore(backup, settings: false) }
            if backup.settings != nil {
                Button("Photos and settings") { restore(backup, settings: true) }
            }
        } message: { _ in
            Text("Photos already on the frame stay; nothing is deleted.")
        }
    }

    private func missing(_ backup: Backup) -> Int {
        let here = Set(session.photos.map(\.id))
        return backup.photos.filter { !here.contains($0) }.count
    }

    private func restore(_ backup: Backup, settings: Bool) {
        close()
        Task { await session.restore(backup, settings: settings) }
    }
}
