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
        // Settings can pick the network too: the lists follow it.
        .onChange(of: model.settings.dmrNetwork) { model.setDmrNetwork(model.settings.dmrNetwork) }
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
        VStack(alignment: .leading, spacing: 0) {
            VStack(alignment: .leading, spacing: 14) {
                ModeSwitch()
                switch model.settings.mode {
                case .dstar: DStarControls()
                case .dmr: DmrControls()
                case .ysf: YsfControls()
                }
            }
            .padding(14)

            Divider()

            Text("Favourites")
                .font(.headline)
                .padding(.horizontal, 14).padding(.top, 10)
            switch model.settings.mode {
            case .dstar: FavouritesList()
            case .dmr: DmrFavouritesList()
            case .ysf: YsfFavouritesList()
            }

            Text(listStatus)
                .font(.caption).foregroundStyle(.secondary)
                .lineLimit(2)
                .padding(.horizontal, 14).padding(.vertical, 8)
        }
    }

    private var listStatus: String {
        switch model.settings.mode {
        case .dstar: model.reflectorStatus
        case .dmr: model.dmr.talkgroupStatus
        case .ysf: model.ysf.status
        }
    }
}

// D-STAR / DMR / YSF, locked while connected.
struct ModeSwitch: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        Picker("Mode", selection: Binding(
            get: { model.settings.mode.rawValue },
            set: { tag in
                guard model.linkState == .idle, let mode = AppSettings.Mode(rawValue: tag) else { return }
                model.settings.mode = mode
            })) {
            Text("D-STAR").tag(AppSettings.Mode.dstar.rawValue)
            Text("DMR").tag(AppSettings.Mode.dmr.rawValue)
            Text("YSF").tag(AppSettings.Mode.ysf.rawValue)
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .disabled(model.linkState != .idle)
        .help(model.linkState == .idle ? "" : "Disconnect to change mode")
    }
}

// Connect/Disconnect with a lamp: grey, orange while changing, green.
struct ConnectButton: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let state = model.linkState
        let lamp: Color = switch state {
        case .idle: .secondary.opacity(0.5)
        case .connecting, .disconnecting: .orange
        case .connected: .green
        }
        Button {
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
        .help(model.connectHint)
    }
}

struct DStarControls: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        @Bindable var settings = model.settings
        let idle = model.linkState == .idle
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
                        // Every module's traffic, like a radio's Repeater
                        // Monitor: REF reflectors and DPlus gateways only.
                        if model.reflector(named: settings.reflector)?.dplus == true || settings.module == "*" {
                            Text("All modules").tag("*")
                        }
                        Divider()
                        ForEach(AppModel.modules, id: \.self) { Text($0).tag($0) }
                    }
                    .labelsHidden()
                    .disabled(!idle)
                    .help(settings.module == "*"
                        ? "REF reflectors and DPlus gateways only: listen to every module (no transmitting)" : "")
                    FavouriteStar(on: model.currentIsFavourite,
                                  enabled: !settings.reflector.isEmpty && !settings.module.isEmpty) {
                        model.toggleFavourite()
                    }
                }
            }
        }
        ConnectButton()
    }
}

struct FavouriteStar: View {
    let on: Bool
    let enabled: Bool
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: on ? "star.fill" : "star")
        }
        .buttonStyle(.borderless)
        .foregroundStyle(on ? .yellow : .secondary)
        .disabled(!enabled)
        .help(on ? "Remove from favourites" : "Add to favourites")
    }
}

