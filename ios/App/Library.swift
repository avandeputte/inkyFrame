import CryptoKit
import Foundation
import Security
import UIKit

/// A frame this phone is paired with.
struct SavedFrame: Codable, Identifiable, Equatable {
    var id: String  // the frame's own id
    var name: String
    var peripheral: UUID
    var kid: String
}

/// The paired frames (their keys in the Keychain) and the thumbnails already seen.
@MainActor
final class Library: ObservableObject {
    @Published private(set) var frames: [SavedFrame] = []
    private let defaultsKey = "frames"

    init() {
        if let data = UserDefaults.standard.data(forKey: defaultsKey),
           let saved = try? JSONDecoder().decode([SavedFrame].self, from: data) {
            frames = saved
        }
    }

    func save(_ frame: SavedFrame, key: SymmetricKey) {
        frames.removeAll { $0.id == frame.id }
        frames.append(frame)
        store()
        let bytes = key.withUnsafeBytes { Data($0) }
        SecItemDelete(query(frame.id) as CFDictionary)
        var item = query(frame.id)
        item[kSecValueData as String] = bytes
        item[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlock
        SecItemAdd(item as CFDictionary, nil)
    }

    /// Lists the frame inside the app (DemoFrame) like a paired one. It needs no key, but every frame has one.
    func addDemo() -> SavedFrame {
        let saved = SavedFrame(id: DemoFrame.id, name: DemoFrame.name, peripheral: DemoFrame.peripheral, kid: "00000000")
        save(saved, key: SymmetricKey(size: .bits256))
        Setup.begin(saved.id)
        return saved
    }

    func rename(_ id: String, to name: String) {
        guard let index = frames.firstIndex(where: { $0.id == id }), frames[index].name != name else { return }
        frames[index].name = name
        store()
    }

    func remove(_ id: String) {
        frames.removeAll { $0.id == id }
        store()
        Setup.finished(id)
        SecItemDelete(query(id) as CFDictionary)
    }

    func key(for id: String) -> SymmetricKey? {
        var item = query(id)
        item[kSecReturnData as String] = true
        var out: CFTypeRef?
        guard SecItemCopyMatching(item as CFDictionary, &out) == errSecSuccess, let data = out as? Data else { return nil }
        return SymmetricKey(data: data)
    }

    private func store() {
        UserDefaults.standard.set(try? JSONEncoder().encode(frames), forKey: defaultsKey)
    }

    private func query(_ id: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: "inkyFrame", kSecAttrAccount as String: id]
    }
}

/// Photos at full size by photo id and by how the frame hung when they were drawn, kept on disk so that a photo
/// is fetched from the frame once.
enum Pictures {
    private static let folder: URL = {
        let url = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0].appendingPathComponent("pictures")
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }()

    private static func place(_ id: String, _ hang: Hang) -> URL {
        folder.appendingPathComponent(id + "-" + hang.rawValue + ".png")
    }

    static func get(_ id: String, _ hang: Hang) -> UIImage? {
        guard id.allSatisfy({ $0.isHexDigit }) else { return nil }
        return UIImage(contentsOfFile: place(id, hang).path)
    }

    static func put(_ id: String, _ hang: Hang, _ data: Data) {
        guard id.allSatisfy({ $0.isHexDigit }) else { return }
        try? data.write(to: place(id, hang))
    }
}

/// Thumbnails by photo id, kept on disk so that a list does not fetch them over Bluetooth twice.
enum Thumbnails {
    private static let folder: URL = {
        let url = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0].appendingPathComponent("thumbnails")
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }()

    static func get(_ id: String) -> UIImage? {
        guard id.allSatisfy({ $0.isHexDigit }) else { return nil }
        return UIImage(contentsOfFile: folder.appendingPathComponent(id + ".jpg").path)
    }

    static func put(_ id: String, _ data: Data) {
        guard id.allSatisfy({ $0.isHexDigit }) else { return }
        try? data.write(to: folder.appendingPathComponent(id + ".jpg"))
    }
}
