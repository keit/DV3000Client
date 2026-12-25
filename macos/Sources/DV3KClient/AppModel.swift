import DV3KAudio
import DV3KCore
import Foundation
import Observation

struct Reflector: Identifiable, Hashable, Sendable {
    let name: String
    let host: String
    let country: String
    let comment: String
    // A REF reflector or DPlus gateway, from the DPlus authentication
    // server's list: linked over DPlus, and "All modules" can be picked.
    var dplus = false
    var id: String { name }
}

// One row of Last Heard: a received transmission (the Linux columns).
struct HeardEntry: Identifiable {
    let id = UUID()
    let start: Date
    let callsign: String // MY, with "/MY2" when there's a suffix
    let reflector: String
    let module: String
    var message = ""
}

// The Linux app's "Last received header" box: kept after the over ends,
// back to dashes on connect and disconnect.
struct ReceivedHeader {
    var myCall = "—", myCall2 = "—", urCall = "—", rpt1 = "—", rpt2 = "—", txMessage = "—"
}

// DV3KEvent::Kind (Swift doesn't import an enum nested in a C++ struct).
private enum EventKind: Int32 {
    case none = 0, log, rxHeader, rxMessage, txStart, txEnd, dmrHeader, linkLost, ysfHeader
}

// One row of the YSF Last Heard (Linux columns: Time, Callsign, Via, DG-ID,
// Mode), and what the display shows of the latest stream.
struct YsfHeardEntry: Identifiable {
    let id = UUID()
    let start: Date
    let callsign: String
    let destination: String
    let via: String
    let dgId: Int     // -1 if unknown
    let dataType: Int // YSF_DT_*: 2 DN, 3 VW, 0 V/D mode 1, 1 data

    // How the Linux tab shows a stream's mode; only DN mode is played.
    var modeText: String {
        switch dataType {
        case 2: "DN"
        case 3: "VW (not played)"
        case 0: "V/D 1 (not played)"
        case 1: "data"
        default: "?"
        }
    }
    var dgIdText: String { dgId < 0 ? "?" : String(format: "%02d", dgId) }
}

// One row of the DMR Last Heard: Time, Callsign, Talkgroup (Linux columns).
struct DmrHeardEntry: Identifiable {
    let id = UUID()
    let start: Date
    let srcId: Int
    let dstId: Int
}

// The app's state and the one live session, driven from the window.
@MainActor
@Observable
final class AppModel {
    enum LinkState { case idle, connecting, connected, disconnecting }

    let settings = AppSettings()
    let dmr = DmrDirectory()
    let ysf = YsfDirectory()

    // XLX/XRF reflectors (DExtra), then REF reflectors and DPlus gateways.
    // The user's own reflectors.xml entries replace the directory's of the
    // same name and add any others, as on Linux.
    // The merged list is kept, not computed: views read it on every redraw.
    private(set) var xlxReflectors: [Reflector] = [] { didSet { mergeReflectors() } }
    private(set) var dplusReflectors: [Reflector] = [] { didSet { mergeReflectors() } }
    private(set) var localReflectors: [Reflector] = [] { didSet { mergeReflectors() } }
    private(set) var reflectors: [Reflector] = []

    private func mergeReflectors() {
        let local = Set(localReflectors.map { $0.name.uppercased() })
        let dextra = (localReflectors + xlxReflectors.filter { !local.contains($0.name.uppercased()) })
            .sorted { $0.name < $1.name }
        let names = Set(dextra.map(\.name))
        reflectors = dextra + dplusReflectors.filter { !names.contains($0.name) }
    }
    // A read-only DPlus login, or all modules: no transmitting.
    private(set) var listenOnly = false
    private(set) var reflectorStatus = "Loading reflectors…"

    private(set) var linkState = LinkState.idle
    // The status line, worded as on Linux. statusIsError shows it in red.
    private(set) var status = "Disconnected."
    private(set) var statusIsError = false
    @ObservationIgnored private var connectedStatus = ""
    // A Connect that failed, for the alert the window shows (as on Linux).
    var connectError: String?
    private(set) var linkedReflector = ""
    private(set) var linkedModule = ""
    // The mode of the live (or connecting) session; the switch is locked
    // to it until Disconnect.
    private(set) var linkedMode = AppSettings.Mode.dstar
    private(set) var linkedServer = ""
    private(set) var linkedNetwork = AppSettings.DmrNetwork.brandmeister
    private(set) var transmitting = false
    private(set) var ptt = false
    // The row of the transmission being received (in lastHeard or
    // dmrHeard), while it lasts, and when its header came.
    private(set) var receivingID: UUID?
    @ObservationIgnored private var receivingStart = Date.distantPast
    private(set) var lastHeard: [HeardEntry] = []
    private(set) var dmrHeard: [DmrHeardEntry] = []
    private(set) var ysfHeard: [YsfHeardEntry] = []
    // The latest YSF stream, for the display; back to none on connect and
    // disconnect, like the Linux "Last received" box.
    private(set) var lastYsfStream: YsfHeardEntry?

