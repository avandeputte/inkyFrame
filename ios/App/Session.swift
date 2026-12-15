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
    /// Percent, from a frame that runs on a battery; nil on one that does not (or cannot tell).
    var battery: Int?

    init(_ json: [String: Any]) {
        photos = json["photos"] as? Int ?? 0
        free = json["free"] as? Int ?? 0
        showing = json["showing"] as? String
        paused = json["paused"] as? Bool ?? false
        if let seconds = json["next"] as? Double { next = Date(timeIntervalSince1970: seconds) }
        hotspot = json["hotspot"] as? String ?? "off"
        battery = json["battery"] as? Int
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
    /// The battery level in small print on the frame's picture. Nil for a frame that has no such setting.
    var batteryText: Bool?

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
        hang = Hang(json["hang"] as? String ?? "")
        paused = json["paused"] as? Bool ?? false
        batteryText = json["battery_text"] as? Bool
    }

    var json: [String: Any] {
        var all: [String: Any] = ["name": name, "interval": interval, "order": shuffle ? "shuffle" : "sequence",
                                  "quiet": quiet && quietFrom != quietTo ? ["from": quietFrom, "to": quietTo] as Any : NSNull(),
                                  "hang": hang.rawValue, "paused": paused]
        if let batteryText { all["battery_text"] = batteryText }
        return all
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
    var fetching = false  // a backup: the photos come from the frame
    var drawing = false  // a backup: its pictures are being made

    private var count: String { total == 1 ? "1 photo" : "\(total) photos" }

    var title: String {
        if drawing { return "Making pictures of the photos in the backup…" }
        if fetching {
            if total == 0 { return "Looking at what the backup already has…" }
            return overWiFi ? "Backing up \(count) over the frame's own Wi-Fi…"
                            : "Backing up photo \(min(done + 1, total)) of \(total)…"
        }
        return overWiFi ? "Sending \(count) over the frame's own Wi-Fi…"
                        : "Sending photo \(min(done + 1, total)) of \(total) over Bluetooth…"
    }
}

/// Everything the app knows about the frame it is talking to.
@MainActor
final class Session: ObservableObject {
    enum State: Equatable {
        case connecting
        case ready
        case offline(String)
    }

    /// What a backup or a restore says when the frame's own Wi-Fi could not be used. They never go over Bluetooth,
    /// where a photo takes minutes.
    static let noWiFi = "The \(Device.name) could not use the frame's own Wi-Fi, and a backup or a restore only goes over that network. When iOS asks to join the frame's network, choose Join, and keep the \(Device.name) close to the frame."

    let saved: SavedFrame
    private let link: FrameLink
    private let library: Library

    @Published private(set) var state = State.connecting
    /// The frame answered that it does not know this phone, as after a reset of the frame: only pairing again helps.
    @Published private(set) var unknownToFrame = false
    @Published private(set) var status: FrameStatus?
    @Published private(set) var settings = FrameSettings()
    @Published private(set) var photos: [FramePhoto] = []
    @Published private(set) var sending: Sending?
    @Published var problem: String?
    @Published var notice: String?
    @Published private(set) var backup: Backup?
    @Published private(set) var thumbnailsChanged = 0

    init(saved: SavedFrame, link: FrameLink, library: Library) {
        self.saved = saved
        self.link = link
        self.library = library
    }

