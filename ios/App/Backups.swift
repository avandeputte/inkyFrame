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

/// The backups, one folder per frame, in the app's Documents where the Files app shows them
/// (On My iPhone, inkyFrame, Backups). A folder holds `backup.json` and `photos/<id>.ifp`, the files as the frame
/// stores them.
enum Backups {
    static var root: URL {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Backups", isDirectory: true)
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
        try files.createDirectory(at: wanted.appendingPathComponent("photos", isDirectory: true),
                                  withIntermediateDirectories: true)
        return wanted
    }

    private static func existing(_ frame: String) -> URL? {
        let folders = (try? FileManager.default.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)) ?? []
        return folders.first { $0.lastPathComponent.hasSuffix(" " + frame) }
    }

    static func file(_ id: String, in folder: URL) -> URL {
        folder.appendingPathComponent("photos", isDirectory: true).appendingPathComponent(id + ".ifp")
    }

    static func has(_ id: String, in folder: URL) -> Bool {
        FileManager.default.fileExists(atPath: file(id, in: folder).path)
    }

    static func keep(_ data: Data, as id: String, in folder: URL) throws {
        guard !id.isEmpty, id.allSatisfy({ $0.isHexDigit }) else { throw CocoaError(.fileWriteInvalidFileName) }
        try data.write(to: file(id, in: folder), options: .atomic)
    }

    /// Writes down what the backup holds, and removes the photo files that are not part of it.
    static func finish(_ folder: URL, frame: String, name: String, settings: [String: Any], photos: [String]) throws {
        let about: [String: Any] = ["version": 1, "frame": frame, "name": name,
                                    "made": Int(Date().timeIntervalSince1970), "settings": settings, "photos": photos]
        try JSONSerialization.data(withJSONObject: about, options: [.prettyPrinted, .sortedKeys])
            .write(to: folder.appendingPathComponent("backup.json"), options: .atomic)
        let kept = Set(photos.map { $0 + ".ifp" })
        let inside = folder.appendingPathComponent("photos", isDirectory: true)
        for name in (try? FileManager.default.contentsOfDirectory(atPath: inside.path)) ?? [] where !kept.contains(name) {
            try? FileManager.default.removeItem(at: inside.appendingPathComponent(name))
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