// The Linux DMR tab's controls: network, talkgroup (or a DMR ID for a
// private call), Connect and Scan, and the current subscription.
struct DmrControls: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let settings = model.settings
        let connected = model.linkState == .connected
        controls(settings, connected)
            .onAppear { model.normaliseDmrNetwork() }
            .onChange(of: settings.configuredNetworks) { model.normaliseDmrNetwork() }
    }

    @ViewBuilder private func controls(_ settings: AppSettings, _ connected: Bool) -> some View {
        Grid(alignment: .leading, horizontalSpacing: 8, verticalSpacing: 10) {
            GridRow {
                Text("Network:").gridColumnAlignment(.trailing)
                // The networks that are set up, as Linux's combo lists them.
                if settings.configuredNetworks.isEmpty {
                    SettingsLink { Text("Set up in Settings...") }
                        .help("Set up a DMR network (ID, server, password) in Settings.")
                } else {
                    Picker("Network:", selection: Binding(get: { model.dmrNetwork },
                                                          set: { model.setDmrNetwork($0) })) {
                        ForEach(settings.configuredNetworks, id: \.self) { Text($0.name).tag($0) }
                    }
                    .labelsHidden()
                    .disabled(model.linkState != .idle)
                }
            }
            GridRow {
                Text("Talkgroup:")
                HStack(spacing: 6) {
                    TalkgroupPicker()
                    FavouriteStar(on: model.currentDmrFavourite != nil, enabled: settings.dmrTalkgroup > 0) {
                        model.toggleDmrFavourite()
                    }
                }
            }
            GridRow {
                Color.clear.frame(width: 1, height: 1)
                Toggle("Private call", isOn: Binding(get: { settings.dmrPrivateCall },
                                                     set: { model.setPrivateCall($0) }))
                    .disabled(!model.isBrandMeister)
                    .help(model.isBrandMeister
                        ? "Call a DMR ID (unit to unit) instead of a talkgroup, e.g. 9990 for BrandMeister's Parrot echo test"
                        : "TGIF has no private calls")
            }
        }
        HStack(spacing: 8) {
            ConnectButton()
            Toggle(isOn: Binding(get: { model.scanning }, set: { model.setScanning($0) })) {
                Text(model.scanning ? "Scanning" : "Scan").frame(maxWidth: .infinity)
            }
            .toggleStyle(.button)
            .controlSize(.large)
            .tint(.orange)
            .frame(width: 96)
            .disabled(!model.canScan)
            .help("""
                Listen to all favourites ticked for scanning (BrandMeister). PTT is off while scanning; \
                turning Scan off puts the talkgroup of the last call heard in the talkgroup box.
                """)
        }
        HStack(alignment: .firstTextBaseline) {
            Text((model.scanning ? "" : "Current subscription: ") + model.subscriptionText)
                .font(.callout).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 4)
            Button("Unsubscribe") { model.unsubscribe() }
                .controlSize(.small)
                .disabled(!connected || model.subscribedId == 0 || !model.isBrandMeister)
                .help(model.isBrandMeister ? "Stop receiving the current subscription"
                                           : "On TGIF, transmit to 4000 to stop receiving")
        }
    }
}

// The Linux YSF tab's controls: reflector, the DG-ID to transmit with
// (remembered per reflector; changeable while connected) and Connect.
struct YsfControls: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let settings = model.settings
        Grid(alignment: .leading, horizontalSpacing: 8, verticalSpacing: 10) {
            GridRow {
                Text("Reflector:").gridColumnAlignment(.trailing)
                YsfReflectorPicker().disabled(model.linkState != .idle)
            }
            GridRow {
                Text("DG-ID:")
                HStack(spacing: 6) {
                    Picker("DG-ID:", selection: Binding(get: { settings.ysfDgId }, set: { model.setYsfDgId($0) })) {
                        ForEach(0 ... 99, id: \.self) { Text(String(format: "%02d", $0)).tag($0) }
                    }
                    .labelsHidden()
                    .frame(width: 70)
                    .help("""
                        DG-ID for your transmissions (00-99). On reflectors with rooms, such as YCS servers \
                        and JAPANLINK, it picks the room: your next transmission moves you to it.
                        """)
                    Spacer()
                    FavouriteStar(on: model.currentIsYsfFavourite, enabled: !settings.ysfReflector.isEmpty) {
                        model.toggleYsfFavourite()
                    }
                }
            }
        }
        ConnectButton()
    }
}