    func open() async {
        state = .connecting
        unknownToFrame = false
        guard let key = library.key(for: saved.id), let kid = Wire.hex(saved.kid) else {
            unknownToFrame = true
            state = .offline(FrameError(code: "unpaired").localizedDescription)
            return
        }
        do {
            _ = try await link.connect(to: saved.peripheral, key: key, kid: kid)
            try await link.ask("time", ["t": Int(Date().timeIntervalSince1970), "tz": TimeZone.current.secondsFromGMT() / 60])
            settings = FrameSettings(try await link.ask("settings").json)
            library.rename(saved.id, to: settings.name)
            try await reload()
            await Backups.locate()
            backup = Backups.backup(of: saved.id)
            state = .ready
        } catch {
            unknownToFrame = (error as? FrameError)?.code == "unpaired"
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
        var changed = changed
        // only a frame that has the setting is sent it: settings from the backup of another frame may carry it
        if settings.batteryText == nil { changed.batteryText = nil }
        run {
            self.settings = FrameSettings(try await self.link.ask("set", changed.json).json)
            self.library.rename(self.saved.id, to: self.settings.name)
            self.status = FrameStatus(try await self.link.ask("status").json)
        }
    }

    /// Drops the frame from this phone. The frame is told when it can be reached; when it cannot, it keeps a key
    /// that nothing uses any more.
    func forget() async {
        if link.connected { _ = try? await link.ask("unpair") }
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

    /// A photo at full size, the way the frame shows it, its dots run together: from this phone's cache or the backup,
    /// else fetched from the frame, which takes a while over Bluetooth. `progress` is told how far the fetch is.
    func picture(_ id: String, progress: @escaping (Double) -> Void) async -> UIImage? {
        let hang = settings.hang
        if let image = Pictures.get(id, hang) { return image }
        if let backup, let image = UIImage(contentsOfFile: Backups.picture(id, in: backup.folder).path) { return image }
        // a photo that any backup on this phone holds, such as one just restored from it, is drawn from that file
        if let kept = await Self.fromBackups(id, hang: hang) {
            Pictures.put(id, hang, kept)
            return UIImage(data: kept)
        }
        guard state == .ready, sending == nil else { return nil }
        let fetched = try? await link.fetch(photo: id, progress: { got, size in
            progress(Double(got) / Double(max(size, 1)))
        })
        guard let file = fetched, PhotoFile.id(of: file) == id else { return nil }
        let drawn = await Task.detached(priority: .userInitiated) { () -> Data? in
            guard let frame = PhotoFile.panel(of: file) else { return nil }
            return Picture.jpeg(frame: frame, hang: hang)
        }.value
        guard let picture = drawn else { return nil }
        Pictures.put(id, hang, picture)
        return UIImage(data: picture)
    }

    /// The picture of a photo, made from the photo file that some backup on this phone holds. Nil when none does.
    private static func fromBackups(_ id: String, hang: Hang) async -> Data? {
        let places = Backups.all().map { Backups.file(id, in: $0.folder) }
        return await Task.detached(priority: .userInitiated) { () -> Data? in
            for place in places {
                guard let file = try? Data(contentsOf: place), PhotoFile.id(of: file) == id,
                      let frame = PhotoFile.panel(of: file) else { continue }
                return Picture.jpeg(frame: frame, hang: hang)
            }
            return nil
        }.value
    }

    // MARK: sending photos

    /// Sends photos over the frame's own Wi-Fi, one photo or many. Only what the Wi-Fi did not manage goes over
    /// Bluetooth, which is much slower.
    func send(_ items: [Prepared]) async {
        guard !items.isEmpty, sending == nil else { return }
        for item in items { Thumbnails.put(item.id, item.thumbnail) }
        // their full-size pictures too, while the phone has the photos at hand: opening one never waits for the frame
        let hang = settings.hang
        Task {
            for item in items {
                let file = item.file
                let picture = await Task.detached(priority: .utility) { () -> Data? in
                    guard let frame = PhotoFile.panel(of: file) else { return nil }
                    return Picture.jpeg(frame: frame, hang: hang)
                }.value
                if let picture { Pictures.put(item.id, hang, picture) }
            }
        }
        UIApplication.shared.isIdleTimerDisabled = true
        defer {
            UIApplication.shared.isIdleTimerDisabled = false
            sending = nil
        }
        var left = items
        // the frame inside the app has no network: its photos take the short way
        let wifi = !link.isDemo
        sending = Sending(done: 0, total: items.count, fraction: 0, overWiFi: wifi)
        do {
            if wifi {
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
        let rest = await overHotspot { http, base, token -> [Prepared] in
            var left = items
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
                self.sending?.done += 1
            }
            return left
        }
        return rest ?? items
    }

    /// Fetches photo files over the frame's own Wi-Fi into a backup. Returns the ids that still have to come.
    private func fetchOverHotspot(_ ids: [String], into folder: URL) async -> [String] {
        let rest = await overHotspot { http, base, token -> [String] in
            var left = ids
            for id in ids {
                var request = URLRequest(url: base.appendingPathComponent("photo").appendingPathComponent(id))
                request.timeoutInterval = 30
                request.setValue(token, forHTTPHeaderField: "X-Frame-Token")
                guard let (file, answer) = try? await http.data(for: request),
                      (answer as? HTTPURLResponse)?.statusCode == 200, PhotoFile.id(of: file) == id,
                      (try? Backups.keep(file, as: id, in: folder)) != nil else {
                    return left
                }
                left.removeAll { $0 == id }
                self.sending?.done += 1
            }
            return left
        }
        return rest ?? ids
    }

    /// Puts photo files of a backup on the frame over the frame's own Wi-Fi, and never over Bluetooth. Returns how
    /// many files in the backup could not be read, or nil when it stopped early and has said why.
    private func restoreOverHotspot(_ ids: [String], from folder: URL) async -> Int? {
        UIApplication.shared.isIdleTimerDisabled = true
        sending = Sending(done: 0, total: ids.count, fraction: 0, overWiFi: true)
        // a photo at a time from the backup's files, so that a large backup is never in memory whole
        let outcome = await overHotspot { http, base, token -> (skipped: Int, whole: Bool) in
            var skipped = 0
            for id in ids {
                // off the main thread: a file that iCloud has not downloaded yet is fetched while it is read
                let place = Backups.file(id, in: folder)
                let read = await Task.detached(priority: .userInitiated) { try? Data(contentsOf: place) }.value
                guard let file = read, PhotoFile.id(of: file) == id, let thumbnail = PhotoFile.thumbnail(of: file) else {
                    skipped += 1
                    continue
                }
                Thumbnails.put(id, thumbnail)
                var request = URLRequest(url: base.appendingPathComponent("photo"))
                request.httpMethod = "PUT"
                request.timeoutInterval = 30
                request.setValue(token, forHTTPHeaderField: "X-Frame-Token")
                guard let (_, answer) = try? await http.upload(for: request, from: file),
                      (answer as? HTTPURLResponse)?.statusCode == 200 else {
                    return (skipped, false)
                }
                self.sending?.done += 1
            }
            return (skipped, true)
        }
        UIApplication.shared.isIdleTimerDisabled = false
        let put = sending?.done ?? 0
        sending = nil
        _ = try? await reload()
        guard let outcome, outcome.whole else {
            problem = put == 0 ? Self.noWiFi
                : "The frame's own Wi-Fi was lost after \(put) of \(ids.count) photos. Restore again to put the rest back."
            return nil
        }
        return outcome.skipped
    }

    /// Has the frame bring up its own Wi-Fi, joins it and runs `work` there. Nil when the network could not be used.
    private func overHotspot<T>(_ work: @MainActor (URLSession, URL, String) async -> T) async -> T? {
        guard let details = try? await link.ask("hotspot_on").json,
              let ssid = details["ssid"] as? String, let psk = details["psk"] as? String,
              let base = URL(string: details["url"] as? String ?? ""), let token = details["token"] as? String else {
            return nil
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
            if hotspot == "failed" || hotspot == "off" { return nil }
            up = hotspot == "on"
        }
        guard up else { return nil }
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
                    if error.code == NEHotspotConfigurationError.userDenied.rawValue { return nil }
                }
            }
        }
        guard joined else { return nil }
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
        guard reachable else { return nil }
        return await work(http, base, token)
    }

