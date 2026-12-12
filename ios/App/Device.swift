import Foundation

/// What the app's own texts call the thing it runs on.
enum Device {
    /// "iPad" or "iPhone".
    static let name: String = {
        var info = utsname()
        uname(&info)
        let machine = withUnsafeBytes(of: &info.machine) { bytes in
            String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
        }
        // a simulator reports the Mac's processor there, and the device it stands for in its environment
        let model = ProcessInfo.processInfo.environment["SIMULATOR_MODEL_IDENTIFIER"] ?? machine
        return model.hasPrefix("iPad") ? "iPad" : "iPhone"
    }()
}