// YSF favourites: reflector names, as on Linux. Picking one loads it.
struct YsfFavouritesList: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let favourites = model.settings.ysfFavourites
        List(selection: Binding<String?>(
            get: { favourites.contains(model.settings.ysfReflector) ? model.settings.ysfReflector : nil },
            set: { if let name = $0 { model.selectYsfFavourite(name) } })) {
            ForEach(favourites, id: \.self) { name in
                Label(name, systemImage: "star.fill")
                    .tag(name)
                    .help(model.ysf.reflector(named: name)?.description ?? "Not in the reflector list")
                    .contextMenu {
                        Button("Remove from favourites") { model.removeYsfFavourite(name) }
                    }
            }
        }
        .listStyle(.sidebar)
        .overlay {
            if favourites.isEmpty {
                Text("Pick a reflector, then click ☆ to add it here.")
                    .font(.callout).foregroundStyle(.secondary)
                    .multilineTextAlignment(.center).padding()
            }
        }
        .onDeleteCommand {
            let name = model.settings.ysfReflector
            if favourites.contains(name) { model.removeYsfFavourite(name) }
        }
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
        return parts[1] == "*" ? "\(parts[0]) \u{2013} all modules" : "\(parts[0]) \u{2013} module \(parts[1])"
    }
}

// DMR favourites: picking one loads it into the talkgroup box (and
// subscribes, when connected). Group talkgroups get a box ticking them
// for Scan, as on Linux.
struct DmrFavouritesList: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let favourites = model.settings.dmrFavourites
        List(selection: Binding<DmrFavourite?>(
            get: { model.currentDmrFavourite },
            set: { if let f = $0 { model.pickTalkgroup(f.id, privateCall: f.private) } })) {
            ForEach(favourites, id: \.self) { favourite in
                HStack(spacing: 8) {
                    if model.canMonitor(favourite) {
                        Toggle("", isOn: Binding(get: { favourite.monitor },
                                                 set: { model.setMonitor(favourite, $0) }))
                            .labelsHidden()
                            .toggleStyle(.checkbox)
                            .help("Tick to include this talkgroup when scanning")
                    } else {
                        Image(systemName: "star.fill").foregroundStyle(.secondary).frame(width: 16)
                    }
                    Text(model.favouriteText(favourite)).lineLimit(1)
                }
                .tag(favourite)
                .contextMenu {
                    Button("Remove from favourites") { model.removeDmrFavourite(favourite) }
                }
            }
        }
        .listStyle(.sidebar)
        .overlay {
            if favourites.isEmpty {
                Text("Pick a talkgroup, then click ☆ to add it here.")
                    .font(.callout).foregroundStyle(.secondary)
                    .multilineTextAlignment(.center).padding()
            }
        }
        .onDeleteCommand {
            if let f = model.currentDmrFavourite { model.removeDmrFavourite(f) }
        }
    }
}

// MARK: - Search drop-downs

// One row of a search drop-down.
struct PickRow: Identifiable {
    let id: String
    let title: String
    var trailing = ""
    var subtitle = ""
}

// The Linux editable combo with incremental search, as a button that opens
// a search field over a list: type, then pick with the arrow keys and
// Return, or click. submitText, if given, gets first go at Return (e.g. a
// talkgroup number that isn't listed).
struct SearchPicker: View {
    let selection: String
    let placeholder: String
    let searchPrompt: String
    var help = ""
    let rows: (String) -> [PickRow]
    let currentID: String?
    let footer: (String, Int) -> String
    let onPick: (PickRow) -> Void
    var submitText: ((String) -> Bool)?

    @State private var open = false
    @State private var query = ""
    @State private var highlight = 0
    @FocusState private var searchFocused: Bool

    var body: some View {
        Button {
            query = ""
            open = true
        } label: {
            HStack {
                Text(selection.isEmpty ? placeholder : selection)
                    .foregroundStyle(selection.isEmpty ? .secondary : .primary)
                    .lineLimit(1)
                Spacer(minLength: 4)
                Image(systemName: "chevron.up.chevron.down")
                    .font(.caption2.weight(.semibold)).foregroundStyle(.secondary)
            }
            .frame(maxWidth: .infinity)
        }
        .help(help)
        .popover(isPresented: $open, arrowEdge: .trailing) { dropDown }
    }

