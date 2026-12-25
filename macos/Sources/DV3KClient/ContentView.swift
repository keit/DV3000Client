import SwiftUI

// The transceiver layout: controls on the left (mode, reflector, module,
// Connect, favourites); on the right the display with Last Heard beside
// it, then PTT and levels.
struct ContentView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        NavigationSplitView {
            ControlsSidebar()
                .navigationSplitViewColumnWidth(min: 250, ideal: 270, max: 340)
        } detail: {
            RadioPanel()
        }
        .toolbar {
            ToolbarItem {
                SettingsLink { Label("Settings", systemImage: "gearshape") }
                    .help("Settings")
            }
        }
        .alert("Connect failed", isPresented: Binding(
            get: { model.connectError != nil }, set: { if !$0 { model.connectError = nil } })) {
            Button("OK") {}
        } message: {
            Text(model.connectError ?? "")
        }
    }
}

// MARK: - Left: the controls

struct ControlsSidebar: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        @Bindable var settings = model.settings
        let idle = model.linkState == .idle
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 14) {
                // The mode switch. Only D-Star is on the Mac so far.
                Picker("Mode", selection: Binding(get: { "D-STAR" }, set: { _ in })) {
                    Text("D-STAR").tag("D-STAR")
                    Text("DMR").tag("DMR")
                    Text("YSF").tag("YSF")
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .help("DMR and YSF aren't in the Mac app yet")

                Grid(alignment: .leading, horizontalSpacing: 8, verticalSpacing: 10) {
                    GridRow {
                        Text("Reflector:").gridColumnAlignment(.trailing)
                        ReflectorPicker().disabled(!idle)
                    }
                    GridRow {
                        Text("Module:")
                        HStack(spacing: 6) {
                            Picker("Target module:", selection: $settings.module) {
                                Text("Select module...").tag("")
                                Divider()
                                ForEach(AppModel.modules, id: \.self) { Text($0).tag($0) }
                            }
                            .labelsHidden()
                            .disabled(!idle)
                            Button {
                                model.toggleFavourite()
                            } label: {
                                Image(systemName: model.currentIsFavourite ? "star.fill" : "star")
                            }
                            .buttonStyle(.borderless)
                            .foregroundStyle(model.currentIsFavourite ? .yellow : .secondary)
                            .disabled(settings.reflector.isEmpty || settings.module.isEmpty)
                            .help(model.currentIsFavourite ? "Remove from favourites" : "Add to favourites")
                        }
                    }
                }

                connectButton
            }
            .padding(14)

            Divider()

            Text("Favourites")
                .font(.headline)
                .padding(.horizontal, 14).padding(.top, 10)
            FavouritesList()

            Text(model.reflectorStatus)
                .font(.caption).foregroundStyle(.secondary)
                .lineLimit(2)
                .padding(.horizontal, 14).padding(.vertical, 8)
        }
    }

    private var connectButton: some View {
        let state = model.linkState
        let lamp: Color = switch state {
        case .idle: .secondary.opacity(0.5)
        case .connecting, .disconnecting: .orange
        case .connected: .green
        }
        return Button {
            if state == .idle { model.connect() } else { model.disconnect() }
        } label: {
            HStack(spacing: 8) {
                Circle().fill(lamp).frame(width: 9, height: 9)
                    .shadow(color: state == .connected ? .green : .clear, radius: 3)
                Text(state == .idle || state == .connecting ? "Connect" : "Disconnect")
            }
            .frame(maxWidth: .infinity)
        }
        .controlSize(.large)
        .keyboardShortcut(.return, modifiers: .command)
        .disabled(state == .idle ? !model.canConnect : state != .connected)
        .help(state == .idle && model.settings.callsign.count < 3 ? "Set your callsign in Settings first" : "")
    }
}

