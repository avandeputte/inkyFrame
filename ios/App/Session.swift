import CryptoKit
import Foundation
import NetworkExtension
import UIKit

struct FrameStatus {
    var photos = 0
    var free = 0
    var showing: String?
    var paused = false
    var next: Date?
    var hotspot = "off"

    init(_ json: [String: Any]) {
        photos = json["photos"] as? Int ?? 0
        free = json["free"] as? Int ?? 0
        showing = json["showing"] as? String
        paused = json["paused"] as? Bool ?? false
        if let seconds = json["next"] as? Double { next = Date(timeIntervalSince1970: seconds) }
        hotspot = json["hotspot"] as? String ?? "off"
    }
}

struct FrameSettings: Equatable {
    var name = "inkyFrame"
    var interval = 60
    var shuffle = false
    var quiet = false
    var quietFrom = 22 * 60
    var quietTo = 7 * 60
    var hang = Hang.landscape
    var paused = false

    init() {}

    init(_ json: [String: Any]) {
        name = json["name"] as? String ?? name
        interval = json["interval"] as? Int ?? interval
        shuffle = json["order"] as? String == "shuffle"
        if let hours = json["quiet"] as? [String: Any], let from = hours["from"] as? Int, let to = hours["to"] as? Int {
            quiet = true
            quietFrom = from
            quietTo = to
        }
        hang = Hang(rawValue: json["hang"] as? String ?? "") ?? .landscape
        paused = json["paused"] as? Bool ?? false
    }

    var json: [String: Any] {
        ["name": name, "interval": interval, "order": shuffle ? "shuffle" : "sequence",
         "quiet": quiet && quietFrom != quietTo ? ["from": quietFrom, "to": quietTo] as Any : NSNull(),
         "hang": hang.rawValue, "paused": paused]
    }
}

struct FramePhoto: Identifiable, Equatable {
    let id: String
    let added: Date
}

struct Sending: Equatable {
    var done = 0
    var total = 0
    var fraction = 0.0  // of the photo on its way
    var overWiFi = false
}

/// Everything the app knows about the frame it is talking to.
@MainActor
final class Session: ObservableObject {
    enum State: Equatable {
        case connecting
        case ready
        case offline(String)
    }

    /// From this many photos on, a batch goes over the frame's own Wi-Fi instead of Bluetooth.
    static let hotspotFrom = 6

    let saved: SavedFrame
    private let link: FrameLink
    private let library: Library

    @Published private(set) var state = State.connecting
    @Published private(set) var status: FrameStatus?
    @Published private(set) var settings = FrameSettings()
    @Published private(set) var photos: [FramePhoto] = []
    @Published private(set) var sending: Sending?
    @Published var problem: String?
    @Published private(set) var thumbnailsChanged = 0

    init(saved: SavedFrame, link: FrameLink, library: Library) {
        self.saved = saved
        self.link = link
        self.library = library
    }

    func open() async {
        state = .connecting
        guard let key = library.key(for: saved.id), let kid = Wire.hex(saved.kid) else {
            state = .offline(FrameError(code: "unpaired").localizedDescription)
            return
        }
        do {
            _ = try await link.connect(to: saved.peripheral, key: key, kid: kid)
            try await link.ask("time", ["t": Int(Date().timeIntervalSince1970), "tz": TimeZone.current.secondsFromGMT() / 60])
            settings = FrameSettings(try await link.ask("settings").json)
            library.rename(saved.id, to: settings.name)
            try await reload()
            state = .ready
        } catch {
            state = .offline(error.localizedDescription)
        }
    }

    func close() {
        link.disconnect()
    }

    /// Status and the list of photos, afresh.
    func reload() async throws {
        status = FrameStatus(try await link.ask("status").json)
        var all: [FramePhoto] = []
        var more = true
        while more {
            let page = try await link.ask("list", ["from": all.count]).json
            let entries = page["photos"] as? [[String: Any]] ?? []
            all += entries.compactMap { entry in
                guard let id = entry["id"] as? String else { return nil }
                return FramePhoto(id: id, added: Date(timeIntervalSince1970: entry["t"] as? Double ?? 0))
            }
            more = page["more"] as? Bool == true && !entries.isEmpty
        }
        photos = all
    }

    /// Runs something against the frame and shows what went wrong, if anything did.
    func run(_ work: @escaping () async throws -> Void) {
        Task {
            do {
                try await work()
            } catch {
                self.fail(error)
            }
        }
    }

    private func fail(_ error: Error) {
        if !link.connected {
            state = .offline(error.localizedDescription)
        } else {
            problem = error.localizedDescription
        }
    }

    func step(_ command: String) {
        run {
            try await self.link.ask(command)
            try await Task.sleep(nanoseconds: 300_000_000)
            self.status = FrameStatus(try await self.link.ask("status").json)
        }
    }

    func show(_ id: String) {
        run {
            try await self.link.ask("show", ["id": id])
            self.status?.showing = id
        }
    }

