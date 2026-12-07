import CryptoKit
import Foundation

/// Messages as they travel over Bluetooth (docs/PROTOCOL.md): fragments, encryption, the pairing key.
enum Wire {
    static let first: UInt8 = 0x01
    static let last: UInt8 = 0x02
    static let encrypted: UInt8 = 0x04
    static let messageMax = 16384

    /// Cuts a message into fragments of at most `size` bytes, flag byte included.
    static func fragments(of body: Data, encrypted: Bool, size: Int) -> [Data] {
        let room = max(1, size - 1)
        var out: [Data] = []
        var start = 0
        repeat {
            let end = min(start + room, body.count)
            var flags: UInt8 = encrypted ? Wire.encrypted : 0
            if start == 0 { flags |= first }
            if end == body.count { flags |= last }
            out.append(Data([flags]) + body.subdata(in: start..<end))
            start = end
        } while start < body.count
        return out
    }

    /// Joins fragments back into messages.
    struct Joiner {
        private var parts: Data?
        private var flags: UInt8 = 0

        /// Give it each fragment; it returns a message (and whether it is encrypted) when one is whole.
        mutating func add(_ fragment: Data) -> (body: Data, encrypted: Bool)? {
            guard let mark = fragment.first else { return nil }
            if mark & Wire.first != 0 {
                parts = Data()
                flags = mark
            }
            guard parts != nil else { return nil }
            parts!.append(fragment.dropFirst())
            if parts!.count > Wire.messageMax {
                parts = nil
                return nil
            }
            guard mark & Wire.last != 0 else { return nil }
            let body = parts!
            parts = nil
            return (body, flags & Wire.encrypted != 0)
        }
    }

    static func seal(_ body: Data, key: SymmetricKey, kid: Data, request: Bool) throws -> Data {
        let nonce = AES.GCM.Nonce()
        let box = try AES.GCM.seal(body, using: key, nonce: nonce, authenticating: Data((request ? "Q" : "R").utf8))
        return kid + Data(nonce) + box.ciphertext + box.tag
    }

    static func open(_ message: Data, key: SymmetricKey, kid: Data, request: Bool) throws -> Data {
        let bytes = Data(message)  // indexes from zero
        guard bytes.count >= 4 + 12 + 16, bytes.prefix(4) == kid else { throw WireError.notOurs }
        let box = try AES.GCM.SealedBox(nonce: AES.GCM.Nonce(data: bytes.subdata(in: 4..<16)),
                                        ciphertext: bytes.subdata(in: 16..<(bytes.count - 16)),
                                        tag: bytes.suffix(16))
        return try AES.GCM.open(box, using: key, authenticating: Data((request ? "Q" : "R").utf8))
    }

    /// The key both sides derive when pairing.
    static func pairingKey(mine: Curve25519.KeyAgreement.PrivateKey, theirs: Data, frameID: String) throws -> SymmetricKey {
        let shared = try mine.sharedSecretFromKeyAgreement(with: Curve25519.KeyAgreement.PublicKey(rawRepresentation: theirs))
        return shared.hkdfDerivedSymmetricKey(using: SHA256.self, salt: Data(frameID.utf8),
                                              sharedInfo: Data("inkyFrame pair 1".utf8), outputByteCount: 32)
    }

    /// A message body is JSON, then optionally a zero byte and binary data.
    static func split(_ body: Data) -> (json: [String: Any], blob: Data)? {
        let bytes = Data(body)
        let cut = bytes.firstIndex(of: 0) ?? bytes.count
        guard let json = try? JSONSerialization.jsonObject(with: bytes.prefix(cut)) as? [String: Any] else { return nil }
        return (json, cut < bytes.count ? bytes.suffix(from: cut + 1) : Data())
    }

    static func hex(_ text: String) -> Data? {
        guard text.count % 2 == 0 else { return nil }
        var out = Data()
        var index = text.startIndex
        while index < text.endIndex {
            let next = text.index(index, offsetBy: 2)
            guard let byte = UInt8(text[index..<next], radix: 16) else { return nil }
            out.append(byte)
            index = next
        }
        return out
    }
}

enum WireError: Error {
    case notOurs
}