    // MARK: backup

    /// How many photos of this frame's backup are no longer on the frame.
    var goneFromFrame: Int {
        guard let backup else { return 0 }
        let here = Set(photos.map(\.id))
        return backup.photos.filter { !here.contains($0) }.count
    }

    /// Copies the frame's photos and settings to this iPhone. Photos already in the backup are not fetched again.
    /// `keeping` leaves the photos in the backup that are no longer on the frame.
    func backUp(keeping: Bool) async {
        guard state == .ready, sending == nil else { return }
        UIApplication.shared.isIdleTimerDisabled = true
        sending = Sending(fetching: true)
        defer {
            UIApplication.shared.isIdleTimerDisabled = false
            sending = nil
        }
        do {
            await Backups.locate()
            settings = FrameSettings(try await link.ask("settings").json)
            try await reload()
            let ids = photos.map(\.id)
            let folder = try Backups.folder(for: saved.id, name: settings.name)
            var missing = ids.filter { !Backups.has($0, in: folder) }
            let fetched = missing.count
            // the frame inside the app has no network: its photos take the short way
            let wifi = !link.isDemo
            sending = Sending(done: 0, total: missing.count, fraction: 0, overWiFi: wifi, fetching: true)
            if wifi, !missing.isEmpty {
                missing = await fetchOverHotspot(missing, into: folder)
                if !missing.isEmpty {
                    // Not over Bluetooth instead: a photo takes minutes there. What came is kept, so the next
                    // backup only fetches the rest.
                    let came = fetched - missing.count
                    problem = came == 0 ? Self.noWiFi
                        : "The frame's own Wi-Fi was lost after \(came) of \(fetched) photos. Back up now again to fetch the rest."
                    return
                }
            }
            for id in missing {
                sending?.fraction = 0
                let file = try await link.fetch(photo: id) { got, size in
                    self.sending?.fraction = Double(got) / Double(max(size, 1))
                }
                guard PhotoFile.id(of: file) == id else { throw FrameError(code: "bad_photo") }
                try Backups.keep(file, as: id, in: folder)
                sending?.done += 1
            }
            var all = ids
            if keeping, let before = backup {
                all += before.photos.filter { !ids.contains($0) && Backups.has($0, in: folder) }
            }
            // a picture of every photo that any app can open, also for photos backed up before there were pictures
            let hang = settings.hang
            for id in all where !Backups.hasPicture(id, in: folder) {
                sending?.drawing = true
                let from = Backups.file(id, in: folder), to = Backups.picture(id, in: folder)
                await Task.detached(priority: .userInitiated) {
                    guard let file = try? Data(contentsOf: from), let frame = PhotoFile.panel(of: file),
                          let picture = Picture.jpeg(frame: frame, hang: hang) else { return }
                    try? picture.write(to: to, options: .atomic)
                }.value
            }
            try Backups.finish(folder, frame: saved.id, name: settings.name, settings: settings.json, photos: all)
            backup = Backups.backup(of: saved.id)
            notice = "\(all.count) photos and the settings are in the backup, \(fetched) of them new. It is in \(Backups.place)."
        } catch let error as FrameError where error.code == "bad_request" {
            problem = "The frame's software is too old to be backed up. Update the frame, then try again."
        } catch {
            fail(error)
        }
    }