    func delete(_ ids: [String]) {
        run {
            try await self.link.ask("delete", ["ids": ids])
            try await self.reload()
        }
    }

    func apply(_ changed: FrameSettings) {
        run {
            self.settings = FrameSettings(try await self.link.ask("set", changed.json).json)
            self.library.rename(self.saved.id, to: self.settings.name)
            self.status = FrameStatus(try await self.link.ask("status").json)
        }
    }

    func forget() async {
        _ = try? await link.ask("unpair")
        link.disconnect()
        library.remove(saved.id)
    }

    func thumbnail(_ id: String) async -> UIImage? {
        if let image = Thumbnails.get(id) { return image }
        guard state == .ready, sending == nil, let answer = try? await link.ask("thumb", ["id": id]), !answer.blob.isEmpty else {
            return nil
        }
        Thumbnails.put(id, answer.blob)
        return UIImage(data: answer.blob)
    }

    // MARK: sending photos

    func send(_ items: [Prepared]) async {
        guard !items.isEmpty, sending == nil else { return }
        for item in items { Thumbnails.put(item.id, item.thumbnail) }
        UIApplication.shared.isIdleTimerDisabled = true
        defer {
            UIApplication.shared.isIdleTimerDisabled = false
            sending = nil
        }
        var left = items
        sending = Sending(done: 0, total: items.count, fraction: 0, overWiFi: items.count >= Self.hotspotFrom)
        do {
            if items.count >= Self.hotspotFrom {
                // whatever the hotspot did not manage goes over Bluetooth after all
                left = await sendOverHotspot(items)
                sending?.overWiFi = false
            }
            for item in left {
                sending?.fraction = 0
                _ = try await link.send(photo: item.file) { sent in
                    self.sending?.fraction = Double(sent) / Double(item.file.count)
                }
                sending?.done += 1
            }
            try await reload()
        } catch {
            _ = try? await reload()
            fail(error)
        }
    }

    /// Sends over the frame's own Wi-Fi. Returns the photos that still have to go.
    private func sendOverHotspot(_ items: [Prepared]) async -> [Prepared] {
        var left = items
        guard let details = try? await link.ask("hotspot_on").json,
              let ssid = details["ssid"] as? String, let psk = details["psk"] as? String,
              let base = URL(string: details["url"] as? String ?? ""), let token = details["token"] as? String else {
            return left
        }
        defer {
            NEHotspotConfigurationManager.shared.removeConfiguration(forSSID: ssid)
            Task { _ = try? await self.link.ask("hotspot_off") }
        }
        // the frame needs a few seconds to bring the network up
        var up = false
        for _ in 0..<30 where !up {
            try? await Task.sleep(nanoseconds: 1_000_000_000)
            let hotspot = (try? await link.ask("status").json)?["hotspot"] as? String
            if hotspot == "failed" || hotspot == "off" { return left }
            up = hotspot == "on"
        }
        guard up else { return left }
        // The phone has to see the new network in a scan before it can join, so the first try can come too early.
        var joined = false
        for attempt in 0..<4 where !joined {
            if attempt > 0 { try? await Task.sleep(nanoseconds: 4_000_000_000) }
            // the frame's network is open; a frame that names a password gets it
            let join = psk.isEmpty ? NEHotspotConfiguration(ssid: ssid) : NEHotspotConfiguration(ssid: ssid, passphrase: psk, isWEP: false)
            do {
                try await NEHotspotConfigurationManager.shared.apply(join)
                joined = true
            } catch let error as NSError {
                if error.domain == NEHotspotConfigurationErrorDomain {
                    if error.code == NEHotspotConfigurationError.alreadyAssociated.rawValue { joined = true }
                    // the person said no: do not ask again, Bluetooth will do
                    if error.code == NEHotspotConfigurationError.userDenied.rawValue { return left }
                }
            }
        }
        guard joined else { return left }
        let setup = URLSessionConfiguration.ephemeral
        setup.allowsCellularAccess = false
        setup.timeoutIntervalForRequest = 4
        setup.waitsForConnectivity = false
        let http = URLSession(configuration: setup)
        defer { http.invalidateAndCancel() }
        var reachable = false
        for _ in 0..<15 where !reachable {
            if let (_, answer) = try? await http.data(from: base.appendingPathComponent("ping")),
               (answer as? HTTPURLResponse)?.statusCode == 200 {
                reachable = true
            } else {
                try? await Task.sleep(nanoseconds: 1_000_000_000)
            }
        }
        guard reachable else { return left }
        for item in items {
            var request = URLRequest(url: base.appendingPathComponent("photo"))
            request.httpMethod = "PUT"
            request.timeoutInterval = 30
            request.setValue(token, forHTTPHeaderField: "X-Frame-Token")
            guard let (_, answer) = try? await http.upload(for: request, from: item.file),
                  (answer as? HTTPURLResponse)?.statusCode == 200 else {
                return left
            }
            left.removeAll { $0.id == item.id }
            sending?.done += 1
        }
        return left
    }
}
