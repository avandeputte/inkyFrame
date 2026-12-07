import SwiftUI

/// The frames that were just paired and have not been through the setup yet.
enum Setup {
    private static let key = "setup.pending"

    private static var list: [String] {
        UserDefaults.standard.stringArray(forKey: key) ?? []
    }

    static func begin(_ id: String) {
        if !list.contains(id) { UserDefaults.standard.set(list + [id], forKey: key) }
    }

    static func pending(_ id: String) -> Bool {
        list.contains(id)
    }

    static func finished(_ id: String) {
        UserDefaults.standard.set(list.filter { $0 != id }, forKey: key)
    }
}

/// The first time a frame is opened after pairing: its name, how it hangs, how often the photo changes and the
/// quiet hours, a step at a time. Everything here can be changed later in the settings.
struct SetupView: View {
    @ObservedObject var session: Session
    let done: () -> Void

    @State private var draft = FrameSettings()
    @State private var step = 0
    private let steps = 4

    private var named: Bool { !draft.name.trimmingCharacters(in: .whitespaces).isEmpty }

    var body: some View {
        NavigationStack {
            Form {
                switch step {
                case 0: name
                case 1: hang
                case 2: rotation
                default: quiet
                }
            }
            .navigationTitle("Set up your frame")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    if step > 0 {
                        Button("Back") { step -= 1 }
                    }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(step == steps - 1 ? "Done" : "Next") {
                        if step == steps - 1 {
                            finish()
                        } else {
                            step += 1
                        }
                    }
                    .disabled(!named)
                }
            }
            .safeAreaInset(edge: .bottom) {
                Text("Step \(step + 1) of \(steps)")
                    .font(.footnote)
                    .foregroundStyle(.secondary)
                    .padding(.bottom, 8)
            }
        }
        .interactiveDismissDisabled()
        .onAppear { draft = session.settings }
    }

    private var name: some View {
        Section {
            TextField("Name", text: $draft.name)
        } header: {
            Text("What is this frame called?")
        } footer: {
            Text("The name shows in this app and when a phone looks for frames nearby.")
        }
    }

    private var hang: some View {
        Section {
            HStack(spacing: 16) {
                ForEach(Hang.allCases) { way in
                    Button {
                        draft.hang = way
                    } label: {
                        VStack(spacing: 10) {
                            RoundedRectangle(cornerRadius: 6)
                                .fill(draft.hang == way ? Color.accentColor.opacity(0.25) : Color.secondary.opacity(0.12))
                                .overlay {
                                    RoundedRectangle(cornerRadius: 6)
                                        .stroke(draft.hang == way ? Color.accentColor : Color.secondary, lineWidth: 2)
                                }
                                .aspectRatio(CGFloat(way.width) / CGFloat(way.height), contentMode: .fit)
                                .frame(height: 110)
                            Label(way.title, systemImage: draft.hang == way ? "checkmark.circle.fill" : "circle")
                                .foregroundStyle(Color.primary)
                        }
                        .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.plain)
                }
            }
            .padding(.vertical, 8)
        } header: {
            Text("How does the frame hang?")
        } footer: {
            Text("Photos are cropped and turned for this before they are sent.")
        }
    }

    private var rotation: some View {
        Section {
            Picker("New photo every", selection: $draft.interval) {
                ForEach(SettingsView.intervals, id: \.0) { minutes, title in
                    Text(title).tag(minutes)
                }
                if !SettingsView.intervals.contains(where: { $0.0 == draft.interval }) {
                    Text("\(draft.interval) minutes").tag(draft.interval)
                }
            }
            Toggle("Shuffle", isOn: $draft.shuffle)
        } header: {
            Text("How often does the photo change?")
        } footer: {
            Text("Each change takes the panel about half a minute, with some flashing.")
        }
    }

    private var quiet: some View {
        Section {
            Toggle("Quiet hours", isOn: $draft.quiet)
            if draft.quiet {
                DatePicker("From", selection: clockTime($draft.quietFrom), displayedComponents: .hourAndMinute)
                DatePicker("Until", selection: clockTime($draft.quietTo), displayedComponents: .hourAndMinute)
            }
        } header: {
            Text("Should it rest at night?")
        } footer: {
            Text("No photo changes by itself in quiet hours. All of this can be changed later in the settings.")
        }
    }

    private func finish() {
        draft.name = draft.name.trimmingCharacters(in: .whitespaces)
        if draft != session.settings { session.apply(draft) }
        done()
    }
}

/// Minutes after midnight, as the Date a DatePicker wants.
func clockTime(_ minutes: Binding<Int>) -> Binding<Date> {
    Binding {
        Calendar.current.date(bySettingHour: minutes.wrappedValue / 60, minute: minutes.wrappedValue % 60, second: 0, of: Date()) ?? Date()
    } set: { date in
        let parts = Calendar.current.dateComponents([.hour, .minute], from: date)
        minutes.wrappedValue = (parts.hour ?? 0) * 60 + (parts.minute ?? 0)
    }
}
