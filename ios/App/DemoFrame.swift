import Foundation

/// A frame that lives inside the app, for trying inkyFrame without one. It answers the requests of
/// docs/PROTOCOL.md the way a real frame does and keeps its photos in the app's own storage, starting with a few
/// sample pictures that come with the app. It has no Bluetooth, no Wi-Fi and no panel.
@MainActor
final class DemoFrame {
    static let id = "demo"
    static let name = "Demo frame"
    /// Stands in for the Bluetooth address of a frame.
    static let peripheral = UUID(uuidString: "00000000-0000-4000-8000-00000DE30000")!
    /// The storage it claims to have.
    static let space = 14_000_000_000
    static let piece = 12000

    private struct Entry {
        let id: String
        let added: Double
    }

    private let folder: URL
    private var entries: [Entry] = []
    private var showing: String?
    /// When the photo last changed, in epoch seconds.
    private var changed = 0.0
    private var settings: [String: Any] = [
        "name": DemoFrame.name, "interval": 60, "order": "sequence", "quiet": NSNull(), "hang": "landscape", "paused": false,
    ]

    init(folder: URL? = nil) {
        self.folder = folder ?? FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("DemoFrame")
        if !load() { seed() }
    }

    // MARK: what a frame answers

    func answer(_ command: String, _ args: [String: Any]) throws -> (json: [String: Any], blob: Data) {
        switch command {
        case "status":
            return (status(), Data())
        case "time", "hotspot_off":
            return ([:], Data())
        case "settings":
            return (settings, Data())
        case "set":
            for (name, value) in args where settings[name] != nil { settings[name] = value }
            save()
            return (settings, Data())
        case "list":
            let from = max(0, args["from"] as? Int ?? 0)
            let page = entries.dropFirst(from).prefix(50)
            let photos: [[String: Any]] = page.map { ["id": $0.id, "t": $0.added, "s": size(of: $0.id)] }
            return (["photos": photos, "total": entries.count, "more": from + page.count < entries.count], Data())
        case "thumb":
            guard let file = file(args["id"] as? String ?? ""), let small = PhotoFile.thumbnail(of: file) else {
                throw FrameError(code: "not_found")
            }
            return ([:], small)
        case "get":
            guard let file = file(args["id"] as? String ?? "") else { throw FrameError(code: "not_found") }
            let at = args["at"] as? Int ?? 0
            guard at >= 0, at < file.count else { throw FrameError(code: "bad_request") }
            return (["size": file.count], file.subdata(in: at..<min(at + Self.piece, file.count)))
        case "delete":
            let ids = Set(args["ids"] as? [String] ?? [])
            let before = entries.count
            for id in ids where entries.contains(where: { $0.id == id }) {
                try? FileManager.default.removeItem(at: place(id))
            }
            entries.removeAll { ids.contains($0.id) }
            if let now = showing, ids.contains(now) { show(entries.first?.id) }
            save()
            return (["deleted": before - entries.count], Data())
        case "show":
            let id = args["id"] as? String ?? ""
            guard entries.contains(where: { $0.id == id }) else { throw FrameError(code: "not_found") }
            show(id)
            save()
            return (["showing": id], Data())
        case "next", "prev":
            step(command == "next" ? 1 : -1)
            changed = Date().timeIntervalSince1970
            save()
            return (["showing": showing ?? NSNull()], Data())
        case "unpair":
            try? FileManager.default.removeItem(at: folder)
            entries = []
            showing = nil
            return ([:], Data())
        case "hotspot_on":
            // no network of its own: the app sends over what stands in for Bluetooth here
            throw FrameError(code: "unsupported")
        default:
            throw FrameError(code: "bad_request")
        }
    }