    private var dropDown: some View {
        let list = rows(query)
        return VStack(spacing: 0) {
            TextField(searchPrompt, text: $query)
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
                .onSubmit {
                    if let submitText, submitText(query) {
                        open = false
                    } else if list.indices.contains(highlight) {
                        pick(list[highlight])
                    }
                }
            Divider()
            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(spacing: 0) {
                        ForEach(Array(list.enumerated()), id: \.element.id) { index, row in
                            rowView(row, highlighted: index == highlight)
                                .id(row.id)
                                .onTapGesture { pick(row) }
                        }
                    }
                }
                .onChange(of: highlight) {
                    if list.indices.contains(highlight) { proxy.scrollTo(list[highlight].id) }
                }
                .onAppear {
                    // Opened with the current pick highlighted, in view.
                    if let currentID, let index = list.firstIndex(where: { $0.id == currentID }) {
                        highlight = index
                        proxy.scrollTo(list[index].id, anchor: .center)
                    }
                    searchFocused = true
                }
            }
            Divider()
            Text(footer(query, list.count))
                .font(.caption).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 10).padding(.vertical, 6)
        }
        .frame(width: 400, height: 440)
    }

    private func rowView(_ row: PickRow, highlighted: Bool) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack {
                Text(row.title).font(.body.weight(.medium)).lineLimit(1)
                Spacer()
                Text(row.trailing).lineLimit(1)
                    .foregroundStyle(highlighted ? .white.opacity(0.85) : .secondary)
            }
            if !row.subtitle.isEmpty {
                Text(row.subtitle).font(.caption).lineLimit(1)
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

    private func pick(_ row: PickRow) {
        onPick(row)
        open = false
    }
}

struct ReflectorPicker: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let name = model.settings.reflector
        let current = model.reflector(named: name)
        SearchPicker(
            selection: name,
            placeholder: "Select reflector...",
            searchPrompt: "Search reflectors and gateways (e.g. 123, XLX123, XRF587, REF001, ZL2VH)...",
            help: current.map { [$0.country, $0.comment].filter { !$0.isEmpty }.joined(separator: " — ") } ?? "",
            rows: { query in
                reflectorMatches(model.reflectors, query).map {
                    PickRow(id: $0.name, title: $0.name, trailing: $0.country, subtitle: $0.comment)
                }
            },
            currentID: name,
            footer: { query, count in
                query.isEmpty ? model.reflectorStatus : "\(count) of \(model.reflectors.count) reflectors"
            },
            onPick: { model.pickReflector($0.id) })
    }
}

// The YSF reflector box: search by name, number or description, as the
// Linux YSF tab's completer does (e.g. America, 03073, Parrot).
struct YsfReflectorPicker: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let name = model.settings.ysfReflector
        let all = model.ysf.reflectors
        SearchPicker(
            selection: name,
            placeholder: "Select reflector...",
            searchPrompt: "Search YSF reflectors (e.g. America, 03073, Parrot)...",
            help: model.ysf.reflector(named: name).map { "\($0.description) (\($0.number))" } ?? "",
            rows: { query in
                ysfMatches(all, query).map {
                    PickRow(id: $0.name, title: $0.name, trailing: $0.number, subtitle: $0.description)
                }
            },
            currentID: name,
            footer: { query, count in query.isEmpty ? model.ysf.status : "\(count) of \(all.count) reflectors" },
            onPick: { model.settings.ysfReflector = $0.id })
    }
}

func ysfMatches(_ reflectors: [YsfReflector], _ search: String) -> [YsfReflector] {
    let query = search.trimmingCharacters(in: .whitespaces)
    guard !query.isEmpty else { return reflectors }
    return reflectors.filter {
        $0.name.localizedCaseInsensitiveContains(query) || $0.number.contains(query)
            || $0.description.localizedCaseInsensitiveContains(query)
    }
}

