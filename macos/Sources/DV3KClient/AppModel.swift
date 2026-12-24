import DV3KAudio
import DV3KCore
import Foundation
import Observation

struct Reflector: Identifiable, Hashable, Sendable {
    let name: String
    let host: String
    let country: String
    let comment: String
    var id: String { name }
}

// One row of Last Heard: a received transmission.
struct HeardEntry: Identifiable {
    let id = UUID()
    let start: Date
    var end: Date
    let callsign: String // MY, with "/MY2" when there's a suffix
    let myCall: String
    let urCall: String
    let rpt1: String
    let rpt2: String
    let reflector: String
    let module: String
    var message = ""
    var seconds: Double { end.timeIntervalSince(start) }
}

// DV3KEvent::Kind (Swift doesn't import an enum nested in a C++ struct).
private enum EventKind: Int32 {
    case none = 0, log, rxHeader, rxMessage, txStart, txEnd
}

// The app's state and the one live session, driven from the window.
@MainActor
@Observable
final class AppModel {
    enum LinkState { case idle, connecting, connected, disconnecting }

    let settings = AppSettings()

    private(set) var reflectors: [Reflector] = []
    private(set) var reflectorStatus = "Loading reflectors…"

    private(set) var linkState = LinkState.idle
    private(set) var status = "Not connected"
    private(set) var linkedReflector = ""
    private(set) var linkedModule = ""
    private(set) var transmitting = false
    private(set) var ptt = false
    // The row of the transmission being received, while it lasts.
    private(set) var receivingID: HeardEntry.ID?
    private(set) var lastHeard: [HeardEntry] = []
    private(set) var log: [String] = []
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
    // The file Record is writing, nil when not recording.
    private(set) var recordingURL: URL?

    private var box: SessionBox?
    private var audio: SessionAudio?
    private var poll: Timer?

    static let modules = (UnicodeScalar("A").value ... UnicodeScalar("Z").value).map { String(UnicodeScalar($0)!) }
    private static let maxLastHeard = 100
    private static let maxLog = 500
    // A transmission is over once no frame has come in for this long.
    private static let receiveGapMs = 500.0
    // A header whose audio never arrives stops being "now" after this.
    private static let noAudioTimeout = 3.0

    init() {
        loadReflectors()
    }

    var receiving: HeardEntry? { lastHeard.first { $0.id == receivingID } }

    func reflector(named name: String) -> Reflector? { reflectors.first { $0.name == name } }

    // MARK: Reflector list

