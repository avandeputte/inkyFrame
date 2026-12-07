import Foundation

/// The six inks of the Spectra 6 glass and the sizes of the Inky Impression 13.3. See docs/PROTOCOL.md.
enum Panel {
    static let width = 1600
    static let height = 1200
    static let frameBytes = width * height / 2

    /// Ink codes as the panel takes them, in the order used everywhere here: black, white, yellow, red, blue, green.
    static let codes: [UInt8] = [0, 1, 2, 3, 5, 6]
    /// The pure colours.
    static let pure: [(Double, Double, Double)] = [(0, 0, 0), (255, 255, 255), (255, 255, 0), (255, 0, 0), (0, 0, 255), (0, 255, 0)]
    /// How the inks really look (Pimoroni's measured palette for this glass).
    static let seen: [(Double, Double, Double)] = [(0, 0, 0), (161, 164, 165), (208, 190, 71), (156, 72, 75), (61, 59, 94), (58, 91, 70)]
}

/// How the frame hangs. The frame only stores this; the app turns every photo before sending it.
enum Hang: String, CaseIterable, Identifiable {
    case landscape
    case portrait

    /// What a frame says; anything that is not a portrait is a landscape.
    init(_ text: String) {
        self = text.hasPrefix("portrait") ? .portrait : .landscape
    }

    var id: String { rawValue }
    var upright: Bool { self == .portrait }
    /// Size of a photo the way a person looks at it.
    var width: Int { upright ? Panel.height : Panel.width }
    var height: Int { upright ? Panel.width : Panel.height }

    var title: String {
        switch self {
        case .landscape: return "Landscape"
        case .portrait: return "Portrait"
        }
    }
}
