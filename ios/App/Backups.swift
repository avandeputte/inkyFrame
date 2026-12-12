import Foundation

/// A copy of a frame's photos and settings on this iPhone.
struct Backup: Identifiable {
    let folder: URL
    let frame: String  // the frame's own id
    let name: String
    let made: Date
    let settings: [String: Any]?
    let photos: [String]  // ids, in the order the frame showed them

    var id: String { frame }
}

/// The backups, one folder per frame. They are kept in the app's own folder in iCloud Drive (iCloud Drive,
/// inkyFrame, Backups), or, on an iPhone without iCloud Drive, in the app's Documents, which the Files app shows
/// under On My iPhone, inkyFrame, Backups. A folder holds `backup.json` and `photos/<id>.ifp`, the files as the
/// frame stores them, and `pictures/<id>.jpg`, the same photos as pictures any app can open.
@MainActor
enum Backups {
    /// The app's folder in iCloud Drive, once `locate` has found it.
    private static var cloud: URL?
    private static var located = false

    private static var local: URL {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Backups", isDirectory: true)
    }

    static var root: URL { cloud ?? local }

    /// Whether the backups are in iCloud Drive (true) or only on this iPhone.
    static var inCloud: Bool { cloud != nil }

    /// Where a person finds the backups, in words.
    static var place: String {
        inCloud ? "iCloud Drive, in the inkyFrame folder, under Backups"
                : "the Files app, under On My \(Device.name), inkyFrame, Backups, because iCloud Drive is not on for this \(Device.name)"
    }

    /// Finds the app's folder in iCloud Drive, which can take a moment the first time, and moves backups that
    /// were made on the iPhone before into it. Call it before the backups are read or written.
    static func locate() async {
        guard !located else { return }
        let before = local
        cloud = await Task.detached(priority: .userInitiated) { () -> URL? in
            let files = FileManager.default
            guard let container = files.url(forUbiquityContainerIdentifier: nil) else { return nil }
            let folder = container.appendingPathComponent("Documents", isDirectory: true)
                .appendingPathComponent("Backups", isDirectory: true)
            do {
                try files.createDirectory(at: folder, withIntermediateDirectories: true)
            } catch {
                return nil
            }
            for old in (try? files.contentsOfDirectory(at: before, includingPropertiesForKeys: nil)) ?? [] {
                let target = folder.appendingPathComponent(old.lastPathComponent, isDirectory: true)
                if !files.fileExists(atPath: target.path) {
                    try? files.setUbiquitous(true, itemAt: old, destinationURL: target)
                }
            }
            return folder
        }.value
        located = true
    }

    /// The folder for a frame's backup, made if need be and named after the frame as it is called now.
    static func folder(for frame: String, name: String) throws -> URL {
        let files = FileManager.default
        let clean = name.components(separatedBy: CharacterSet(charactersIn: "/:\\")).joined(separator: "-")
            .trimmingCharacters(in: .whitespaces)
        let wanted = root.appendingPathComponent((clean.isEmpty ? "inkyFrame" : clean) + " " + frame, isDirectory: true)
        try files.createDirectory(at: root, withIntermediateDirectories: true)
        if let old = existing(frame), old.lastPathComponent != wanted.lastPathComponent {
            try files.moveItem(at: old, to: wanted)
        }
        for part in ["photos", "pictures"] {
            try files.createDirectory(at: wanted.appendingPathComponent(part, isDirectory: true),
                                      withIntermediateDirectories: true)
        }
        return wanted
    }

    private static func existing(_ frame: String) -> URL? {
        let folders = (try? FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)) ?? []
        return folders.first { $0.lastPathComponent.hasSuffix(" " + frame) }
    }

    static func file(_ id: String, in folder: URL) -> URL {
        folder.appendingPathComponent("photos", isDirectory: true).appendingPathComponent(id + ".ifp")
    }

    /// The picture of a photo that any app can open.
    static func picture(_ id: String, in folder: URL) -> URL {
        folder.appendingPathComponent("pictures", isDirectory: true).appendingPathComponent(id + ".jpg")
    }

    /// Whether the backup has this photo; one that iCloud keeps but has not downloaded to this iPhone counts.
    static func has(_ id: String, in folder: URL) -> Bool {
        present(file(id, in: folder))
    }

    static func hasPicture(_ id: String, in folder: URL) -> Bool {
        present(picture(id, in: folder))
    }

    private static func present(_ kept: URL) -> Bool {
        let waiting = kept.deletingLastPathComponent().appendingPathComponent("." + kept.lastPathComponent + ".icloud")
        return FileManager.default.fileExists(atPath: kept.path) || FileManager.default.fileExists(atPath: waiting.path)
    }

    static func keep(_ data: Data, as id: String, in folder: URL) throws {
        guard !id.isEmpty, id.allSatisfy({ $0.isHexDigit }) else { throw CocoaError(.fileWriteInvalidFileName) }
        try data.write(to: file(id, in: folder), options: .atomic)
    }

    /// Writes down what the backup holds, and removes the photo files and pictures that are not part of it.
    static func finish(_ folder: URL, frame: String, name: String, settings: [String: Any], photos: [String]) throws {
        let about: [String: Any] = ["version": 1, "frame": frame, "name": name,
                                    "made": Int(Date().timeIntervalSince1970), "settings": settings, "photos": photos]
        try JSONSerialization.data(withJSONObject: about, options: [.prettyPrinted, .sortedKeys])
            .write(to: folder.appendingPathComponent("backup.json"), options: .atomic)
        for (part, ending) in [("photos", ".ifp"), ("pictures", ".jpg")] {
            let kept = Set(photos.flatMap { [$0 + ending, "." + $0 + ending + ".icloud"] })
            let inside = folder.appendingPathComponent(part, isDirectory: true)
            for name in (try? FileManager.default.contentsOfDirectory(atPath: inside.path)) ?? [] where !kept.contains(name) {
                try? FileManager.default.removeItem(at: inside.appendingPathComponent(name))
            }
        }
    }

    static func read(_ folder: URL) -> Backup? {
        guard let data = try? Data(contentsOf: folder.appendingPathComponent("backup.json")),
              let about = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let frame = about["frame"] as? String, let photos = about["photos"] as? [String] else {
            return nil
        }
        return Backup(folder: folder, frame: frame, name: about["name"] as? String ?? "inkyFrame",
                      made: Date(timeIntervalSince1970: about["made"] as? Double ?? 0),
                      settings: about["settings"] as? [String: Any], photos: photos)
    }

    /// The backup of one frame, if there is one.
    static func backup(of frame: String) -> Backup? {
        existing(frame).flatMap(read)
    }

    /// Every backup on this iPhone, the newest first.
    static func all() -> [Backup] {
        let folders = (try? FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)) ?? []
        return folders.compactMap(read).sorted { $0.made > $1.made }
    }
}