    private static var cacheURL: URL {
        let dir = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("DV3KClient", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("reflectors.tsv")
    }

    // Shows the cached list at once, then the live one when it arrives.
    func loadReflectors() {
        if let cached = try? String(contentsOf: Self.cacheURL, encoding: .utf8) {
            reflectors = Self.parse(cached)
            reflectorStatus = "\(reflectors.count) reflectors (cached), refreshing…"
        }
        // Inside DV3K Client.app it's in Contents/Resources (build-app.sh
        // puts it there; SwiftPM's Bundle.module can't find its bundle in an
        // app). Run straight from .build, it's in SwiftPM's resource bundle.
        let hostsURL = Bundle.main.url(forResource: "DExtra_Hosts", withExtension: "txt")
            ?? Bundle.module.url(forResource: "DExtra_Hosts", withExtension: "txt")
        let hosts = hostsURL.flatMap { try? String(contentsOf: $0, encoding: .utf8) } ?? ""
        Task {
            let (tsv, error) = await Task.detached {
                var error = std.string()
                let tsv = String(DV3KSession.fetchReflectors(std.string(hosts), &error))
                return (tsv, String(error))
            }.value
            if error.isEmpty {
                try? tsv.write(to: Self.cacheURL, atomically: true, encoding: .utf8)
                reflectors = Self.parse(tsv)
                reflectorStatus = "\(reflectors.count) reflectors"
            } else if reflectors.isEmpty {
                reflectors = Self.parse(tsv) // the fallback entries
                reflectorStatus = "\(error) -- showing \(reflectors.count) XRF reflectors"
            } else {
                reflectorStatus = "\(reflectors.count) reflectors (cached; \(error))"
            }
        }
    }

    private static func parse(_ tsv: String) -> [Reflector] {
        tsv.split(separator: "\n").compactMap { line in
            let f = line.split(separator: "\t", omittingEmptySubsequences: false).map(String.init)
            guard f.count >= 4, !f[0].isEmpty, !f[1].isEmpty else { return nil }
            return Reflector(name: f[0], host: f[1], country: f[2], comment: f[3])
        }
    }

    // MARK: Connecting

    var canConnect: Bool {
        linkState == .idle && reflector(named: settings.reflector) != nil && settings.callsign.count >= 3
            && !settings.thumbdv.isEmpty
    }

    func connect() {
        guard linkState == .idle, let target = reflector(named: settings.reflector) else { return }
        let module = settings.module
        let thumbdv = settings.thumbdv
        let callsign = settings.callsign.uppercased()
        let mySuffix = settings.moduleSuffix.uppercased()
        let message = String(settings.txMessage.prefix(20))
        let output = findDevice(settings.outputDevice, .output)
        let input = findDevice(settings.inputDevice, .input)
        let channel = settings.inputChannel

        linkState = .connecting
        status = "Connecting to \(target.name) \(module)…"
        let box = SessionBox()
        self.box = box
        applyLevels()
        thumbdvSlow = false
        slowPolls = 0
        fastPolls = 0

        Task {
            // Opening the ThumbDV and linking block for up to several seconds.
            let error = await Task.detached { () -> String in
                var error = String(box.session.openThumbDV(std.string(thumbdv)))
                if !error.isEmpty { return error }
                box.session.setTxMessage(std.string(message))
                error = String(box.session.connectDExtra(std.string(target.host), Self.cchar(module),
                                                         std.string(callsign), Self.cchar(mySuffix)))
                if !error.isEmpty { box.session.stop() }
                return error
            }.value
            guard error.isEmpty else {
                self.box = nil
                linkState = .idle
                status = error
                append(error)
                return
            }

            let audio = SessionAudio(box: box)
            do {
                append("Playing through " + (try audio.startPlayback(device: output)))
                append("Transmitting from " + (try audio.startCapture(device: input, channel: channel)))
            } catch {
                audio.stop()
                status = "\(error)"
                append(status)
                linkState = .connected // so disconnect() tears the link down
                disconnect(status: status)
                return
            }
            self.audio = audio
            linkedReflector = target.name
            linkedModule = module
            linkState = .connected
            status = "Linked to \(target.name) \(module)"
            startPolling()
        }
    }

    func disconnect(status finalStatus: String? = nil) {
        guard linkState == .connected, let box else { return }
        linkState = .disconnecting
        status = "Disconnecting…"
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
            linkState = .idle
            status = finalStatus ?? "Not connected"
        }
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
            append("Recording saved: \(url.path)")
            return
        }
        guard linkState == .connected, recordingURL == nil else { return }
        let folder = Self.recordingsFolder
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd HH-mm-ss"
        let name = "\(formatter.string(from: Date())) D-Star \(linkedReflector) \(linkedModule)"
            .replacingOccurrences(of: "/", with: "-").replacingOccurrences(of: ":", with: "-")
        let url = folder.appendingPathComponent(name + ".wav")
        let error = String(box.session.startRecording(std.string(url.path)))
        if error.isEmpty {
            recordingURL = url
            append("Recording to \(url.path)")
        } else {
            append(error)
        }
    }

    // MARK: PTT

    var canTransmit: Bool { linkState == .connected }

    func setPtt(_ on: Bool) {
        let on = on && canTransmit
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
        if let index = lastHeard.firstIndex(where: { $0.id == receivingID }) {
            // The header comes before the over's first frame, so until that
            // frame is decoded the last frame is the previous over's (or
            // none): only frames after this row's header count.
            let now = Date()
            let since = box.session.msSinceReceive()
            let lastFrame = since >= 0 ? now.addingTimeInterval(-since / 1000) : nil
            if let lastFrame, lastFrame >= lastHeard[index].start {
                lastHeard[index].end = lastFrame
                if since > Self.receiveGapMs { receivingID = nil }
            } else if now.timeIntervalSince(lastHeard[index].start) > Self.noAudioTimeout {
                receivingID = nil // a header with no audio after it
            }
        }
        micDb = max(box.session.micPeakDb(), micDb - 1)
        speakerDb = receivingID == nil ? max(-120, speakerDb - 1) : max(box.session.speakerPeakDb(), speakerDb - 1)
        encodeMs = box.session.encodeRoundTripMs()
        decodeMs = box.session.decodeRoundTripMs()
        checkThumbdvTiming()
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
        let figures = String(format: "%.1f ms encode / %.1f ms decode", encodeMs, decodeMs)
        append(thumbdvSlow ? "ThumbDV replies averaging \(figures) -- not keeping up with real-time audio"
                           : "ThumbDV replies back to \(figures)")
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
        guard !settings.reflector.isEmpty else { return }
        let key = Self.favouriteKey(settings.reflector, settings.module)
        if let index = settings.favourites.firstIndex(of: key) {
            settings.favourites.remove(at: index)
        } else {
            settings.favourites.append(key)
        }
    }

    func removeFavourite(_ key: String) { settings.favourites.removeAll { $0 == key } }

    // Picks a favourite's reflector and module, as if chosen by hand.
    func selectFavourite(_ key: String) {
        guard linkState == .idle else { return }
        let parts = key.split(separator: " ")
        guard parts.count == 2 else { return }
        settings.reflector = String(parts[0])
        settings.module = String(parts[1])
    }

    private func drainEvents() {
        guard let box else { return }
        while true {
            let event = box.session.nextEvent()
            guard let kind = EventKind(rawValue: event.kind), kind != .none else { break }
            append(String(event.text))
            switch kind {
            case .rxHeader:
                let my = String(event.myCall), my2 = String(event.myCall2)
                let entry = HeardEntry(start: Date(), end: Date(), callsign: my2.isEmpty ? my : "\(my)/\(my2)",
                                       myCall: my, urCall: String(event.urCall), rpt1: String(event.rpt1),
                                       rpt2: String(event.rpt2), reflector: linkedReflector, module: linkedModule)
                lastHeard.insert(entry, at: 0)
                if lastHeard.count > Self.maxLastHeard { lastHeard.removeLast(lastHeard.count - Self.maxLastHeard) }
                receivingID = entry.id
            case .rxMessage:
                let my = String(event.myCall)
                if let index = lastHeard.firstIndex(where: { $0.myCall == my }) {
                    lastHeard[index].message = String(event.message)
                }
            case .txStart:
                transmitting = true
                status = "Transmitting on \(linkedReflector) \(linkedModule)"
            case .txEnd:
                transmitting = false
                status = "Linked to \(linkedReflector) \(linkedModule)"
            default:
                break
            }
        }
    }

    private func append(_ line: String) {
        let stamp = Date().formatted(date: .omitted, time: .standard)
        log.append("\(stamp)  \(line)")
        print("\(stamp)  \(line)") // also to the terminal it was launched from
        fflush(stdout)
        if log.count > Self.maxLog { log.removeFirst(log.count - Self.maxLog) }
    }

    // MARK: Helpers

    private func findDevice(_ name: String, _ direction: AudioDevices.Direction) -> AudioDevice? {
        name.isEmpty ? nil : AudioDevices.devices(direction).first { $0.name == name }
    }

    nonisolated private static func cchar(_ s: String) -> CChar {
        CChar(bitPattern: s.uppercased().utf8.first ?? UInt8(ascii: "A"))
    }
}
