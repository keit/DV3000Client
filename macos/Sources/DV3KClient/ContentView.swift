import SwiftUI

struct ContentView: View {
    @Environment(AppModel.self) private var model
    @State private var search = ""

    var body: some View {
        NavigationSplitView {
            ReflectorList(search: $search)
                .navigationSplitViewColumnWidth(min: 220, ideal: 260)
        } detail: {
            SessionView()
        }
        .searchable(text: $search, placement: .sidebar, prompt: "Reflector, country or comment")
    }
}

// The sidebar: every XLX/XRF reflector, searchable; picking one is what
// Connect links to.
struct ReflectorList: View {
    @Environment(AppModel.self) private var model
    @Binding var search: String

    private var matches: [Reflector] {
        let query = search.trimmingCharacters(in: .whitespaces)
        guard !query.isEmpty else { return model.reflectors }
        // A reflector name or number ("XLX09", "098", "XRF7") matches names
        // by prefix -- digits alone match the number, so "307" finds XLX307
        // as in the Linux picker -- and not the comments, which often
        // mention other reflectors ("Backup, use XLX097").
        if query.contains(where: \.isNumber), query.allSatisfy({ $0.isLetter || $0.isNumber }) {
            let upper = query.uppercased()
            let digitsOnly = upper.allSatisfy(\.isNumber)
            return model.reflectors.filter {
                let name = $0.name.uppercased()
                return name.hasPrefix(upper) || (digitsOnly && name.drop(while: \.isLetter).hasPrefix(upper))
            }
        }
        return model.reflectors.filter {
            $0.name.localizedCaseInsensitiveContains(query) || $0.country.localizedCaseInsensitiveContains(query)
                || $0.comment.localizedCaseInsensitiveContains(query)
        }
    }

    var body: some View {
        @Bindable var settings = model.settings
        // Favourite rows are tagged "fav:XLX098 G"; picking one loads its
        // reflector and module, as choosing them by hand would.
        List(selection: Binding<String?>(
            get: { settings.reflector.isEmpty ? nil : settings.reflector },
            set: { tag in
                // Linked: the list still scrolls, but the pick stays put.
                guard let tag, model.linkState == .idle else { return }
                if tag.hasPrefix("fav:") {
                    model.selectFavourite(String(tag.dropFirst(4)))
                } else {
                    settings.reflector = tag
                }
            })) {
            if !settings.favourites.isEmpty && search.isEmpty {
                Section("Favourites") {
                    ForEach(settings.favourites, id: \.self) { key in
                        Label(key, systemImage: "star.fill")
                            .font(.body.monospaced().weight(.medium))
                            .tag("fav:" + key)
                            .contextMenu {
                                Button("Remove from Favourites") { model.removeFavourite(key) }
                            }
                    }
                    .onDelete { settings.favourites.remove(atOffsets: $0) }
                }
            }
            Section(settings.favourites.isEmpty || !search.isEmpty ? "" : "Reflectors") {
                ForEach(matches) { reflector in
                    VStack(alignment: .leading, spacing: 2) {
                        HStack {
                            Text(reflector.name).font(.body.monospaced().weight(.medium))
                            Spacer()
                            Text(reflector.country).foregroundStyle(.secondary).lineLimit(1)
                        }
                        if !reflector.comment.isEmpty {
                            Text(reflector.comment).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                        }
                    }
                    .tag(reflector.name)
                }
            }
        }
        .safeAreaInset(edge: .bottom) {
            Text(model.reflectorStatus)
                .font(.caption).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 12).padding(.vertical, 6)
                .background(.bar)
        }
    }
}

struct SessionView: View {
    @Environment(AppModel.self) private var model
    @State private var showLog = false

    var body: some View {
        @Bindable var settings = model.settings
        VStack(alignment: .leading, spacing: 14) {
            HStack(spacing: 12) {
                Text(settings.reflector.isEmpty ? "No reflector selected" : settings.reflector)
                    .font(.title2.monospaced().weight(.semibold))
                Picker("Module", selection: $settings.module) {
                    ForEach(AppModel.modules, id: \.self) { Text($0).tag($0) }
                }
                .frame(width: 110)
                .disabled(model.linkState != .idle)
                Button {
                    model.toggleFavourite()
                } label: {
                    Image(systemName: model.currentIsFavourite ? "star.fill" : "star")
                }
                .buttonStyle(.borderless)
                .foregroundStyle(model.currentIsFavourite ? .yellow : .secondary)
                .disabled(settings.reflector.isEmpty)
                .help(model.currentIsFavourite ? "Remove from Favourites" : "Add to Favourites")
                Spacer()
                connectButton
            }

            Text(model.status)
                .foregroundStyle(model.linkState == .connected ? .primary : .secondary)

            if model.thumbdvSlow {
                Label(String(format: "The ThumbDV is answering slowly (%.0f ms) -- audio will break up. Check its USB connection, or the network to an AMBEServer.",
                             max(model.encodeMs, model.decodeMs)),
                      systemImage: "exclamationmark.triangle.fill")
                    .foregroundStyle(.orange)
            }

            NowView()

            pttButton
            HStack(alignment: .top, spacing: 12) {
                GroupBox("Microphone") {
                    LevelControl(volume: $settings.micVolume, db: model.micDb)
                }
                GroupBox("Speaker") {
                    VStack(alignment: .leading, spacing: 6) {
                        LevelControl(volume: $settings.speakerVolume, db: model.speakerDb)
                        HStack {
                            Toggle("Auto level", isOn: $settings.autoLevel)
                                .help("Brings quiet and loud stations to a similar level")
                            Spacer()
                            recordButton
                        }
                    }
                }
            }
            .onChange(of: settings.micVolume) { model.applyLevels() }
            .onChange(of: settings.speakerVolume) { model.applyLevels() }
            .onChange(of: settings.autoLevel) { model.applyLevels() }

            Text("Last Heard").font(.headline)
            LastHeardTable()

            DisclosureGroup("Log", isExpanded: $showLog) {
                LogView().frame(minHeight: 120, maxHeight: 200)
            }
        }
        .padding(16)
        .frame(minWidth: 560, minHeight: 480)
    }