// The talkgroup box: search the BrandMeister directory by number or name,
// or type any number and press Return (a talkgroup needn't be listed, and
// a private call's target is a DMR ID).
struct TalkgroupPicker: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        let settings = model.settings
        let priv = settings.dmrPrivateCall
        SearchPicker(
            selection: model.talkgroupText(settings.dmrTalkgroup, privateCall: priv),
            placeholder: priv ? "Target DMR ID..." : "Select talkgroup...",
            searchPrompt: priv ? "Target DMR ID, e.g. 9990 (BrandMeister Parrot echo test)"
                               : "Talkgroup, e.g. 91 (World-wide) or a number/name to search...",
            rows: { query in priv ? [] : talkgroupMatches(model.dmr.talkgroups, query).map {
                PickRow(id: String($0.id), title: $0.text)
            } },
            currentID: priv ? nil : String(settings.dmrTalkgroup),
            footer: { query, count in
                if priv { return "Type the DMR ID and press Return." }
                return query.isEmpty ? "\(model.dmr.talkgroups.count) talkgroups — or type any number and press Return"
                                     : "\(count) of \(model.dmr.talkgroups.count) talkgroups"
            },
            onPick: { row in model.pickTalkgroup(Int(row.id) ?? 0, privateCall: priv) },
            submitText: { query in
                // A plain number is taken as typed, listed or not.
                let digits = query.trimmingCharacters(in: .whitespaces)
                guard !digits.isEmpty, digits.allSatisfy(\.isNumber), let id = Int(digits), id > 0,
                      id <= 16_777_215 else { return false }
                model.pickTalkgroup(id, privateCall: priv)
                return true
            })
    }
}