    // DMR (BrandMeister): what's subscribed -- the talkgroup box's target
    // once picked or keyed up to -- and Scan, which subscribes every
    // favourite ticked for it instead, with PTT off (the Linux design).
    // A new subscription (another talkgroup, Scan on or off, connect and
    // disconnect) clears the display's last call, as a new link clears the
    // D-Star header.
    private(set) var subscribedId = 0 { didSet { if subscribedId != oldValue { lastDmrCall = nil } } }
    private(set) var subscribedPrivate = false { didSet { if subscribedPrivate != oldValue { lastDmrCall = nil } } }
    private(set) var scanning = false { didSet { if scanning != oldValue { lastDmrCall = nil } } }
    private(set) var scanSubscribed: [Int] = []
    private(set) var header = ReceivedHeader()
    // When the header box's header arrived, nil after connect and disconnect.
    private(set) var headerTime: Date?
    private(set) var encodeMs = 0.0
    private(set) var decodeMs = 0.0
    // Levels for the meters, dBFS: rise at once, fall ~20 dB a second.
    private(set) var micDb = -120.0
    private(set) var speakerDb = -120.0
    // The ThumbDV's replies are coming too slowly for real-time audio (the
    // Linux app's warning: over 100 ms for 2 s; cleared under 70 ms for 2 s).
    private(set) var thumbdvSlow = false
    @ObservationIgnored private var slowPolls = 0
    @ObservationIgnored private var fastPolls = 0
    // Another program is using the ThumbDV: replies arrive for requests
    // this app never sent (Linux: 3 within 10 s; cleared after 30 s of none).
    private(set) var thumbdvShared = false
    @ObservationIgnored private var foreignSeen = 0
    @ObservationIgnored private var foreignTimes: [Date] = []
    @ObservationIgnored private var lastForeign = Date.distantPast
    @ObservationIgnored private var thumbdvDown = false
    // The file Record is writing, nil when not recording.
    private(set) var recordingURL: URL?

    private var box: SessionBox?
    private var audio: SessionAudio?
    private var poll: Timer?

    static let modules = (UnicodeScalar("A").value ... UnicodeScalar("Z").value).map { String(UnicodeScalar($0)!) }
    private static let maxLastHeard = 100
    // A transmission is over once no frame has come in for this long.
    private static let receiveGapMs = 500.0
    // A header whose audio never arrives stops being "now" after this.
    private static let noAudioTimeout = 3.0

    init() {
        dmr.network = settings.dmrNetwork
        loadLocalReflectors()
        loadReflectors()
    }

    var receiving: HeardEntry? { lastHeard.first { $0.id == receivingID } }
    // The latest DMR call, for the display; kept after it ends.
    private(set) var lastDmrCall: DmrHeardEntry?

    func reflector(named name: String) -> Reflector? { reflectors.first { $0.name == name } }

    // MARK: Reflector list

    private static var cacheDir: URL {
        let dir = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("DV3KClient", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }
    // The directory's XML as it came, as the Linux app caches it -- also a
    // ready example for reflectors.xml. (Earlier builds kept parsed TSV.)
    private static var cacheURL: URL { cacheDir.appendingPathComponent("xlx_reflectors.xml") }
    private static var oldCacheURL: URL { cacheDir.appendingPathComponent("reflectors.tsv") }
    private static var dplusCacheURL: URL { cacheDir.appendingPathComponent("dplus_hosts.tsv") }

    // MARK: Local reflector files

    // Where the user's own reflector entries live, as ~/.config/DV3000Client
    // does on Linux: reflectors.xml (XLX/XRF, the directory's XML format)
    // and ysf_reflectors.txt (YSF, YSF_Hosts.txt's format).
    static var localListsFolder: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("DV3K Client", isDirectory: true)
    }

    // Read at launch, and again from File › Reload Local Reflectors.
    func loadLocalReflectors() {
        let url = Self.localListsFolder.appendingPathComponent("reflectors.xml")
        guard let xml = try? String(contentsOf: url, encoding: .utf8) else {
            localReflectors = []
            return
        }
        localReflectors = Self.parse(String(DV3KSession.parseReflectorsXml(std.string(xml), std.string()))).map {
            Reflector(name: $0.name, host: $0.host, country: $0.country,
                      comment: $0.comment.isEmpty ? "(reflectors.xml)" : "\($0.comment) (reflectors.xml)")
        }
        log("reflectors: \(localReflectors.count) from \(url.path)")
    }

    func reloadLocalReflectors() {
        loadLocalReflectors()
        ysf.loadLocal()
    }

    // Shows the cached list at once, then the live one when it arrives.
    func loadReflectors() {
        try? FileManager.default.removeItem(at: Self.oldCacheURL)
        // Inside DV3K Client.app it's in Contents/Resources (build-app.sh
        // puts it there; SwiftPM's Bundle.module can't find its bundle in an
        // app). Run straight from .build, it's in SwiftPM's resource bundle.
        let hostsURL = Bundle.main.url(forResource: "DExtra_Hosts", withExtension: "txt")
            ?? Bundle.module.url(forResource: "DExtra_Hosts", withExtension: "txt")
        let hosts = hostsURL.flatMap { try? String(contentsOf: $0, encoding: .utf8) } ?? ""
        // The live list (cached or fresh) plus DExtra_Hosts.txt's XRF
        // reflectors it doesn't list.
        let parse = { (xml: String) in Self.parse(String(DV3KSession.parseReflectorsXml(std.string(xml), std.string(hosts)))) }
        if let cached = try? String(contentsOf: Self.cacheURL, encoding: .utf8) {
            xlxReflectors = parse(cached)
            reflectorStatus = "\(reflectors.count) reflectors (cached), refreshing…"
        }
        loadDPlusList()
        Task {
            let (xml, error) = await Task.detached {
                var error = std.string()
                let xml = String(DV3KSession.fetchReflectorsXml(&error))
                return (xml, String(error))
            }.value
            if error.isEmpty {
                try? xml.write(to: Self.cacheURL, atomically: true, encoding: .utf8)
                xlxReflectors = parse(xml)
                reflectorStatus = "\(reflectors.count) reflectors"
            } else if xlxReflectors.isEmpty {
                xlxReflectors = parse("") // the fallback entries
                reflectorStatus = "\(error) -- showing \(reflectors.count) XRF reflectors"
            } else {
                reflectorStatus = "\(reflectors.count) reflectors (cached; \(error))"
            }
        }
    }