    @ViewBuilder private var connectButton: some View {
        switch model.linkState {
        case .idle:
            Button("Connect") { model.connect() }
                .keyboardShortcut(.return, modifiers: .command)
                .disabled(!model.canConnect)
                .help(model.settings.callsign.count < 3 ? "Set your callsign in Settings first" : "")
        case .connecting:
            HStack { ProgressView().controlSize(.small); Button("Connect") {}.disabled(true) }
        case .connected:
            Button("Disconnect") { model.disconnect() }
                .keyboardShortcut(.return, modifiers: .command)
        case .disconnecting:
            HStack { ProgressView().controlSize(.small); Button("Disconnect") {}.disabled(true) }
        }
    }

    // Records what's received to ~/Music/DV3K Client, like the Linux app.
    private var recordButton: some View {
        Toggle(isOn: Binding(get: { model.recording }, set: { model.setRecording($0) })) {
            Label(model.recording ? "Recording" : "Record", systemImage: "record.circle")
        }
        .toggleStyle(.button)
        .tint(.red)
        .disabled(model.linkState != .connected)
        .help(model.recordingURL?.lastPathComponent ?? "Record what you hear to a WAV file in ~/Music/DV3K Client")
    }

    // Click or the space bar toggles, like the Linux app's PTT button.
    private var pttButton: some View {
        Button {
            model.togglePtt()
        } label: {
            Text(model.ptt ? "Transmitting — click or Space to stop" : "PTT (Space)")
                .font(.title3.weight(.semibold))
                .frame(maxWidth: .infinity, minHeight: 44)
        }
        .buttonStyle(.borderedProminent)
        .tint(model.ptt ? .red : .accentColor)
        .keyboardShortcut(.space, modifiers: [])
        .disabled(!model.canTransmit)
    }
}

// Who's talking now (or that we are), with the header's routing.
struct NowView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        GroupBox {
            if model.transmitting {
                Label("Transmitting as \(model.settings.callsign.uppercased()) \(model.settings.moduleSuffix.uppercased())",
                      systemImage: "mic.fill")
                    .font(.title3).foregroundStyle(.red)
                    .frame(maxWidth: .infinity, minHeight: 56, alignment: .leading)
            } else if let rx = model.receiving {
                VStack(alignment: .leading, spacing: 4) {
                    HStack(alignment: .firstTextBaseline) {
                        Label(rx.callsign, systemImage: "speaker.wave.2.fill")
                            .font(.title2.monospaced().weight(.semibold))
                        Spacer()
                        Text(String(format: "%.1f s", rx.seconds)).monospacedDigit().foregroundStyle(.secondary)
                    }
                    Text(rx.message.isEmpty ? " " : "“\(rx.message)”")
                    Text("UR \(rx.urCall)   RPT1 \(rx.rpt1)   RPT2 \(rx.rpt2)")
                        .font(.caption.monospaced()).foregroundStyle(.secondary)
                }
                .frame(maxWidth: .infinity, minHeight: 56, alignment: .leading)
            } else {
                Text(model.linkState == .connected ? "Listening" : " ")
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: .infinity, minHeight: 56, alignment: .leading)
            }
        }
    }
}

struct LastHeardTable: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        Table(model.lastHeard) {
            TableColumn("Time") { Text($0.start.formatted(date: .omitted, time: .standard)).monospacedDigit() }
                .width(min: 70, ideal: 80)
            TableColumn("Callsign") { Text($0.callsign).font(.body.monospaced()) }
                .width(min: 90, ideal: 110)
            TableColumn("Message") { Text($0.message) }
            TableColumn("Via") { Text($0.rpt1).font(.body.monospaced()) }
                .width(min: 80, ideal: 90)
            TableColumn("Length") { entry in
                Text(String(format: "%.1f s", entry.seconds)).monospacedDigit()
            }
            .width(min: 50, ideal: 60)
            TableColumn("Reflector") { Text("\($0.reflector) \($0.module)").font(.body.monospaced()) }
                .width(min: 80, ideal: 90)
        }
        .frame(minHeight: 140)
    }
}

struct LogView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        ScrollViewReader { proxy in
            // One Text, so a selection can span lines (and Copy takes them all).
            ScrollView {
                Text(model.log.joined(separator: "\n"))
                    .font(.caption.monospaced())
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                Color.clear.frame(height: 1).id("end")
            }
            .onChange(of: model.log.count) {
                proxy.scrollTo("end", anchor: .bottom)
            }
        }
        .padding(6)
        .background(.background.secondary, in: RoundedRectangle(cornerRadius: 6))
    }
}

// A Volume slider over a level meter, as in the Linux app's Microphone and
// Speaker boxes.
struct LevelControl: View {
    @Binding var volume: Int
    let db: Double

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text("Volume").font(.caption).foregroundStyle(.secondary)
                Slider(value: Binding(get: { Double(volume) }, set: { volume = Int($0.rounded()) }), in: 0 ... 100)
                Text(gainText).font(.caption.monospacedDigit()).foregroundStyle(.secondary)
                    .frame(width: 48, alignment: .trailing)
            }
            .help("50 is unchanged, 100 is +12 dB, 0 mutes")
            LevelMeter(db: db)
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