// Favourites, "XLX098 – module G" as on Linux: picking one loads its
// reflector and module.
struct FavouritesList: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let favourites = model.settings.favourites
        List(selection: Binding<String?>(
            get: { model.selectedFavourite },
            set: { if let key = $0 { model.selectFavourite(key) } })) {
            ForEach(favourites, id: \.self) { key in
                Label(Self.text(key), systemImage: "star.fill")
                    .tag(key)
                    .contextMenu {
                        Button("Remove from favourites") { model.removeFavourite(key) }
                    }
            }
        }
        .listStyle(.sidebar)
        .overlay {
            if favourites.isEmpty {
                Text("Pick a reflector and module, then click ☆ to add it here.")
                    .font(.callout).foregroundStyle(.secondary)
                    .multilineTextAlignment(.center).padding()
            }
        }
        // The Delete key removes the selected favourite, as on Linux.
        .onDeleteCommand {
            if let key = model.selectedFavourite { model.removeFavourite(key) }
        }
    }

    static func text(_ key: String) -> String {
        let parts = key.split(separator: " ")
        guard parts.count == 2 else { return key }
        return "\(parts[0]) \u{2013} module \(parts[1])"
    }
}

// The Linux reflector box: a drop-down with incremental search. Click it,
// type, and pick with the arrow keys and Return, or click.
struct ReflectorPicker: View {
    @Environment(AppModel.self) private var model
    @State private var open = false
    @State private var query = ""
    @State private var highlight = 0
    @FocusState private var searchFocused: Bool

    var body: some View {
        let name = model.settings.reflector
        let current = model.reflector(named: name)
        Button {
            query = ""
            open = true
        } label: {
            HStack {
                Text(name.isEmpty ? "Select reflector..." : name)
                    .font(name.isEmpty ? .body : .body.monospaced())
                    .foregroundStyle(name.isEmpty ? .secondary : .primary)
                Spacer(minLength: 4)
                Image(systemName: "chevron.up.chevron.down")
                    .font(.caption2.weight(.semibold)).foregroundStyle(.secondary)
            }
            .frame(maxWidth: .infinity)
        }
        .help(current.map { [$0.country, $0.comment].filter { !$0.isEmpty }.joined(separator: " — ") } ?? "")
        .popover(isPresented: $open, arrowEdge: .trailing) { dropDown }
    }

    private var matches: [Reflector] { reflectorMatches(model.reflectors, query) }

    private var dropDown: some View {
        let list = matches
        return VStack(spacing: 0) {
            TextField("Search reflectors (e.g. 123, XLX123, XRF587)...", text: $query)
                .textFieldStyle(.roundedBorder)
                .focused($searchFocused)
                .padding(10)
                .onChange(of: query) { highlight = 0 }
                .onKeyPress(.downArrow) {
                    highlight = min(highlight + 1, max(0, list.count - 1))
                    return .handled
                }
                .onKeyPress(.upArrow) {
                    highlight = max(highlight - 1, 0)
                    return .handled
                }
                .onSubmit { if list.indices.contains(highlight) { pick(list[highlight]) } }
            Divider()
            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(spacing: 0) {
                        ForEach(Array(list.enumerated()), id: \.element.id) { index, reflector in
                            row(reflector, highlighted: index == highlight)
                                .id(reflector.id)
                                .onTapGesture { pick(reflector) }
                        }
                    }
                }
                .onChange(of: highlight) {
                    if list.indices.contains(highlight) { proxy.scrollTo(list[highlight].id) }
                }
                .onAppear {
                    // Opened with the current pick highlighted, in view.
                    if let index = list.firstIndex(where: { $0.name == model.settings.reflector }) {
                        highlight = index
                        proxy.scrollTo(list[index].id, anchor: .center)
                    }
                    searchFocused = true
                }
            }
            Divider()
            Text(query.isEmpty ? model.reflectorStatus : "\(list.count) of \(model.reflectors.count) reflectors")
                .font(.caption).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 10).padding(.vertical, 6)
        }
        .frame(width: 400, height: 440)
    }

    private func row(_ reflector: Reflector, highlighted: Bool) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack {
                Text(reflector.name).font(.body.monospaced().weight(.medium))
                Spacer()
                Text(reflector.country).lineLimit(1)
                    .foregroundStyle(highlighted ? .white.opacity(0.85) : .secondary)
            }
            if !reflector.comment.isEmpty {
                Text(reflector.comment).font(.caption).lineLimit(1)
                    .foregroundStyle(highlighted ? .white.opacity(0.85) : .secondary)
            }
        }
        .foregroundStyle(highlighted ? .white : .primary)
        .padding(.horizontal, 10).padding(.vertical, 5)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(highlighted ? Color.accentColor : .clear, in: RoundedRectangle(cornerRadius: 5))
        .padding(.horizontal, 4)
        .contentShape(Rectangle())
    }

    private func pick(_ reflector: Reflector) {
        model.settings.reflector = reflector.name
        open = false
    }
}