    /// Takes a photo file, as the end of a transfer does. Returns the photo's id.
    func put(_ file: Data) throws -> String {
        guard file.count <= PhotoFile.fileMax, PhotoFile.thumbnail(of: file) != nil else { throw FrameError(code: "bad_photo") }
        let id = PhotoFile.id(of: file)
        if entries.contains(where: { $0.id == id }) { return id }
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            try file.write(to: place(id), options: .atomic)
        } catch {
            throw FrameError(code: "full")
        }
        entries.append(Entry(id: id, added: Date().timeIntervalSince1970))
        if showing == nil { show(id) }
        save()
        return id
    }

    // MARK: its own workings

    private func status() -> [String: Any] {
        let paused = settings["paused"] as? Bool ?? false
        let every = Double(max(1, settings["interval"] as? Int ?? 60)) * 60
        var next: Any = NSNull()
        if !paused, entries.count > 1 {
            // the photos it would have changed since it was last asked
            let now = Date().timeIntervalSince1970
            if changed <= 0 || changed > now { changed = now }
            let due = Int((now - changed) / every)
            if due > 0 {
                step(due)
                changed += Double(due) * every
                save()
            }
            next = changed + every
        }
        let used = entries.reduce(0) { $0 + size(of: $1.id) }
        return ["name": settings["name"] ?? Self.name, "photos": entries.count, "free": max(0, Self.space - used),
                "showing": showing ?? NSNull(), "paused": paused, "next": next, "clock": true, "hotspot": "off",
                "battery": NSNull(), "max": PhotoFile.fileMax]
    }

    private func show(_ id: String?) {
        showing = id
        changed = Date().timeIntervalSince1970
    }

    private func step(_ by: Int) {
        guard !entries.isEmpty else {
            showing = nil
            return
        }
        let at = entries.firstIndex { $0.id == showing } ?? 0
        let count = entries.count
        showing = entries[((at + by) % count + count) % count].id
    }

    private func place(_ id: String) -> URL {
        folder.appendingPathComponent(id + ".ifp")
    }

    private func file(_ id: String) -> Data? {
        guard !id.isEmpty, id.allSatisfy({ $0.isHexDigit }), entries.contains(where: { $0.id == id }) else { return nil }
        return try? Data(contentsOf: place(id))
    }

    private func size(of id: String) -> Int {
        let values = try? place(id).resourceValues(forKeys: [.fileSizeKey])
        return values?.fileSize ?? 0
    }

    private var record: URL { folder.appendingPathComponent("state.json") }

    private func save() {
        let state: [String: Any] = [
            "photos": entries.map { ["id": $0.id, "t": $0.added] as [String: Any] },
            "showing": showing ?? NSNull(), "changed": changed, "settings": settings,
        ]
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try? JSONSerialization.data(withJSONObject: state).write(to: record, options: .atomic)
    }

    private func load() -> Bool {
        guard let data = try? Data(contentsOf: record),
              let state = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return false }
        entries = (state["photos"] as? [[String: Any]] ?? []).compactMap { entry in
            guard let id = entry["id"] as? String, FileManager.default.fileExists(atPath: place(id).path) else { return nil }
            return Entry(id: id, added: entry["t"] as? Double ?? 0)
        }
        showing = state["showing"] as? String
        if let now = showing, !entries.contains(where: { $0.id == now }) { showing = entries.first?.id }
        changed = state["changed"] as? Double ?? 0
        for (name, value) in state["settings"] as? [String: Any] ?? [:] where settings[name] != nil {
            settings[name] = value
        }
        return true
    }

    /// The sample pictures that come with the app, as if they had been sent over the last days.
    private func seed() {
        let samples = (Bundle.main.urls(forResourcesWithExtension: "ifp", subdirectory: nil) ?? [])
            .filter { $0.lastPathComponent.hasPrefix("demo-") }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let now = Date().timeIntervalSince1970
        for (index, sample) in samples.enumerated() {
            guard let file = try? Data(contentsOf: sample), PhotoFile.thumbnail(of: file) != nil else { continue }
            let id = PhotoFile.id(of: file)
            guard (try? file.write(to: place(id), options: .atomic)) != nil else { continue }
            entries.append(Entry(id: id, added: now - Double(samples.count - index) * 86400))
        }
        show(entries.first?.id)
        save()
    }
}
