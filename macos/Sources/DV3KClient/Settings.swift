import Foundation
import Observation

// Persisted settings (UserDefaults), the Mac counterpart of the Linux app's
// GuiSettings -- D-Star identity, ThumbDV and audio devices so far.
@MainActor
@Observable
final class AppSettings {
    var callsign: String { didSet { save("callsign", callsign) } }
    // The letter after the callsign in MY and the DExtra login ("ZL2MIM C").
    var moduleSuffix: String { didSet { save("moduleSuffix", moduleSuffix) } }
    // Up to 20 characters sent with every transmission.
    var txMessage: String { didSet { save("txMessage", txMessage) } }
    // A serial device (/dev/cu.usbserial-...) or host:port for an AMBEServer.
    var thumbdv: String { didSet { save("thumbdv", thumbdv) } }
    // Device names; "" means the system default.
    var inputDevice: String { didSet { save("inputDevice", inputDevice) } }
    var inputChannel: Int { didSet { save("inputChannel", inputChannel) } }
    var outputDevice: String { didSet { save("outputDevice", outputDevice) } }

    // The reflector and module picked last, picked again at launch.
    var reflector: String { didSet { save("reflector", reflector) } }
    var module: String { didSet { save("module", module) } }

    // Volume sliders, 0..100 with 50 = unity, and Speaker's Auto level box,
    // as on Linux; applied live.
    var micVolume: Int { didSet { save("micVolume", micVolume) } }
    var speakerVolume: Int { didSet { save("speakerVolume", speakerVolume) } }
    var autoLevel: Bool { didSet { save("autoLevel", autoLevel) } }

    // Reflector+module pairs, e.g. "XLX098 G", in the order added.
    var favourites: [String] { didSet { save("favourites", favourites) } }

    init() {
        Self.migrateFromBareExecutable()
        let d = UserDefaults.standard
        callsign = d.string(forKey: "callsign") ?? ""
        moduleSuffix = d.string(forKey: "moduleSuffix") ?? "B"
        txMessage = d.string(forKey: "txMessage") ?? ""
        thumbdv = d.string(forKey: "thumbdv") ?? AppSettings.serialPorts().first ?? ""
        inputDevice = d.string(forKey: "inputDevice") ?? ""
        inputChannel = max(1, d.integer(forKey: "inputChannel"))
        outputDevice = d.string(forKey: "outputDevice") ?? ""
        reflector = d.string(forKey: "reflector") ?? ""
        module = d.string(forKey: "module") ?? "A"
        micVolume = d.object(forKey: "micVolume") as? Int ?? 50
        speakerVolume = d.object(forKey: "speakerVolume") as? Int ?? 50
        autoLevel = d.object(forKey: "autoLevel") as? Bool ?? true
        favourites = d.stringArray(forKey: "favourites") ?? []
    }

    // Run as a bare executable (.build/debug/DV3KClient), the app has no
    // bundle identifier and keeps its settings under "DV3KClient"; as
    // DV3K Client.app they live under its identifier. The first time the
    // app finds none of its own, it takes those over.
    private static let keys = ["callsign", "moduleSuffix", "txMessage", "thumbdv", "inputDevice", "inputChannel",
                               "outputDevice", "reflector", "module"]

    private static func migrateFromBareExecutable() {
        let d = UserDefaults.standard
        guard Bundle.main.bundleIdentifier != nil, d.object(forKey: "callsign") == nil,
              let old = UserDefaults(suiteName: "DV3KClient"), old.object(forKey: "callsign") != nil
        else { return }
        for key in keys {
            if let value = old.object(forKey: key) { d.set(value, forKey: key) }
        }
    }

    private func save(_ key: String, _ value: Any) {
        UserDefaults.standard.set(value, forKey: key)
    }

    // USB serial adapters, where a ThumbDV shows up (FTDI: cu.usbserial-*).
    static func serialPorts() -> [String] {
        let names = (try? FileManager.default.contentsOfDirectory(atPath: "/dev")) ?? []
        return names.filter { $0.hasPrefix("cu.usbserial") || $0.hasPrefix("cu.usbmodem") }
            .sorted().map { "/dev/" + $0 }
    }
}
