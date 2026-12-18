import CoreBluetooth
import CryptoKit
import Foundation

struct FrameError: LocalizedError {
    let code: String

    var errorDescription: String? {
        switch code {
        case "unpaired": return "The frame does not know this \(Device.name) any more. Pair it again."
        case "pairing_closed": return "Hold the button on the frame for two seconds, then try again."
        case "full": return "The frame's storage is full."
        case "bad_photo", "bad_size", "bad_hash": return "The photo did not arrive whole. Try again."
        case "timeout": return "The frame did not answer."
        case "unreachable": return "The frame was not found. A frame on a battery sleeps between photos: press the button on it, then try again."
        case "disconnected": return "The connection to the frame was lost."
        case "bluetooth": return "Bluetooth is off or not allowed for this app."
        case "not_found": return "That photo is no longer on the frame."
        default: return "The frame could not do that (\(code))."
        }
    }
}

struct Hello {
    let frameID: String
    let name: String
    let hardware: String
    let version: String
    let pairing: Bool
}

extension Hello {
    /// How the app names the button that opens pairing when held. A frame has one button in use, so it is
    /// "the button"; frame software from before that (0.7.0 on the ESP32 frame, 0.4.0 on the Raspberry Pi
    /// one) pairs with button D of four.
    var pairingButton: String {
        let mine = version.split(separator: ".").map { Int($0) ?? 0 }
        if mine.isEmpty { return "the button" }
        let first = hardware == "esp32" ? [0, 7, 0] : [0, 4, 0]
        return mine.lexicographicallyPrecedes(first) ? "button D" : "the button"
    }
}