// A reflector name or number ("XLX09", "098", "XRF7") matches names by
// prefix -- digits alone match the number, so "307" finds XLX307 as in the
// Linux picker -- and not the comments, which often mention other
// reflectors ("Backup, use XLX097"). Other text searches name, country
// and comment.
func reflectorMatches(_ reflectors: [Reflector], _ search: String) -> [Reflector] {
    let query = search.trimmingCharacters(in: .whitespaces)
    guard !query.isEmpty else { return reflectors }
    if query.contains(where: \.isNumber), query.allSatisfy({ $0.isLetter || $0.isNumber }) {
        let upper = query.uppercased()
        let digitsOnly = upper.allSatisfy(\.isNumber)
        return reflectors.filter {
            let name = $0.name.uppercased()
            return name.hasPrefix(upper) || (digitsOnly && name.drop(while: \.isLetter).hasPrefix(upper))
        }
    }
    return reflectors.filter {
        $0.name.localizedCaseInsensitiveContains(query) || $0.country.localizedCaseInsensitiveContains(query)
            || $0.comment.localizedCaseInsensitiveContains(query)
    }
}

// MARK: - Main area: display and Last Heard, PTT, levels

struct RadioPanel: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        VStack(spacing: 14) {
            HStack(alignment: .top, spacing: 14) {
                DisplayPanel()
                    .frame(minWidth: 440, maxHeight: .infinity)
                LastHeardPane()
                    .frame(minWidth: 340, idealWidth: 430, maxWidth: 560)
            }
            .frame(maxHeight: .infinity)
            Banners()
            pttButton
            LevelsStrip()
        }
        .padding(16)
        .frame(minWidth: 820, minHeight: 560)
    }

    // A toggle, as on Linux: click or the space bar starts sending, and
    // again stops it.
    private var pttButton: some View {
        Button {
            model.togglePtt()
        } label: {
            Label(model.ptt ? "Sending (click to stop)" : "PTT to send", systemImage: "mic.fill")
                .font(.title2.weight(.semibold))
                .frame(maxWidth: .infinity, minHeight: 56)
        }
        .buttonStyle(.borderedProminent)
        .tint(model.ptt ? .red : .accentColor)
        .keyboardShortcut(.space, modifiers: [])
        .disabled(!model.canTransmit)
    }
}

// The radio's display: RX/TX lamps, what we're linked to, who's talking
// and the rest of their header (the Linux "Last received header" fields,
// kept after the over ends), and the status line.
struct DisplayPanel: View {
    @Environment(AppModel.self) private var model
    @Environment(\.colorScheme) private var scheme

