import Foundation
import Observation

// Persisted settings (UserDefaults), the Mac counterpart of the Linux app's
// GuiSettings -- D-Star identity, ThumbDV and audio devices so far.
@MainActor
@Observable
final class AppSettings {
    var callsign: String { didSet { save("callsign", callsign) } }
    // MYCALL2: a separate 4-character header field, blank by default.
    var suffix: String { didSet { save("suffix", suffix) } }
    // Which of the operator's D-Star terminals this app is: the letter in
    // the 8th byte of MY and of the login ("ZL2MIM C").
    var moduleSuffix: String { didSet { save("moduleSuffix", moduleSuffix) } }
    // Up to 20 characters sent with every transmission.
    var txMessage: String { didSet { save("txMessage", txMessage) } }

    // Where the ThumbDV is: a local serial device, or one served over UDP
    // by AMBEServer on another machine. Both sets of fields are kept, so
    // switching the mode doesn't lose the other one.
    enum ThumbDVMode: String { case serial, network }
    var thumbdvMode: ThumbDVMode { didSet { save("thumbdvMode", thumbdvMode.rawValue) } }
    var thumbdvDevice: String { didSet { save("thumbdvDevice", thumbdvDevice) } }
    var thumbdvHost: String { didSet { save("thumbdvHost", thumbdvHost) } }
    var thumbdvPort: Int { didSet { save("thumbdvPort", thumbdvPort) } }

    // What DV3KSession.openThumbDV() takes: the serial path, or "host:port".
    // Empty when the chosen mode isn't filled in yet.
    var thumbdvTarget: String {
        switch thumbdvMode {
        case .serial: return thumbdvDevice
        case .network: return thumbdvHost.isEmpty ? "" : "\(thumbdvHost):\(thumbdvPort)"
        }
    }
    // Device names; "" means the system default.
    var inputDevice: String { didSet { save("inputDevice", inputDevice) } }
    var inputChannel: Int { didSet { save("inputChannel", inputChannel) } }
    var outputDevice: String { didSet { save("outputDevice", outputDevice) } }

    // The reflector and module picked last, picked again at launch; module
    // "" means none chosen ("Select module...").
    var reflector: String { didSet { save("reflector", reflector) } }
    var module: String { didSet { save("module", module) } }

    // Volume sliders, 0..100 with 50 = unity, and Speaker's Auto level box,
    // as on Linux; applied live.
    var micVolume: Int { didSet { save("micVolume", micVolume) } }
    var speakerVolume: Int { didSet { save("speakerVolume", speakerVolume) } }
    var autoLevel: Bool { didSet { save("autoLevel", autoLevel) } }

    // Reflector+module pairs, e.g. "XLX098 G", in the order added.
    var favourites: [String] { didSet { save("favourites", favourites) } }

    // The mode switch: D-Star, DMR or YSF, picked again at launch.
    enum Mode: String { case dstar, dmr, ysf }
    var mode: Mode { didSet { save("mode", mode.rawValue) } }