    /// Puts the photos of a backup that the frame does not have on the frame, and the backup's settings if asked.
    func restore(_ backup: Backup, settings too: Bool) async {
        guard state == .ready, sending == nil else { return }
        let here = Set(photos.map(\.id))
        let missing = backup.photos.filter { !here.contains($0) }
        var unreadable = 0
        if link.isDemo {
            // the frame inside the app has no network; a batch at a time, so that a backup is never in memory whole
            for start in stride(from: 0, to: missing.count, by: 60) {
                var batch: [Prepared] = []
                for id in missing[start..<min(start + 60, missing.count)] {
                    let place = Backups.file(id, in: backup.folder)
                    let read = await Task.detached(priority: .userInitiated) { try? Data(contentsOf: place) }.value
                    if let file = read, PhotoFile.id(of: file) == id, let thumbnail = PhotoFile.thumbnail(of: file) {
                        batch.append(Prepared(id: id, file: file, thumbnail: thumbnail))
                    } else {
                        unreadable += 1
                    }
                }
                await send(batch)
                if problem != nil || state != .ready { return }
            }
        } else if !missing.isEmpty {
            guard let skipped = await restoreOverHotspot(missing, from: backup.folder) else { return }
            unreadable = skipped
        }
        if too, let wanted = backup.settings {
            apply(FrameSettings(wanted))
        }
        notice = "\(missing.count - unreadable) photos were put back on the frame."
            + (unreadable > 0 ? " \(unreadable) in the backup could not be read." : "")
    }
}