    private static let time: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f
    }()

    // A dark display in Dark Mode; in Light Mode a pale, backlit-LCD
    // blue-grey that sits with the other controls.
    private var dark: Bool { scheme == .dark }
    private var accent: Color {
        dark ? Color(red: 0.4, green: 0.75, blue: 1.0) : Color(red: 0.1, green: 0.38, blue: 0.72)
    }
    private var talking: Color { dark ? .green : Color(red: 0.05, green: 0.55, blue: 0.2) }
    private var background: [Color] {
        dark ? [Color(red: 0.08, green: 0.10, blue: 0.13), Color(red: 0.03, green: 0.04, blue: 0.06)]
             : [Color(red: 0.94, green: 0.96, blue: 0.98), Color(red: 0.87, green: 0.91, blue: 0.95)]
    }

    var body: some View {
        let h = model.header
        let receiving = model.receivingID != nil
        let transmitting = model.transmitting || model.ptt
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Lamp(label: "RX", on: receiving, color: .green)
                Spacer()
                Text("D-STAR").font(.system(size: 22, weight: .bold)).foregroundStyle(accent)
                Spacer()
                Lamp(label: "TX", on: transmitting, color: .orange)
            }
            .padding(.bottom, 12)
            line

            HStack(alignment: .firstTextBaseline, spacing: 12) {
                fieldLabel("Reflector:")
                Text(linkText).font(.system(size: 24, weight: .semibold, design: .monospaced))
                    .foregroundStyle(model.linkState == .connected ? .primary : .secondary)
                    .lineLimit(1).minimumScaleFactor(0.6)
            }
            .padding(.vertical, 12)
            line

            HStack(alignment: .firstTextBaseline, spacing: 12) {
                fieldLabel("From:")
                Text(h.myCall)
                    .font(.system(size: 52, weight: .bold, design: .monospaced))
                    .foregroundStyle(receiving ? talking : .primary)
                    .lineLimit(1).minimumScaleFactor(0.5)
                    .textSelection(.enabled)
            }
            .padding(.top, 10)
            Text(headerTimeText)
                .font(.system(size: 17, weight: .medium).monospacedDigit())
                .foregroundStyle(.secondary)
                .padding(.bottom, 12)

            Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 8) {
                GridRow {
                    fieldLabel("MYCALL2:"); value(h.myCall2)
                    fieldLabel("URCALL:"); value(h.urCall)
                }
                GridRow {
                    fieldLabel("RPT1:"); value(h.rpt1)
                    fieldLabel("RPT2:"); value(h.rpt2)
                }
                GridRow {
                    fieldLabel("TX message:")
                    Text(h.txMessage).font(.system(size: 17, weight: .medium)).textSelection(.enabled)
                        .gridCellColumns(3)
                }
            }

            Spacer(minLength: 14)
            StatusTile()
        }
        .padding(20)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            RoundedRectangle(cornerRadius: 14)
                .fill(LinearGradient(colors: background, startPoint: .top, endPoint: .bottom)))
        .overlay(
            RoundedRectangle(cornerRadius: 14)
                .stroke(receiving ? talking.opacity(0.7) : Color.primary.opacity(dark ? 0.12 : 0.15),
                        lineWidth: receiving ? 2 : 1))
        .animation(.easeOut(duration: 0.15), value: receiving)
    }

    private var line: some View { Rectangle().fill(Color.primary.opacity(0.12)).frame(height: 1) }

    private var linkText: String {
        let s = model.settings
        if model.linkState == .connected { return "\(model.linkedReflector)  module \(model.linkedModule)" }
        if s.reflector.isEmpty { return "—" }
        return s.module.isEmpty ? s.reflector : "\(s.reflector)  module \(s.module)"
    }

    private var headerTimeText: String {
        guard let time = model.headerTime else { return " " }
        return "\(Self.time.string(from: time))  •  D-STAR"
    }

    private func fieldLabel(_ text: String) -> some View {
        Text(text).font(.system(size: 15, weight: .medium)).foregroundStyle(accent.opacity(0.85))
            .gridColumnAlignment(.trailing)
    }

    private func value(_ text: String) -> some View {
        Text(text).font(.system(size: 17, weight: .medium, design: .monospaced)).textSelection(.enabled)
            .frame(minWidth: 110, alignment: .leading)
    }
}