    // The DPlus list (REF reflectors and gateways): cached, and fetched
    // again once a day by logging in to the DPlus authentication server --
    // which needs the callsign, so not before it's set (as on Linux).
    // Every DPlus connect refreshes it too.
    private func loadDPlusList() {
        let url = Self.dplusCacheURL
        if let cached = try? String(contentsOf: url, encoding: .utf8) { dplusReflectors = Self.parseDPlus(cached) }
        let callsign = settings.callsign.uppercased()
        let modified = (try? url.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate
        guard callsign.count >= 3, Date().timeIntervalSince(modified ?? .distantPast) > 24 * 60 * 60 else { return }
        Task {
            let (tsv, error) = await Task.detached {
                var error = std.string()
                let tsv = String(DV3KSession.fetchDPlusList(std.string(callsign), &error))
                return (tsv, String(error))
            }.value
            if error.isEmpty, !tsv.isEmpty { applyDPlusList(tsv) } else { log("DPlus list: \(error)") }
        }
    }

    private func applyDPlusList(_ tsv: String) {
        try? tsv.write(to: Self.dplusCacheURL, atomically: true, encoding: .utf8)
        dplusReflectors = Self.parseDPlus(tsv)
    }

    // "name\taddress" lines, as the Linux list shows them.
    private static func parseDPlus(_ tsv: String) -> [Reflector] {
        tsv.split(whereSeparator: \.isNewline).compactMap { line -> Reflector? in
            let f = line.split(separator: "\t").map(String.init)
            guard f.count >= 2 else { return nil }
            return Reflector(name: f[0], host: f[1], country: "",
                             comment: f[0].hasPrefix("REF") ? "DPlus reflector" : "DPlus gateway", dplus: true)
        }.sorted { $0.name < $1.name }
    }

    private static func parse(_ tsv: String) -> [Reflector] {
        tsv.split(whereSeparator: \.isNewline).compactMap { line in
            let f = line.split(separator: "\t", omittingEmptySubsequences: false).map(String.init)
            guard f.count >= 4, !f[0].isEmpty, !f[1].isEmpty else { return nil }
            return Reflector(name: f[0], host: f[1], country: f[2], comment: f[3])
        }
    }

    // MARK: Connecting

    // As on Linux, a module must have been chosen ("Select module..." isn't one).
    var canConnect: Bool {
        guard linkState == .idle, !settings.thumbdvTarget.isEmpty else { return false }
        switch settings.mode {
        case .dstar:
            guard let target = reflector(named: settings.reflector), settings.callsign.count >= 3 else { return false }
            // "All modules" is for DPlus only.
            return !settings.module.isEmpty && (settings.module != "*" || target.dplus)
        case .dmr:
            return settings.configured(settings.dmrNetwork)
        case .ysf:
            return ysf.reflector(named: settings.ysfReflector) != nil && settings.callsign.count >= 3
        }
    }

    // The DMR network in use: the live session's, else the chosen one.
    var dmrNetwork: AppSettings.DmrNetwork { linkState == .idle ? settings.dmrNetwork : linkedNetwork }
    // Subscriptions, Scan and private calls are BrandMeister-only (Linux):
    // TGIF relays the talkgroup last transmitted to, and has no private calls.
    var isBrandMeister: Bool { dmrNetwork == .brandmeister }

    // Picks the network for the DMR mode (and its talkgroup list and
    // favourites); falls back to one that's set up, as Linux's combo does.
    func setDmrNetwork(_ network: AppSettings.DmrNetwork) {
        guard linkState == .idle else { return }
        settings.dmrNetwork = network
        dmr.network = network
        if network == .tgif { settings.dmrPrivateCall = false }
        lastDmrCall = nil
    }

    func normaliseDmrNetwork() {
        let configured = settings.configuredNetworks
        if !configured.contains(settings.dmrNetwork), let first = configured.first { setDmrNetwork(first) }
        dmr.network = settings.dmrNetwork
    }

    // Why Connect is greyed out, for its tooltip.
    var connectHint: String {
        guard linkState == .idle, !canConnect else { return "" }
        if settings.thumbdvTarget.isEmpty { return "Set your ThumbDV in Settings first" }
        switch settings.mode {
        case .dstar:
            return settings.callsign.count < 3 ? "Set your callsign in Settings first" : ""
        case .dmr:
            return settings.configured(settings.dmrNetwork) ? "" : "Set up a DMR network (ID, server, password) in Settings."
        case .ysf:
            return settings.callsign.count < 3 ? "Set your callsign in Settings first" : ""
        }
    }

    func connect() {
        if settings.mode == .dmr {
            connectBrandMeister()
            return
        }
        if settings.mode == .ysf {
            connectYsf()
            return
        }
        guard linkState == .idle, let target = reflector(named: settings.reflector) else { return }
        let module = settings.module
        let thumbdv = settings.thumbdvTarget
        let callsign = settings.callsign.uppercased()
        let mySuffix = settings.moduleSuffix.uppercased()
        let suffix = String(settings.suffix.uppercased().prefix(4))
        let message = String(settings.txMessage.prefix(20))
        let output = findDevice(settings.outputDevice, .output)
        let input = findDevice(settings.inputDevice, .input)
        let channel = settings.inputChannel

        let dplus = target.dplus
        linkState = .connecting
        linkedMode = .dstar
        setStatus("Connecting to \(dplus ? target.name : target.host)...")
        let box = SessionBox()
        self.box = box
        resetSessionState()

        Task {
            // Opening the ThumbDV and linking block for up to several seconds.
            let (error, listenOnly, note, dplusList) = await Task.detached { () -> (String, Bool, String, String) in
                var error = String(box.session.openThumbDV(std.string(thumbdv), false))
                if !error.isEmpty { return (error, false, "", "") }
                box.session.setTxMessage(std.string(message))
                box.session.setSuffix(std.string(suffix))
                var listenOnly = false
                var note = std.string()
                if dplus {
                    // The DPlus login suffix is the module suffix, as on Linux.
                    let letter = mySuffix.isEmpty ? CChar(32) : Self.cchar(mySuffix)
                    error = String(box.session.connectDPlus(std.string(target.host), std.string(target.name),
                                                            Self.cchar(module), std.string(callsign), letter,
                                                            &listenOnly, &note))
                } else {
                    error = String(box.session.connectDExtra(std.string(target.host), Self.cchar(module),
                                                             std.string(callsign), Self.cchar(mySuffix)))
                }
                let list = dplus ? String(box.session.dplusList()) : ""
                if !error.isEmpty { box.session.stop() }
                return (error, listenOnly, String(note), list)
            }.value
            if !dplusList.isEmpty { applyDPlusList(dplusList) }
            guard startAudio(box, error: error, output: output, input: input, channel: channel) else { return }
            linkedReflector = target.name
            linkedModule = module
            self.listenOnly = listenOnly
            header = ReceivedHeader()
            headerTime = nil
            linkState = .connected
            connectedStatus = module == "*" ? "Connected to \(target.name), all modules (listen only)"
                                            : "Connected to \(target.name), module \(module)"
            if !note.isEmpty { connectedStatus += " \u{2014} " + note }
            setStatus(connectedStatus)
            startPolling()
        }
    }

    // Logs in to the DMR network, as the Linux DMR tab does: BrandMeister's
    // master over Open DMR Terminal (then subscribes to the talkgroup box's
    // target), or TGIF over Homebrew.
    private func connectBrandMeister() {
        let network = settings.dmrNetwork
        guard linkState == .idle, settings.configured(network) else { return }
        let tgif = network == .tgif
        let server = (tgif ? settings.tgifServer : settings.bmServer).trimmingCharacters(in: .whitespaces)
        let dmrId = UInt32(clamping: settings.dmrId)
        let repeaterId = UInt32(clamping: settings.repeaterId)
        let password = tgif ? settings.tgifPassword : settings.bmPassword
        let callsign = settings.callsign.uppercased()
        let (latitude, longitude) = (settings.dmrLatitude, settings.dmrLongitude)
        let (location, description, url) = (settings.dmrLocation, settings.dmrDescription, settings.dmrUrl)
        let thumbdv = settings.thumbdvTarget
        let output = findDevice(settings.outputDevice, .output)
        let input = findDevice(settings.inputDevice, .input)
        let channel = settings.inputChannel

        linkState = .connecting
        linkedMode = .dmr
        linkedNetwork = network
        dmr.network = network
        linkedServer = server
        setStatus("Connecting to \(server)...")
        let box = SessionBox()
        self.box = box
        resetSessionState()

        Task {
            let error = await Task.detached { () -> String in
                var error = String(box.session.openThumbDV(std.string(thumbdv), true))
                if !error.isEmpty { return error }
                error = tgif
                    ? String(box.session.connectHomebrew(std.string(server), dmrId, repeaterId, std.string(password),
                                                         std.string(callsign), latitude, longitude,
                                                         std.string(location), std.string(description),
                                                         std.string(url)))
                    : String(box.session.connectBrandMeister(std.string(server), dmrId, std.string(password)))
                if !error.isEmpty { box.session.stop() }
                return error
            }.value
            guard startAudio(box, error: error, output: output, input: input, channel: channel) else { return }
            linkState = .connected
            connectedStatus = "Connected to \(server)"
            setStatus(connectedStatus)
            startPolling()
            subscribeToTalkgroupBox()
        }
    }

    // Links to a YSF reflector, as the Linux YSF tab does.
    private func connectYsf() {
        guard linkState == .idle, let target = ysf.reflector(named: settings.ysfReflector) else { return }
        let thumbdv = settings.thumbdvTarget
        let callsign = settings.callsign.uppercased()
        let dgId = Int32(settings.ysfDgId)
        let output = findDevice(settings.outputDevice, .output)
        let input = findDevice(settings.inputDevice, .input)
        let channel = settings.inputChannel

        linkState = .connecting
        linkedMode = .ysf
        setStatus("Connecting to \(target.name)...")
        let box = SessionBox()
        self.box = box
        resetSessionState()

        Task {
            let error = await Task.detached { () -> String in
                // DN mode's AMBE+2 is at DMR's rate.
                var error = String(box.session.openThumbDV(std.string(thumbdv), true))
                if !error.isEmpty { return error }
                error = String(box.session.connectYSF(std.string(target.host), Int32(target.port),
                                                      std.string(target.name), std.string(callsign), dgId))
                if !error.isEmpty { box.session.stop() }
                return error
            }.value
            guard startAudio(box, error: error, output: output, input: input, channel: channel) else { return }
            linkedReflector = target.name
            linkState = .connected
            connectedStatus = "Connected to \(target.name)"
            setStatus(connectedStatus)
            startPolling()
        }
    }

    // The DG-ID box changed: the next transmission uses it, connected or not.
    func setYsfDgId(_ dgId: Int) {
        settings.ysfDgId = dgId
        if linkState == .connected, linkedMode == .ysf { box?.session.setDgId(Int32(dgId)) }
    }

    private func resetSessionState() {
        applyLevels()
        thumbdvSlow = false
        slowPolls = 0
        fastPolls = 0
        thumbdvShared = false
        foreignSeen = 0
        foreignTimes = []
        thumbdvDown = false
        subscribedId = 0
        subscribedPrivate = false
        scanning = false
        scanSubscribed = []
        lastDmrCall = nil
        lastYsfStream = nil
        listenOnly = false
    }

    // After the link is up (error empty): starts playback and capture.
    // False if either the link or the audio failed, with that reported.
    private func startAudio(_ box: SessionBox, error: String, output: AudioDevice?, input: AudioDevice?,
                            channel: Int) -> Bool {
        guard error.isEmpty else {
            self.box = nil
            linkState = .idle
            setStatus("Connect failed: " + error, error: true)
            log("Connect failed: " + error)
            connectError = error
            return false
        }
        let audio = SessionAudio(box: box)
        do {
            log("Playing through " + (try audio.startPlayback(device: output)))
            log("Transmitting from " + (try audio.startCapture(device: input, channel: channel)))
        } catch {
            audio.stop()
            log("Connect failed: \(error)")
            connectError = "\(error)"
            linkState = .connected // so disconnect() tears the link down
            disconnect(status: "Connect failed: \(error)", error: true)
            return false
        }
        self.audio = audio
        return true
    }

    func disconnect(status finalStatus: String? = nil, error: Bool = false) {
        guard linkState == .connected, let box else { return }
        linkState = .disconnecting
        setStatus("Disconnecting...")
        setPtt(false)
        setRecording(false)
        audio?.stop()
        audio = nil
        Task {
            await Task.detached { box.session.stop() }.value // ends a transmission first
            poll?.invalidate()
            poll = nil
            drainEvents()
            self.box = nil
            receivingID = nil
            transmitting = false
            micDb = -120
            speakerDb = -120
            header = ReceivedHeader()
            headerTime = nil
            thumbdvShared = false
            subscribedId = 0
            subscribedPrivate = false
            scanning = false
            scanSubscribed = []
            lastDmrCall = nil
            lastYsfStream = nil
            linkState = .idle
            setStatus(finalStatus ?? "Disconnected.", error: error)
        }
    }

    private func setStatus(_ text: String, error: Bool = false) {
        status = text
        statusIsError = error
    }

    // Stops the session before the app quits, so the reflector sees DISCONNECT.
    func shutdown() {
        setPtt(false)
        audio?.stop()
        box?.session.stop()
    }

    // MARK: Recording

    // Where Record saves, as on Linux: ~/Music/DV3K Client.
    static var recordingsFolder: URL {
        FileManager.default.urls(for: .musicDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("DV3K Client", isDirectory: true)
    }

    var recording: Bool { recordingURL != nil }

    // Records what's received (the session's decoded audio, overs back to
    // back) to a new WAV named after the time and what we're linked to.
    func setRecording(_ on: Bool) {
        guard let box else { return }
        if !on {
            guard let url = recordingURL else { return }
            box.session.stopRecording()
            recordingURL = nil
            log("recording: saved \(url.path)")
            return
        }
        guard linkState == .connected, recordingURL == nil else { return }
        let folder = Self.recordingsFolder
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd HH-mm-ss"
        let what = switch linkedMode {
        case .dmr: "DMR \(linkedNetwork.name)"
        case .ysf: "YSF \(linkedReflector)"
        case .dstar: "D-Star \(linkedReflector) \(linkedModule == "*" ? "all" : linkedModule)"
        }
        let name = "\(formatter.string(from: Date())) \(what)"
            .replacingOccurrences(of: "/", with: "-").replacingOccurrences(of: ":", with: "-")
        let url = folder.appendingPathComponent(name + ".wav")
        let error = String(box.session.startRecording(std.string(url.path)))
        if error.isEmpty {
            recordingURL = url
            log("recording: started \(url.path)")
        } else {
            log("recording: cannot create \(url.path)")
        }
    }

    // MARK: PTT

    // DMR also needs a target, and PTT is off while scanning (Linux).
    var canTransmit: Bool {
        guard linkState == .connected else { return false }
        switch linkedMode {
        case .dstar: return !listenOnly
        case .dmr: return !scanning && settings.dmrTalkgroup > 0
        case .ysf: return true
        }
    }

    func setPtt(_ on: Bool) {
        let on = on && canTransmit
        if on && linkedMode == .dmr {
            // Keying up also makes RX follow the target, as on Linux.
            box?.session.setTalkgroup(UInt32(settings.dmrTalkgroup), settings.dmrPrivateCall)
            if linkedNetwork == .tgif {
                // TGIF relays what was last transmitted to: that's the
                // current subscription (the Linux label).
                subscribedId = settings.dmrTalkgroup == 4000 ? 0 : settings.dmrTalkgroup
                subscribedPrivate = false
            } else {
                subscribeToTalkgroupBox()
            }
        }
        ptt = on
        box?.session.setPtt(on)
    }

    func togglePtt() { setPtt(!ptt) }

    // MARK: Events

    private func startPolling() {
        poll = Timer.scheduledTimer(withTimeInterval: 0.05, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
    }

    private func tick() {
        drainEvents()
        guard let box else { return }
        if receivingID != nil {
            // The header comes before the over's first frame, so until that
            // frame is decoded the last frame is the previous over's (or
            // none): only frames after this row's header count.
            let now = Date()
            let since = box.session.msSinceReceive()
            let lastFrame = since >= 0 ? now.addingTimeInterval(-since / 1000) : nil
            if let lastFrame, lastFrame >= receivingStart {
                if since > Self.receiveGapMs { receivingID = nil }
            } else if now.timeIntervalSince(receivingStart) > Self.noAudioTimeout {
                receivingID = nil // a header with no audio after it
            }
        }
        // As on Linux, the mic meter only shows while PTT is down.
        micDb = ptt ? max(box.session.micPeakDb(), micDb - 1) : max(-120, micDb - 1)
        speakerDb = receivingID == nil ? max(-120, speakerDb - 1) : max(box.session.speakerPeakDb(), speakerDb - 1)
        encodeMs = box.session.encodeRoundTripMs()
        decodeMs = box.session.decodeRoundTripMs()
        checkThumbdvTiming()
        checkThumbdvShared()
        checkThumbdvResponding()
    }

    // " — ThumbDV not responding" on the status line while it's deaf.
    private func checkThumbdvResponding() {
        guard let box, linkState == .connected else { return }
        let down = !box.session.thumbdvResponding()
        guard down != thumbdvDown else { return }
        thumbdvDown = down
        setStatus(down ? connectedStatus + " — ThumbDV not responding" : connectedStatus, error: down)
    }

    private func checkThumbdvShared() {
        guard let box else { return }
        let now = Date()
        let count = Int(box.session.foreignReplies())
        while foreignSeen < count {
            foreignTimes.append(now)
            foreignSeen += 1
        }
        foreignTimes.removeAll { now.timeIntervalSince($0) > 10 }
        if let last = foreignTimes.last { lastForeign = last }
        if !thumbdvShared && foreignTimes.count >= 3 {
            thumbdvShared = true
        } else if thumbdvShared && now.timeIntervalSince(lastForeign) > 30 {
            thumbdvShared = false
        }
    }

    // 0 means no audio went that way lately, which counts as neither, so
    // the warning doesn't flicker between overs.
    private func checkThumbdvTiming() {
        guard encodeMs > 0 || decodeMs > 0 else { return }
        let slow = encodeMs > 100 || decodeMs > 100
        let fast = encodeMs < 70 && decodeMs < 70
        if thumbdvSlow {
            fastPolls = fast ? fastPolls + 1 : 0
        } else {
            slowPolls = slow ? slowPolls + 1 : 0
        }
        guard (thumbdvSlow ? fastPolls : slowPolls) >= 40 else { return }
        slowPolls = 0
        fastPolls = 0
        thumbdvSlow.toggle()
        let figures = encodeMs > 0 && decodeMs > 0
            ? String(format: "%.1f ms encode / %.1f ms decode", encodeMs, decodeMs)
            : String(format: "%.1f ms %@", max(encodeMs, decodeMs), encodeMs > 0 ? "encode" : "decode")
        log(thumbdvSlow ? "thumbdv: replies averaging \(figures) -- not keeping up with real-time audio, which will break up"
                        : "thumbdv: replies back to \(figures)")
    }

    // MARK: Levels

    // Pushes the sliders and Auto level box to the session.
    func applyLevels() {
        box?.session.setVolumes(Int32(settings.micVolume), Int32(settings.speakerVolume))
        box?.session.setAutoLevel(settings.autoLevel)
    }

    // MARK: Favourites

    static func favouriteKey(_ reflector: String, _ module: String) -> String { "\(reflector) \(module)" }

    var currentIsFavourite: Bool {
        settings.favourites.contains(Self.favouriteKey(settings.reflector, settings.module))
    }

    func toggleFavourite() {
        guard !settings.reflector.isEmpty, !settings.module.isEmpty else { return }
        let key = Self.favouriteKey(settings.reflector, settings.module)
        if let index = settings.favourites.firstIndex(of: key) {
            settings.favourites.remove(at: index)
        } else {
            settings.favourites.append(key)
        }
    }

    func removeFavourite(_ key: String) { settings.favourites.removeAll { $0 == key } }

    // The favourite last clicked, while the reflector and module are still
    // its: the sidebar shows it selected, and the Delete key removes it.
    private var pickedFavourite: String?

    var selectedFavourite: String? {
        guard let key = pickedFavourite, key == Self.favouriteKey(settings.reflector, settings.module),
              settings.favourites.contains(key) else { return nil }
        return key
    }

    // Picks a favourite's reflector and module, as if chosen by hand.
    // Picks a reflector; "All modules" goes back to "Select module..."
    // for one that isn't DPlus (Linux does the same).
    func pickReflector(_ name: String) {
        settings.reflector = name
        if settings.module == "*" && reflector(named: name)?.dplus != true { settings.module = "" }
    }

    func selectFavourite(_ key: String) {
        guard linkState == .idle else { return }
        let parts = key.split(separator: " ")
        guard parts.count == 2 else { return }
        settings.reflector = String(parts[0])
        settings.module = String(parts[1])
        pickedFavourite = key
    }

    private func drainEvents() {
        guard let box else { return }
        while true {
            let event = box.session.nextEvent()
            guard let kind = EventKind(rawValue: event.kind), kind != .none else { break }
            let text = String(event.text)
            if !text.isEmpty { log(text) }
            switch kind {
            case .rxHeader:
                let my = String(event.myCall), my2 = String(event.myCall2)
                let callsign = my2.isEmpty ? my : "\(my)/\(my2)"
                // A DPlus session gets every module's streams; each says which.
                let module = String(event.module)
                let entry = HeardEntry(start: Date(), callsign: callsign, reflector: linkedReflector,
                                       module: module.isEmpty ? linkedModule : module)
                lastHeard.insert(entry, at: 0)
                if lastHeard.count > Self.maxLastHeard { lastHeard.removeLast(lastHeard.count - Self.maxLastHeard) }
                receivingID = entry.id
                receivingStart = entry.start
                header = ReceivedHeader(myCall: dash(my), myCall2: dash(my2), urCall: dash(String(event.urCall)),
                                        rpt1: dash(String(event.rpt1)), rpt2: dash(String(event.rpt2)))
                headerTime = entry.start
            case .rxMessage:
                let my = String(event.myCall), my2 = String(event.myCall2)
                let callsign = my2.isEmpty ? my : "\(my)/\(my2)"
                let message = String(event.message)
                // The header box may show another stream's header by now.
                if header.myCall == my && header.rpt1 == String(event.rpt1) { header.txMessage = message }
                // The newest row for this callsign, added moments before.
                if let index = lastHeard.prefix(10).firstIndex(where: { $0.callsign == callsign }) {
                    lastHeard[index].message = message
                }
            case .dmrHeader:
                let entry = DmrHeardEntry(start: Date(), srcId: Int(event.srcId), dstId: Int(event.dstId))
                dmrHeard.insert(entry, at: 0)
                lastDmrCall = entry
                if dmrHeard.count > Self.maxLastHeard { dmrHeard.removeLast(dmrHeard.count - Self.maxLastHeard) }
                receivingID = entry.id
                receivingStart = entry.start
            case .ysfHeader:
                let entry = YsfHeardEntry(start: Date(), callsign: String(event.myCall),
                                          destination: String(event.urCall), via: String(event.gateway),
                                          dgId: Int(event.dgId), dataType: Int(event.dataType))
                ysfHeard.insert(entry, at: 0)
                if ysfHeard.count > Self.maxLastHeard { ysfHeard.removeLast(ysfHeard.count - Self.maxLastHeard) }
                lastYsfStream = entry
                receivingID = entry.id
                receivingStart = entry.start
            case .linkLost:
                // The server went silent: the session is over (Linux words).
                let name = linkedMode == .dmr ? linkedServer : linkedReflector
                disconnect(status: "Connection to \(name) lost.", error: true)
            case .txStart:
                transmitting = true
            case .txEnd:
                transmitting = false
            default:
                break
            }
        }
    }

    // To stderr, which LogFile copies into the log file with a timestamp.
    private func log(_ line: String) {
        fputs(line + "\n", stderr)
    }

    private func dash(_ s: String) -> String { s.isEmpty ? "—" : s }

    // MARK: DMR talkgroups, subscriptions and Scan

    // The talkgroup box's text: "91 — World-wide", or a private call's ID.
    func talkgroupText(_ id: Int, privateCall: Bool) -> String {
        if id == 0 { return "" }
        return privateCall ? "\(id) (private call)" : dmr.talkgroupText(id)
    }

    // Picks a talkgroup (or private-call ID) for the box. While connected
    // it's subscribed straight away -- picking from the list is a definite
    // choice, unlike Linux's free-typed box, which waits for PTT.
    func pickTalkgroup(_ id: Int, privateCall: Bool) {
        settings.dmrTalkgroup = id
        settings.dmrPrivateCall = privateCall
        if scanning { stopScan(to: .box) } else { subscribeToTalkgroupBox() }
    }

    func setPrivateCall(_ on: Bool) {
        settings.dmrPrivateCall = on && isBrandMeister
    }

    // Subscribes to the box's target in place of the previous one
    // (BrandMeister subscriptions add up otherwise).
    func subscribeToTalkgroupBox() {
        guard let box, linkState == .connected, linkedMode == .dmr, linkedNetwork == .brandmeister, !scanning
        else { return }
        let id = settings.dmrTalkgroup, priv = settings.dmrPrivateCall
        guard id > 0, id != subscribedId || priv != subscribedPrivate else { return }
        if subscribedId != 0 { box.session.unsubscribe(UInt32(subscribedId), subscribedPrivate) }
        // 4000 is BrandMeister's "disconnect": nothing to subscribe to.
        if id == 4000 {
            subscribedId = 0
            subscribedPrivate = false
            return
        }
        box.session.subscribe(UInt32(id), priv)
        subscribedId = id
        subscribedPrivate = priv
        log("dmr: subscribed to \(priv ? "DMR ID" : "TG") \(id)")
    }

    func unsubscribe() {
        guard let box, subscribedId != 0 else { return }
        box.session.unsubscribe(UInt32(subscribedId), subscribedPrivate)
        log("dmr: unsubscribed from \(subscribedId)")
        subscribedId = 0
        subscribedPrivate = false
    }

    // The Linux "Current subscription:" line.
    var subscriptionText: String {
        if scanning { return "Scanning: TG " + scanSubscribed.map(String.init).joined(separator: ", ") }
        if subscribedId == 0 { return "None" }
        return talkgroupText(subscribedId, privateCall: subscribedPrivate)
    }

    var monitoredTalkgroups: [Int] {
        settings.dmrFavourites.filter { $0.canMonitor && $0.monitor }.map(\.id)
    }

    // Scan ticks: BrandMeister group talkgroups only.
    func canMonitor(_ favourite: DmrFavourite) -> Bool { isBrandMeister && favourite.canMonitor
    }

    var canScan: Bool {
        linkState == .connected && linkedMode == .dmr && linkedNetwork == .brandmeister
            && (scanning || !monitoredTalkgroups.isEmpty)
    }

    // Turning Scan off moves to the talkgroup of the last call heard while
    // scanning -- one of the scanned talkgroups, never a private call to us
    // or a call from before the scan (those leave the box as it was).
    func setScanning(_ on: Bool) {
        if on {
            startScan()
        } else {
            let last = dmrHeard.first { $0.start >= scanStartedAt && scanSubscribed.contains($0.dstId) }
            stopScan(to: last.map { .talkgroup($0.dstId) } ?? .previous)
        }
    }

    @ObservationIgnored private var scanStartedAt = Date.distantFuture

    // Listens to every favourite ticked for Scan at once, PTT off.
    private func startScan() {
        guard let box, canScan, !scanning else { return }
        setPtt(false)
        preScan = (subscribedId, subscribedPrivate)
        if subscribedId != 0 { box.session.unsubscribe(UInt32(subscribedId), subscribedPrivate) }
        subscribedId = 0
        subscribedPrivate = false
        for id in monitoredTalkgroups { box.session.subscribe(UInt32(id), false) }
        scanSubscribed = monitoredTalkgroups
        scanStartedAt = Date()
        scanning = true
        log("dmr: scanning \(scanSubscribed.count) talkgroups")
    }

    // Where leaving Scan goes: a talkgroup heard while scanning (or
    // double-clicked in Last Heard), put in the box and subscribed ready to
    // reply; the box as it is (just picked); or, with no call heard, back
    // to whatever was subscribed before the scan -- nothing, if nothing was.
    enum ScanExit { case talkgroup(Int), box, previous }
    @ObservationIgnored private var preScan = (id: 0, priv: false)

    func stopScan(to exit: ScanExit) {
        guard let box else { return }
        for id in scanSubscribed { box.session.unsubscribe(UInt32(id), false) }
        scanSubscribed = []
        let was = scanning
        scanning = false
        switch exit {
        case .talkgroup(let id):
            settings.dmrTalkgroup = id
            settings.dmrPrivateCall = false
            subscribeToTalkgroupBox()
        case .box:
            subscribeToTalkgroupBox()
        case .previous:
            if preScan.id != 0 {
                box.session.subscribe(UInt32(preScan.id), preScan.priv)
                subscribedId = preScan.id
                subscribedPrivate = preScan.priv
            }
        }
        if was { log("dmr: scan stopped, subscribed to \(subscribedId == 0 ? "nothing" : String(subscribedId))") }
    }

    // A Scan tick changed: followed at once while scanning.
    func setMonitor(_ favourite: DmrFavourite, _ on: Bool) {
        guard let index = settings.dmrFavourites.firstIndex(of: favourite) else { return }
        settings.dmrFavourites[index].monitor = on
        guard scanning, let box else { return }
        if on, !scanSubscribed.contains(favourite.id) {
            box.session.subscribe(UInt32(favourite.id), false)
            scanSubscribed.append(favourite.id)
        } else if !on, scanSubscribed.contains(favourite.id) {
            box.session.unsubscribe(UInt32(favourite.id), false)
            scanSubscribed.removeAll { $0 == favourite.id }
        }
        if scanSubscribed.isEmpty { setScanning(false) }
    }

    // Double-clicking a Last Heard call: reply on its talkgroup.
    // A private call to us is answered with a private call back.
    func replyOn(_ entry: DmrHeardEntry) {
        if entry.dstId == settings.dmrId {
            pickTalkgroup(entry.srcId, privateCall: true)
        } else if scanning {
            stopScan(to: .talkgroup(entry.dstId))
        } else {
            pickTalkgroup(entry.dstId, privateCall: false)
        }
    }

    // MARK: DMR favourites

    var currentDmrFavourite: DmrFavourite? {
        settings.dmrFavourites.first { $0.id == settings.dmrTalkgroup && $0.private == settings.dmrPrivateCall }
    }

    func toggleDmrFavourite() {
        let id = settings.dmrTalkgroup
        guard id > 0 else { return }
        if let current = currentDmrFavourite {
            removeDmrFavourite(current)
        } else {
            settings.dmrFavourites.append(DmrFavourite(id: id, private: settings.dmrPrivateCall))
        }
    }

    func removeDmrFavourite(_ favourite: DmrFavourite) {
        if favourite.monitor { setMonitor(favourite, false) } // leaves the scan first
        settings.dmrFavourites.removeAll { $0.id == favourite.id && $0.private == favourite.private }
    }

    func favouriteText(_ favourite: DmrFavourite) -> String {
        if favourite.id == 4000 && dmr.talkgroupName(4000) == nil { return "4000 — Disconnect" }
        return talkgroupText(favourite.id, privateCall: favourite.private)
    }

    // MARK: YSF favourites (reflector names, as on Linux)

    var currentIsYsfFavourite: Bool { settings.ysfFavourites.contains(settings.ysfReflector) }

    func toggleYsfFavourite() {
        let name = settings.ysfReflector
        guard !name.isEmpty else { return }
        if currentIsYsfFavourite { removeYsfFavourite(name) } else { settings.ysfFavourites.append(name) }
    }

    func removeYsfFavourite(_ name: String) { settings.ysfFavourites.removeAll { $0 == name } }

    // Not while connected: the picker belongs to the live link then.
    func selectYsfFavourite(_ name: String) {
        guard linkState == .idle else { return }
        settings.ysfReflector = name
    }

    // MARK: Helpers

    private func findDevice(_ name: String, _ direction: AudioDevices.Direction) -> AudioDevice? {
        name.isEmpty ? nil : AudioDevices.devices(direction).first { $0.name == name }
    }

    nonisolated private static func cchar(_ s: String) -> CChar {
        CChar(bitPattern: s.uppercased().utf8.first ?? UInt8(ascii: "A"))
    }
}