    // DMR, as the Linux Settings' DMR box: the DMR ID (0 = not set), shared
    // by both networks, and the network the DMR mode is on.
    var dmrId: Int { didSet { save("dmrId", dmrId) } }
    enum DmrNetwork: String, CaseIterable {
        case brandmeister, tgif
        var name: String { self == .tgif ? "TGIF" : "BrandMeister" }
    }
    var dmrNetwork: DmrNetwork { didSet { save("dmrNetwork", dmrNetwork.rawValue) } }
    // BrandMeister (Open DMR Terminal): a master
    // ("5051.master.brandmeister.network", or host:port) and its Hotspot
    // Security password.
    var bmServer: String { didSet { save("bmServer", bmServer) } }
    var bmPassword: String { didSet { save("bmPassword", bmPassword) } }
    // TGIF (Homebrew/MMDVM): server, Hotspot Security Key, the optional
    // 2-digit ID suffix (ESSID) and the RPTC fields shown on its dashboard.
    var tgifServer: String { didSet { save("tgifServer", tgifServer) } }
    var tgifPassword: String { didSet { save("tgifPassword", tgifPassword) } }
    var dmrIdSuffix: String { didSet { save("dmrIdSuffix", dmrIdSuffix) } }
    var dmrLatitude: Double { didSet { save("dmrLatitude", dmrLatitude) } }
    var dmrLongitude: Double { didSet { save("dmrLongitude", dmrLongitude) } }
    var dmrLocation: String { didSet { save("dmrLocation", dmrLocation) } }
    var dmrDescription: String { didSet { save("dmrDescription", dmrDescription) } }
    var dmrUrl: String { didSet { save("dmrUrl", dmrUrl) } }
    // The talkgroup box (a talkgroup, or a DMR ID when Private call is on).
    var dmrTalkgroup: Int { didSet { save("dmrTalkgroup", dmrTalkgroup) } }
    var dmrPrivateCall: Bool { didSet { save("dmrPrivateCall", dmrPrivateCall) } }
    // Favourites, one list per network as on Linux (dmr_favourites.json,
    // dmr_favourites_tgif.json): talkgroup numbers differ between them.
    var bmFavourites: [DmrFavourite] {
        didSet { save("dmrFavourites", (try? JSONEncoder().encode(bmFavourites)) ?? Data()) }
    }
    var tgifFavourites: [DmrFavourite] {
        didSet { save("tgifFavourites", (try? JSONEncoder().encode(tgifFavourites)) ?? Data()) }
    }
    // The chosen network's.
    var dmrFavourites: [DmrFavourite] {
        get { dmrNetwork == .tgif ? tgifFavourites : bmFavourites }
        set { if dmrNetwork == .tgif { tgifFavourites = newValue } else { bmFavourites = newValue } }
    }

    // YSF, as the Linux YSF tab: the reflector picked last (by name),
    // favourites (names, ysf_favourites.json), and the DG-ID last used on
    // each reflector (ysf_dgids.json) -- not stored with favourites, since
    // on reflectors with rooms only keying up moves you.
    var ysfReflector: String { didSet { save("ysfReflector", ysfReflector) } }
    var ysfFavourites: [String] { didSet { save("ysfFavourites", ysfFavourites) } }
    var ysfDgIds: [String: Int] { didSet { save("ysfDgIds", ysfDgIds) } }
    // The DG-ID box: the picked reflector's (00 until one is chosen).
    var ysfDgId: Int {
        get { ysfDgIds[ysfReflector] ?? 0 }
        set { if !ysfReflector.isEmpty { ysfDgIds[ysfReflector] = newValue } }
    }

    // A network can be connected once the DMR ID, its server and its
    // password are in; the DMR mode lists only those.
    func configured(_ network: DmrNetwork) -> Bool {
        guard dmrId > 0 else { return false }
        switch network {
        case .brandmeister: return !bmServer.isEmpty && !bmPassword.isEmpty
        case .tgif: return !tgifServer.isEmpty && !tgifPassword.isEmpty
        }
    }
    var configuredNetworks: [DmrNetwork] { DmrNetwork.allCases.filter(configured) }

    // The 9-digit repeater ID TGIF sees: the DMR ID plus the 2-digit
    // suffix, or the plain DMR ID when it's blank.
    var repeaterId: Int { dmrIdSuffix.count == 2 ? dmrId * 100 + (Int(dmrIdSuffix) ?? 0) : dmrId }