/// One Bluetooth connection to a frame: finding it, the message exchange of docs/PROTOCOL.md, sending a photo.
@MainActor
final class FrameLink: NSObject, ObservableObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    nonisolated static let service = CBUUID(string: "8f2c29d1-af8b-4b48-baca-0ac479dfc34a")
    nonisolated static let rxID = CBUUID(string: "8f2c0001-af8b-4b48-baca-0ac479dfc34a")
    nonisolated static let txID = CBUUID(string: "8f2c0002-af8b-4b48-baca-0ac479dfc34a")
    nonisolated static let dataID = CBUUID(string: "8f2c0003-af8b-4b48-baca-0ac479dfc34a")

    struct Found: Identifiable, Equatable {
        let id: UUID
        var name: String
    }

    @Published private(set) var bluetoothOn = false
    @Published private(set) var found: [Found] = []
    @Published private(set) var connected = false

    private var central: CBCentralManager!
    private var peripherals: [UUID: CBPeripheral] = [:]
    private var peripheral: CBPeripheral?
    /// A frame this phone has hung up on, until Core Bluetooth says the connection is really gone.
    private var closing: CBPeripheral?
    private var rx: CBCharacteristic?
    private var tx: CBCharacteristic?
    private var dataPipe: CBCharacteristic?

    /// The frame inside the app, while that is the one connected to. It takes the place of everything Bluetooth.
    private var demo: DemoFrame?
    /// Whether the frame inside the app is the one connected to. It has no Wi-Fi of its own.
    var isDemo: Bool { demo != nil }

    private var key: SymmetricKey?
    private var kid = Data()
    private var session = ""
    private var counter = 0
    private var requestID = 0
    private var joiner = Wire.Joiner()

    private var wantScan = false
    private var poweredWaiters: [CheckedContinuation<Void, Never>] = []
    private var connecting: CheckedContinuation<Void, Error>?
    private var writing: CheckedContinuation<Void, Error>?
    private var ready: CheckedContinuation<Void, Never>?
    private var reply: CheckedContinuation<(json: [String: Any], blob: Data), Error>?
    private var busy = false
    private var waiters: [CheckedContinuation<Void, Never>] = []

    override init() {
        super.init()
        central = CBCentralManager(delegate: self, queue: nil)
    }

    // MARK: finding

    func startScan() {
        wantScan = true
        found = []
        if central.state == .poweredOn {
            central.scanForPeripherals(withServices: [Self.service])
        }
    }

    func stopScan() {
        wantScan = false
        if central.state == .poweredOn { central.stopScan() }
    }

    /// Connects to a frame seen in a scan or remembered from before, and says hello.
    func connect(to id: UUID, key: SymmetricKey? = nil, kid: Data = Data()) async throws -> Hello {
        if connected, demo == nil, peripheral?.identifier == id, rx != nil {
            // still connected to this very frame, as it is right after pairing: carry on with that connection
            if let key {
                self.key = key
                self.kid = kid
            }
            return try await hello()
        }
        disconnect()
        if id == DemoFrame.peripheral {
            demo = DemoFrame()
            connected = true
            return try await hello()
        }
        try await waitForBluetooth()
        // A connection that was only just hung up on is not gone yet. Its end, arriving late, would otherwise be
        // taken for the end of the connection that is about to be made.
        for _ in 0..<60 where closing != nil {
            try await Task.sleep(nanoseconds: 50_000_000)
        }
        closing = nil
        var target = peripherals[id] ?? central.retrievePeripherals(withIdentifiers: [id]).first
        if target == nil {
            // not remembered by the system: look for it for a few seconds
            central.scanForPeripherals(withServices: [Self.service])
            for _ in 0..<40 where peripherals[id] == nil {
                try await Task.sleep(nanoseconds: 250_000_000)
            }
            if !wantScan { central.stopScan() }
            target = peripherals[id]
        }
        guard let target else { throw FrameError(code: "unreachable") }
        peripherals[id] = target
        peripheral = target
        target.delegate = self
        self.key = key
        self.kid = kid
        try await withTimeout(20) { (done: CheckedContinuation<Void, Error>) in
            self.connecting = done
            self.central.connect(target)
        } onTimeout: {
            self.connecting?.resume(throwing: FrameError(code: "unreachable"))
            self.connecting = nil
            self.central.cancelPeripheralConnection(target)
        }
        connected = true
        return try await hello()
    }

    func disconnect() {
        if let peripheral {
            if central.state == .poweredOn, peripheral.state != .disconnected { closing = peripheral }
            central.cancelPeripheralConnection(peripheral)
        }
        dropped()
    }

    private func waitForBluetooth() async throws {
        if central.state == .unknown || central.state == .resetting {
            await withCheckedContinuation { poweredWaiters.append($0) }
        }
        guard central.state == .poweredOn else { throw FrameError(code: "bluetooth") }
    }

    // MARK: the exchange

    func hello() async throws -> Hello {
        if demo != nil {
            return Hello(frameID: DemoFrame.id, name: DemoFrame.name, hardware: "demo", version: "", pairing: false)
        }
        guard let peripheral else { throw FrameError(code: "disconnected") }
        let mtu = peripheral.maximumWriteValueLength(for: .withoutResponse)
        let answer = try await exchange("hello", ["mtu": mtu], encrypted: false).json
        session = answer["s"] as? String ?? ""
        counter = 0
        return Hello(frameID: answer["id"] as? String ?? "", name: answer["name"] as? String ?? "inkyFrame",
                     hardware: answer["hw"] as? String ?? "", version: answer["version"] as? String ?? "",
                     pairing: answer["pairing"] as? Bool ?? false)
    }

    /// Pairs while the frame's pairing window is open. Returns the key and its id, and uses them from then on.
    func pair(frameID: String, phoneName: String) async throws -> (key: SymmetricKey, kid: Data) {
        let mine = Curve25519.KeyAgreement.PrivateKey()
        let answer = try await exchange("pair", ["pub": mine.publicKey.rawRepresentation.base64EncodedString(),
                                                 "name": phoneName], encrypted: false).json
        guard let theirs = Data(base64Encoded: answer["pub"] as? String ?? ""),
              let kid = Wire.hex(answer["kid"] as? String ?? ""), kid.count == 4 else {
            throw FrameError(code: "failed")
        }
        let key = try Wire.pairingKey(mine: mine, theirs: theirs, frameID: frameID)
        self.key = key
        self.kid = kid
        return (key, kid)
    }

    /// One encrypted request. Says hello again once if the frame calls the session stale.
    @discardableResult
    func ask(_ command: String, _ args: [String: Any] = [:]) async throws -> (json: [String: Any], blob: Data) {
        if let demo {
            // a moment, as a frame takes one
            try await Task.sleep(nanoseconds: 80_000_000)
            return try demo.answer(command, args)
        }
        do {
            return try await exchange(command, args, encrypted: true)
        } catch let error as FrameError where error.code == "stale" {
            _ = try await hello()
            return try await exchange(command, args, encrypted: true)
        }
    }

    /// Sends a photo file over Bluetooth. Returns the photo's id.
    func send(photo file: Data, progress: @escaping (Int) -> Void) async throws -> String {
        if let demo {
            for part in 1...8 {
                try await Task.sleep(nanoseconds: 150_000_000)
                progress(file.count * part / 8)
            }
            return try demo.put(file)
        }
        let begin = try await ask("put_begin", ["size": file.count, "sha": PhotoFile.sha256(file)]).json
        if begin["have"] as? Bool == true { return begin["id"] as? String ?? "" }
        guard let peripheral, let dataPipe else { throw FrameError(code: "disconnected") }
        let room = peripheral.maximumWriteValueLength(for: .withoutResponse) - 4
        var offset = 0
        while offset < file.count {
            guard connected else { throw FrameError(code: "disconnected") }
            if !peripheral.canSendWriteWithoutResponse {
                await withCheckedContinuation { ready = $0 }
                continue
            }
            let end = min(offset + room, file.count)
            peripheral.writeValue(PhotoFile.littleEndian(UInt32(offset)) + file.subdata(in: offset..<end),
                                  for: dataPipe, type: .withoutResponse)
            offset = end
            progress(offset)
        }
        let done = try await ask("put_end").json
        return done["id"] as? String ?? ""
    }

    /// Fetches a photo file from the frame over Bluetooth, piece by piece.
    func fetch(photo id: String, progress: @escaping (Int, Int) -> Void) async throws -> Data {
        var file = Data()
        var size = 1
        while file.count < size {
            // whoever asked may have gone, such as a photo that was closed before it had come whole
            try Task.checkCancellation()
            let answer = try await ask("get", ["id": id, "at": file.count])
            size = answer.json["size"] as? Int ?? 0
            guard !answer.blob.isEmpty, size <= PhotoFile.fileMax, file.count + answer.blob.count <= size else {
                throw FrameError(code: "bad_photo")
            }
            file.append(answer.blob)
            progress(file.count, size)
        }
        return file
    }

    private func exchange(_ command: String, _ args: [String: Any], encrypted: Bool) async throws -> (json: [String: Any], blob: Data) {
        await lock()
        defer { unlock() }
        guard let peripheral, let rx, connected else { throw FrameError(code: "disconnected") }
        requestID += 1
        var request: [String: Any] = ["i": requestID, "c": command, "a": args]
        var body: Data
        if encrypted {
            guard let key else { throw FrameError(code: "unpaired") }
            counter += 1
            request["s"] = session
            request["n"] = counter
            body = try Wire.seal(JSONSerialization.data(withJSONObject: request), key: key, kid: kid, request: true)
        } else {
            body = try JSONSerialization.data(withJSONObject: request)
        }
        let size = peripheral.maximumWriteValueLength(for: .withoutResponse)
        let fragments = Wire.fragments(of: body, encrypted: encrypted, size: size)
        let answer = try await withTimeout(20) { (done: CheckedContinuation<(json: [String: Any], blob: Data), Error>) in
            self.reply = done
            Task { @MainActor in
                do {
                    for fragment in fragments {
                        try await withCheckedThrowingContinuation { (wrote: CheckedContinuation<Void, Error>) in
                            self.writing = wrote
                            peripheral.writeValue(fragment, for: rx, type: .withResponse)
                        }
                    }
                } catch {
                    self.reply?.resume(throwing: error)
                    self.reply = nil
                }
            }
        } onTimeout: {
            self.writing?.resume(throwing: FrameError(code: "timeout"))
            self.writing = nil
            self.reply?.resume(throwing: FrameError(code: "timeout"))
            self.reply = nil
        }
        guard answer.json["ok"] as? Bool == true else {
            throw FrameError(code: answer.json["e"] as? String ?? "failed")
        }
        return (answer.json["r"] as? [String: Any] ?? [:], answer.blob)
    }

    private func lock() async {
        if busy {
            await withCheckedContinuation { waiters.append($0) }
        } else {
            busy = true
        }
    }

    private func unlock() {
        if waiters.isEmpty {
            busy = false
        } else {
            waiters.removeFirst().resume()
        }
    }

    /// Runs `start`, which must keep the continuation somewhere; after `seconds` it calls `onTimeout`, which
    /// must resume that continuation with an error if it is still waiting.
    private func withTimeout<T>(_ seconds: Double, _ start: (CheckedContinuation<T, Error>) -> Void,
                                onTimeout: @escaping @MainActor () -> Void) async throws -> T {
        let timer = Task { @MainActor in
            try? await Task.sleep(nanoseconds: UInt64(seconds * 1_000_000_000))
            if !Task.isCancelled { onTimeout() }
        }
        defer { timer.cancel() }
        return try await withCheckedThrowingContinuation { start($0) }
    }

    private func dropped() {
        connected = false
        demo = nil
        peripheral = nil
        rx = nil
        tx = nil
        dataPipe = nil
        joiner = Wire.Joiner()
        let gone = FrameError(code: "disconnected")
        connecting?.resume(throwing: gone)
        connecting = nil
        writing?.resume(throwing: gone)
        writing = nil
        reply?.resume(throwing: gone)
        reply = nil
        ready?.resume()
        ready = nil
    }

    // MARK: CBCentralManagerDelegate
    // Core Bluetooth calls these on the main queue (the manager is made with queue nil).

    nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        MainActor.assumeIsolated {
            bluetoothOn = central.state == .poweredOn
            if central.state != .unknown && central.state != .resetting {
                poweredWaiters.forEach { $0.resume() }
                poweredWaiters = []
            }
            if central.state == .poweredOn {
                if wantScan { central.scanForPeripherals(withServices: [Self.service]) }
            } else if demo == nil {
                // the frame inside the app needs no Bluetooth
                closing = nil
                dropped()
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                                    advertisementData: [String: Any], rssi RSSI: NSNumber) {
        let name = advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? peripheral.name ?? "inkyFrame"
        MainActor.assumeIsolated {
            peripherals[peripheral.identifier] = peripheral
            if !found.contains(where: { $0.id == peripheral.identifier }) {
                found.append(Found(id: peripheral.identifier, name: name))
            }
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        peripheral.discoverServices([Self.service])
    }

    nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated {
            if peripheral === closing {
                closing = nil
                return
            }
            guard peripheral === self.peripheral else { return }
            dropped()
        }
    }

    nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated {
            if peripheral === closing {
                // the end of a connection this phone hung up on itself: nothing that is in use now
                closing = nil
                return
            }
            guard peripheral === self.peripheral else { return }
            dropped()
        }
    }

    // MARK: CBPeripheralDelegate

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard let service = peripheral.services?.first(where: { $0.uuid == Self.service }) else {
            MainActor.assumeIsolated { self.disconnect() }
            return
        }
        peripheral.discoverCharacteristics([Self.rxID, Self.txID, Self.dataID], for: service)
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        MainActor.assumeIsolated {
            guard peripheral === self.peripheral else { return }
            for characteristic in service.characteristics ?? [] {
                switch characteristic.uuid {
                case Self.rxID: rx = characteristic
                case Self.txID: tx = characteristic
                case Self.dataID: dataPipe = characteristic
                default: break
                }
            }
            guard rx != nil, dataPipe != nil, let tx else {
                disconnect()
                return
            }
            peripheral.setNotifyValue(true, for: tx)
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated {
            guard peripheral === self.peripheral, characteristic.uuid == Self.txID else { return }
            if error == nil && characteristic.isNotifying {
                connecting?.resume()
                connecting = nil
            } else {
                disconnect()
            }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated {
            guard peripheral === self.peripheral else { return }
            if let error {
                writing?.resume(throwing: error)
            } else {
                writing?.resume()
            }
            writing = nil
        }
    }

    nonisolated func peripheralIsReady(toSendWriteWithoutResponse peripheral: CBPeripheral) {
        MainActor.assumeIsolated {
            ready?.resume()
            ready = nil
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        guard characteristic.uuid == Self.txID, let fragment = characteristic.value else { return }
        MainActor.assumeIsolated {
            guard peripheral === self.peripheral, let message = joiner.add(fragment) else { return }
            var body = message.body
            if message.encrypted {
                guard let key, let opened = try? Wire.open(body, key: key, kid: kid, request: false) else { return }
                body = opened
            }
            guard let parts = Wire.split(body) else { return }
            reply?.resume(returning: parts)
            reply = nil
        }
    }
}