// An RX or TX lamp.
struct Lamp: View {
    let label: String
    let on: Bool
    let color: Color

    var body: some View {
        HStack(spacing: 7) {
            Circle()
                .fill(on ? color : Color.primary.opacity(0.15))
                .frame(width: 13, height: 13)
                .shadow(color: on ? color : .clear, radius: 5)
            Text(label).font(.system(size: 18, weight: .bold))
                .foregroundStyle(on ? color : .secondary)
        }
    }
}

// The status line, in Linux words: grey when disconnected, orange while
// connecting, green when connected, red on an error.
struct StatusTile: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let (color, icon) = style
        Label(model.status, systemImage: icon)
            .font(.system(size: 17, weight: .semibold))
            .foregroundStyle(color)
            .lineLimit(2)
            .padding(.horizontal, 14).padding(.vertical, 10)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(color.opacity(0.15), in: RoundedRectangle(cornerRadius: 9))
            .overlay(RoundedRectangle(cornerRadius: 9).stroke(color.opacity(0.4), lineWidth: 1))
    }

    private var style: (Color, String) {
        if model.statusIsError { return (.red, "exclamationmark.triangle.fill") }
        return switch model.linkState {
        case .connected: (.green, "checkmark.circle.fill")
        case .connecting, .disconnecting: (.orange, "arrow.triangle.2.circlepath")
        case .idle: (.gray, "circle.slash")
        }
    }
}

// Microphone and Speaker volume sliders with their meters, Auto level and
// Record.
struct LevelsStrip: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        @Bindable var settings = model.settings
        HStack(spacing: 16) {
            VStack(spacing: 10) {
                LevelControl(icon: "mic.fill", name: "Microphone", volume: $settings.micVolume, db: model.micDb)
                LevelControl(icon: "speaker.wave.2.fill", name: "Speaker", volume: $settings.speakerVolume,
                             db: model.speakerDb)
            }
            Divider().frame(height: 64)
            VStack(alignment: .leading, spacing: 10) {
                Toggle("Auto level", isOn: $settings.autoLevel)
                    .help("Brings quiet and loud stations to a similar level")
                recordButton
            }
            .fixedSize()
        }
        .padding(12)
        .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 10))
        .onChange(of: settings.micVolume) { model.applyLevels() }
        .onChange(of: settings.speakerVolume) { model.applyLevels() }
        .onChange(of: settings.autoLevel) { model.applyLevels() }
    }

    // Records what's received to ~/Music/DV3K Client, like the Linux app.
    private var recordButton: some View {
        Toggle(isOn: Binding(get: { model.recording }, set: { model.setRecording($0) })) {
            Label("Record", systemImage: "record.circle")
        }
        .toggleStyle(.button)
        .tint(.red)
        .disabled(model.linkState != .connected)
        .help("Record what you hear to a WAV file (File › Open Recordings Folder)")
    }
}

// Last Heard, in a box beside the display and as tall as it.
struct LastHeardPane: View {
    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Last Heard").font(.headline).padding(.horizontal, 4)
            LastHeardTable()
                .clipShape(RoundedRectangle(cornerRadius: 8))
                .overlay(RoundedRectangle(cornerRadius: 8).stroke(Color.primary.opacity(0.12), lineWidth: 1))
        }
        .frame(maxHeight: .infinity)
    }
}

// The Linux main window's warning banners.
struct Banners: View {
    @Environment(AppModel.self) private var model
    private static let latencyHelp = "https://keit.github.io/DV3000Client/getting-started.html#ftdi-latency-timer"