    init() {
        Self.migrateFromBareExecutable()
        let d = UserDefaults.standard
        callsign = d.string(forKey: "callsign") ?? ""
        suffix = d.string(forKey: "suffix") ?? ""
        moduleSuffix = d.string(forKey: "moduleSuffix") ?? "B"
        txMessage = d.string(forKey: "txMessage") ?? ""
        // Earlier builds kept one "thumbdv" value: a path, or host:port.
        let old = d.string(forKey: "thumbdv") ?? ""
        let oldIsNetwork = old.contains(":")
        thumbdvMode = ThumbDVMode(rawValue: d.string(forKey: "thumbdvMode") ?? "") ?? (oldIsNetwork ? .network : .serial)
        thumbdvDevice = d.string(forKey: "thumbdvDevice")
            ?? (oldIsNetwork || old.isEmpty ? AppSettings.serialPorts().first ?? "" : old)
        thumbdvHost = d.string(forKey: "thumbdvHost")
            ?? (oldIsNetwork ? String(old[..<old.lastIndex(of: ":")!]) : "")
        thumbdvPort = d.object(forKey: "thumbdvPort") as? Int
            ?? (oldIsNetwork ? Int(old[old.index(after: old.lastIndex(of: ":")!)...]) ?? 2460 : 2460)
        inputDevice = d.string(forKey: "inputDevice") ?? ""
        inputChannel = max(1, d.integer(forKey: "inputChannel"))
        outputDevice = d.string(forKey: "outputDevice") ?? ""
        reflector = d.string(forKey: "reflector") ?? ""
        module = d.string(forKey: "module") ?? "" // "" = not chosen yet
        micVolume = d.object(forKey: "micVolume") as? Int ?? 50
        speakerVolume = d.object(forKey: "speakerVolume") as? Int ?? 50
        autoLevel = d.object(forKey: "autoLevel") as? Bool ?? true
        favourites = d.stringArray(forKey: "favourites") ?? []
        mode = Mode(rawValue: d.string(forKey: "mode") ?? "") ?? .dstar
        dmrId = d.integer(forKey: "dmrId")
        dmrNetwork = DmrNetwork(rawValue: d.string(forKey: "dmrNetwork") ?? "") ?? .brandmeister
        bmServer = d.string(forKey: "bmServer") ?? ""
        bmPassword = d.string(forKey: "bmPassword") ?? ""
        tgifServer = d.string(forKey: "tgifServer") ?? "tgif.network"
        tgifPassword = d.string(forKey: "tgifPassword") ?? ""
        dmrIdSuffix = d.string(forKey: "dmrIdSuffix") ?? ""
        dmrLatitude = d.double(forKey: "dmrLatitude")
        dmrLongitude = d.double(forKey: "dmrLongitude")
        dmrLocation = d.string(forKey: "dmrLocation") ?? "Unknown"
        dmrDescription = d.string(forKey: "dmrDescription") ?? "DV3000Client"
        dmrUrl = d.string(forKey: "dmrUrl") ?? ""
        dmrTalkgroup = d.integer(forKey: "dmrTalkgroup")
        dmrPrivateCall = d.bool(forKey: "dmrPrivateCall")
        bmFavourites = d.data(forKey: "dmrFavourites").flatMap { try? JSONDecoder().decode([DmrFavourite].self, from: $0) } ?? []
        tgifFavourites = d.data(forKey: "tgifFavourites").flatMap { try? JSONDecoder().decode([DmrFavourite].self, from: $0) } ?? []
        ysfReflector = d.string(forKey: "ysfReflector") ?? ""
        ysfFavourites = d.stringArray(forKey: "ysfFavourites") ?? []
        ysfDgIds = d.dictionary(forKey: "ysfDgIds") as? [String: Int] ?? [:]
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

// A DMR favourite, as in the Linux app's JSON: a talkgroup or (private) a
// DMR ID; monitor ticks it for Scan (BrandMeister group talkgroups only).
struct DmrFavourite: Codable, Hashable {
    var id: Int
    var `private`: Bool = false
    var monitor: Bool = false

    // Ticking for Scan is offered for group talkgroups, not private calls
    // or 4000 (BrandMeister's "disconnect").
    var canMonitor: Bool { !self.private && id != 4000 }
}