// Digits match talkgroup numbers by prefix ("530" finds 5300-5309...),
// anything else the name ("zealand").
func talkgroupMatches(_ talkgroups: [Talkgroup], _ search: String) -> [Talkgroup] {
    let query = search.trimmingCharacters(in: .whitespaces)
    guard !query.isEmpty else { return talkgroups }
    if query.allSatisfy(\.isNumber) { return talkgroups.filter { String($0.id).hasPrefix(query) } }
    return talkgroups.filter { $0.name.localizedCaseInsensitiveContains(query) }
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
                    .frame(minWidth: 380, maxWidth: .infinity, maxHeight: .infinity)
                LastHeardPane()
                    .frame(minWidth: 260, maxWidth: 520)
            }
            .frame(maxHeight: .infinity)
            Banners()
            pttButton
            LevelsStrip()
        }
        .padding(16)
        .frame(minWidth: 720, minHeight: 560)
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

    private var mode: AppSettings.Mode { model.settings.mode }
    private var receiving: Bool { model.receivingID != nil }

    var body: some View {
        let transmitting = model.transmitting || model.ptt
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Lamp(label: "RX", on: receiving, color: .green)
                Spacer()
                Text(modeTitle).font(.system(size: 22, weight: .bold)).foregroundStyle(accent)
                Spacer()
                Lamp(label: "TX", on: transmitting, color: .orange)
            }
            .padding(.bottom, 12)
            line

            switch mode {
            case .dstar: dstarFields
            case .dmr: dmrFields
            case .ysf: ysfFields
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

    // DMR: the network, what's subscribed, and the latest call -- the
    // callsign from the DMR ID list, its DMR ID, and where it went.
    @ViewBuilder private var dmrFields: some View {
        let call = model.lastDmrCall
        HStack(alignment: .firstTextBaseline, spacing: 12) {
            fieldLabel("Network:")
            Text(model.dmrNetwork.name).font(.system(size: 20, weight: .semibold))
            if model.linkState == .connected {
                Text(model.linkedServer).font(.system(size: 14)).foregroundStyle(.secondary).lineLimit(1)
            }
        }
        .padding(.top, 12)
        HStack(alignment: .firstTextBaseline, spacing: 12) {
            fieldLabel(model.scanning ? "Scanning:" : "Talkgroup:")
            Text(model.scanning ? model.scanSubscribed.map(String.init).joined(separator: ", ") : dmrTarget)
                .font(.system(size: 24, weight: .semibold))
                .foregroundStyle(model.linkState == .connected ? .primary : .secondary)
                .lineLimit(1).minimumScaleFactor(0.6)
        }
        .padding(.vertical, 12)
        line

        HStack(alignment: .firstTextBaseline, spacing: 12) {
            fieldLabel("From:")
            Text(call.map { model.dmr.callsign($0.srcId) ?? String($0.srcId) } ?? "—")
                .font(.system(size: 52, weight: .bold, design: .monospaced))
                .foregroundStyle(receiving ? talking : .primary)
                .lineLimit(1).minimumScaleFactor(0.5)
                .textSelection(.enabled)
        }
        .padding(.top, 10)
        Text(call.map { "\(Self.time.string(from: $0.start))  •  DMR" } ?? " ")
            .font(.system(size: 17, weight: .medium).monospacedDigit())
            .foregroundStyle(.secondary)
            .padding(.bottom, 12)

        Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 8) {
            GridRow {
                fieldLabel("DMR ID:"); value(call.map { String($0.srcId) } ?? "—")
            }
            GridRow {
                fieldLabel("To:")
                Text(call.map { model.dmr.talkgroupText($0.dstId) } ?? "—")
                    .font(.system(size: 17, weight: .medium)).textSelection(.enabled)
            }
        }
    }

    private var modeTitle: String {
        switch mode {
        case .dstar: "D-STAR"
        case .dmr: "DMR"
        case .ysf: "YSF"
        }
    }

    // YSF: the reflector, then the latest stream (the Linux "Last
    // received" box: Callsign, To, Via, Mode, DG-ID).
    @ViewBuilder private var ysfFields: some View {
        let stream = model.lastYsfStream
        HStack(alignment: .firstTextBaseline, spacing: 12) {
            fieldLabel("Reflector:")
            Text(ysfLinkText).font(.system(size: 24, weight: .semibold, design: .monospaced))
                .foregroundStyle(model.linkState == .connected ? .primary : .secondary)
                .lineLimit(1).minimumScaleFactor(0.6)
        }
        .padding(.vertical, 12)
        line

        HStack(alignment: .firstTextBaseline, spacing: 12) {
            fieldLabel("From:")
            Text(stream?.callsign ?? "—")
                .font(.system(size: 52, weight: .bold, design: .monospaced))
                .foregroundStyle(receiving ? talking : .primary)
                .lineLimit(1).minimumScaleFactor(0.5)
                .textSelection(.enabled)
        }
        .padding(.top, 10)
        Text(stream.map { "\(Self.time.string(from: $0.start))  •  YSF" } ?? " ")
            .font(.system(size: 17, weight: .medium).monospacedDigit())
            .foregroundStyle(.secondary)
            .padding(.bottom, 12)

        Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 8) {
            GridRow {
                fieldLabel("To:"); value(stream.map { $0.destination.isEmpty ? "—" : $0.destination } ?? "—")
                fieldLabel("Mode:"); value(stream?.modeText ?? "—")
            }
            GridRow {
                fieldLabel("Via:"); value(stream.map { $0.via.isEmpty ? "—" : $0.via } ?? "—")
                fieldLabel("DG-ID:"); value(stream?.dgIdText ?? "—")
            }
        }
    }

    private var ysfLinkText: String {
        let name = model.linkState == .connected ? model.linkedReflector : model.settings.ysfReflector
        guard !name.isEmpty else { return "—" }
        return model.ysf.reflector(named: name).map { "\(name)  (\($0.number))" } ?? name
    }

    // The subscription while connected, otherwise the talkgroup box.
    private var dmrTarget: String {
        if model.linkState == .connected { return model.subscriptionText }
        let s = model.settings
        return s.dmrTalkgroup == 0 ? "—" : model.talkgroupText(s.dmrTalkgroup, privateCall: s.dmrPrivateCall)
    }

    @ViewBuilder private var dstarFields: some View {
        let h = model.header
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
    }

    private var line: some View { Rectangle().fill(Color.primary.opacity(0.12)).frame(height: 1) }

    private var linkText: String {
        let s = model.settings
        let (name, module) = model.linkState == .connected ? (model.linkedReflector, model.linkedModule)
                                                           : (s.reflector, s.module)
        if name.isEmpty { return "—" }
        if module.isEmpty { return name }
        return module == "*" ? "\(name)  all modules" : "\(name)  module \(module)"
    }

    private var headerTimeText: String {
        guard let time = model.headerTime else { return " " }
        return "\(Self.time.string(from: time))  •  D-STAR"
    }

    private func fieldLabel(_ text: String) -> some View {
        Text(text).font(.system(size: 15, weight: .medium)).foregroundStyle(accent.opacity(0.85))
            .lineLimit(1).fixedSize()
            .gridColumnAlignment(.trailing)
    }

    private func value(_ text: String) -> some View {
        Text(text).font(.system(size: 17, weight: .medium, design: .monospaced)).textSelection(.enabled)
            .frame(minWidth: 80, alignment: .leading)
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
    @Environment(AppModel.self) private var model

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Last Heard").font(.headline).padding(.horizontal, 4)
            Group {
                switch model.settings.mode {
                case .dstar: LastHeardTable()
                case .dmr: DmrLastHeardTable()
                case .ysf: YsfLastHeardTable()
                }
            }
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

// The Linux DMR columns: Time, Callsign ("ZL2MIM (5300123)"), Talkgroup.
// Double-click a call to reply on its talkgroup (leaving Scan if on).
struct DmrLastHeardTable: View {
    @Environment(AppModel.self) private var model
    @State private var selection: DmrHeardEntry.ID?

    private static let time: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f
    }()

    var body: some View {
        Table(model.dmrHeard, selection: $selection) {
            TableColumn("Time") { Text(Self.time.string(from: $0.start)).monospacedDigit() }
                .width(min: 60, ideal: 70)
            TableColumn("Callsign") { Text(model.dmr.callsignText($0.srcId)) }
            TableColumn("Talkgroup") { Text(model.dmr.talkgroupText($0.dstId)) }
        }
        .contextMenu(forSelectionType: DmrHeardEntry.ID.self) { ids in
            if let id = ids.first, let entry = model.dmrHeard.first(where: { $0.id == id }) {
                Button("Reply on \(model.dmr.talkgroupText(entry.dstId))") { model.replyOn(entry) }
            }
        } primaryAction: { ids in
            if let id = ids.first, let entry = model.dmrHeard.first(where: { $0.id == id }) { model.replyOn(entry) }
        }
        .help("Double-click a call to reply on its talkgroup")
        .frame(minHeight: 140)
    }
}

// The Linux YSF columns: Time, Callsign, Via, DG-ID, Mode.
struct YsfLastHeardTable: View {
    @Environment(AppModel.self) private var model

    private static let time: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f
    }()

    var body: some View {
        // Five columns in a narrow pane: fixed widths for the short ones,
        // and Mode takes what's left.
        Table(model.ysfHeard) {
            TableColumn("Time") { Text(Self.time.string(from: $0.start)).monospacedDigit() }
                .width(64)
            TableColumn("Callsign") { Text($0.callsign).font(.body.monospaced()) }
                .width(min: 60, ideal: 80, max: 120)
            TableColumn("Via") { Text($0.via).font(.body.monospaced()) }
                .width(min: 60, ideal: 80, max: 120)
            TableColumn("DG-ID") { Text($0.dgIdText).monospacedDigit() }
                .width(44)
            TableColumn("Mode") { Text($0.modeText) }
                .width(min: 40)
        }
        .frame(minHeight: 140)
    }
}