    var body: some View {
        let network = model.settings.thumbdvMode == .network
        if model.thumbdvSlow {
            banner(Text("The ThumbDV can't keep up: its replies are taking about \(Int(max(model.encodeMs, model.decodeMs).rounded())) ms.").bold()
                + Text(" Audio will break up. ")
                + Text(network
                    ? "On the machine running AMBEServer, set the ThumbDV's FTDI latency timer to 1 ms, and on Wi-Fi turn off power saving on both machines: "
                    : "Check the ThumbDV's USB connection: ")
                + Text(.init("[see Getting Started](\(Self.latencyHelp)).")))
        }
        if model.thumbdvShared {
            banner(Text(network ? "Another program seems to be using this AMBEServer:" : "Another program seems to be using the ThumbDV:").bold()
                + Text(network
                    ? " replies are arriving for requests this app didn't send, and audio will break up. An AMBEServer serves one client at a time, and a connected DV3K Client counts even when idle: press Disconnect on the other machine."
                    : " replies are arriving for requests this app didn't send, and audio will break up. Close the other program."))
        }
    }

    private func banner(_ text: Text) -> some View {
        Label { text } icon: { Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange) }
            .padding(10)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(.orange.opacity(0.12), in: RoundedRectangle(cornerRadius: 8))
    }
}

// The Linux app's columns: Time, Callsign, Reflector, Module, Message.
struct LastHeardTable: View {
    @Environment(AppModel.self) private var model

    private static let time: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f
    }()

    var body: some View {
        Table(model.lastHeard) {
            TableColumn("Time") { Text(Self.time.string(from: $0.start)).monospacedDigit() }
                .width(min: 60, ideal: 70)
            TableColumn("Callsign") { Text($0.callsign).font(.body.monospaced()) }
            TableColumn("Reflector") { Text($0.reflector).font(.body.monospaced()) }
            TableColumn("Module") { Text($0.module).font(.body.monospaced()) }
                .width(min: 50, ideal: 55)
            TableColumn("Message") { Text($0.message) }
        }
        .frame(minHeight: 140)
    }
}

// A Volume slider over its level meter, as in the Linux app's Microphone
// and Speaker boxes.
struct LevelControl: View {
    let icon: String
    let name: String
    @Binding var volume: Int
    let db: Double

    var body: some View {
        HStack(spacing: 10) {
            Image(systemName: icon)
                .font(.title3).foregroundStyle(.secondary)
                .frame(width: 26)
                .help(name)
            VStack(alignment: .leading, spacing: 4) {
                HStack {
                    Slider(value: Binding(get: { Double(volume) }, set: { volume = Int($0.rounded()) }), in: 0 ... 100)
                    Text(gainText).font(.caption.monospacedDigit()).foregroundStyle(.secondary)
                        .frame(width: 48, alignment: .trailing)
                }
                .help("\(name) volume: 50 is unchanged, 100 is +12 dB, 0 mutes")
                LevelMeter(db: db)
            }
        }
    }

    // The Linux curve (audio_gain.h): -30..0 dB below the middle, 0..+12 above.
    private var gainText: String {
        if volume <= 0 { return "mute" }
        let gain = volume <= 50 ? Double(volume - 50) * 0.6 : Double(volume - 50) * 0.24
        return String(format: "%+.0f dB", gain)
    }
}

// Peak level, -48..0 dBFS like the Linux meters: green, yellow from -12,
// red from -3. Speech should peak around -12 to -6.
struct LevelMeter: View {
    let db: Double

    var body: some View {
        HStack(spacing: 8) {
            GeometryReader { geo in
                let fraction = min(1, max(0, (db + 48) / 48))
                ZStack(alignment: .leading) {
                    Capsule().fill(.quaternary)
                    Capsule().fill(color).frame(width: geo.size.width * fraction)
                }
            }
            .frame(height: 6)
            Text(db <= -120 ? "–" : String(format: "%.0f dB", db))
                .font(.caption.monospacedDigit()).foregroundStyle(.secondary)
                .frame(width: 48, alignment: .trailing)
        }
    }

    private var color: Color { db >= -3 ? .red : db >= -12 ? .yellow : .green }
}
