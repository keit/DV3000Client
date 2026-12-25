import Combine
import DV3KAudio
import DV3KCore
import SwiftUI

// The Linux Settings dialog's General and Devices tabs, as macOS Settings
// panes. Changes are saved as they're made (the macOS convention, where
// Linux has OK/Cancel) and apply at the next Connect.
struct SettingsView: View {
    var body: some View {
        TabView {
            GeneralSettings()
                .tabItem { Label("General", systemImage: "person.crop.circle") }
            DevicesSettings()
                .tabItem { Label("Devices", systemImage: "hifispeaker.and.homepod") }
        }
        .frame(width: 520)
    }
}

struct GeneralSettings: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        @Bindable var settings = model.settings
        Form {
            TextField("Callsign:", text: limited($settings.callsign, 7, uppercase: true))

            Section("D-Star") {
                TextField("Suffix:", text: limited($settings.suffix, 4, uppercase: true))
                    .help("MYCALL2: a separate 4-character header field, e.g. a device or purpose suffix")
                Picker("Module suffix:", selection: $settings.moduleSuffix) {
                    ForEach(AppModel.modules, id: \.self) { Text($0).tag($0) }
                }
                .help("""
                    Which of your D-Star terminals this app is, e.g. P for ZL2MIM P. Use a letter your \
                    radios and hotspots don't: REF reflectors and DPlus gateways allow one login per \
                    name. For DPlus it must be one of your registered terminals, or you can listen but \
                    not transmit.
                    """)
                TextField("TX message:", text: limited($settings.txMessage, 20, asciiOnly: true),
                          prompt: Text("optional, up to 20 characters"))
                    .help("""
                        Sent with every D-Star transmission, like a radio's TX message: shown on \
                        other stations' radios and on reflector and repeater dashboards.
                        """)
            }

            // The Linux Settings' DMR box, BrandMeister page.
            Section("DMR") {
                TextField("DMR ID:", text: Binding(
                    get: { settings.dmrId > 0 ? String(settings.dmrId) : "" },
                    set: { settings.dmrId = Int(String($0.filter(\.isNumber).prefix(8))) ?? 0 }),
                    prompt: Text("e.g. your radioid.net-registered ID"))
                Picker("DMR network:", selection: $settings.dmrNetwork) {
                    ForEach(AppSettings.DmrNetwork.allCases, id: \.self) { Text($0.name).tag($0) }
                }
                .disabled(model.linkState != .idle)
                .help("Each network has its own server and password; set up both and pick one in the DMR mode")
                switch settings.dmrNetwork {
                case .brandmeister:
                    HStack {
                        TextField("BrandMeister server:", text: $settings.bmServer,
                                  prompt: Text("pick a master, or type a hostname"))
                        Menu {
                            ForEach(model.dmr.masters, id: \.self) { master in
                                Button(master.label) { settings.bmServer = master.host }
                            }
                        } label: {
                            Text(masterLabel(settings.bmServer))
                        }
                        .fixedSize()
                        .disabled(model.dmr.masters.isEmpty)
                        .help("BrandMeister's masters, by country")
                    }
                    SecureField("Hotspot Security password:", text: $settings.bmPassword)
                        .help("The \"Hotspot Security\" password you set in BrandMeister SelfCare -- not your account password.")
                case .tgif:
                    TextField("TGIF server:", text: $settings.tgifServer)
                    SecureField("Hotspot Security Key:", text: $settings.tgifPassword)
                        .help("The Hotspot Security Key (16 digits) generated on your TGIF account's security page.")
                    TextField("DMR ID suffix:", text: Binding(
                        get: { settings.dmrIdSuffix },
                        set: { settings.dmrIdSuffix = String($0.filter(\.isNumber).prefix(2)) }),
                        prompt: Text("optional, 2 digits"))
                        .help("""
                            Appended to the DMR ID above to form a 9-digit repeater ID. Needed when another hotspot \
                            or client (e.g. BlueDV) is connected under the same DMR ID at the same time -- each \
                            simultaneous connection must have a unique ID. Leave blank to use the plain DMR ID.
                            """)
                    TextField("Latitude:", value: $settings.dmrLatitude,
                              format: .number.precision(.fractionLength(0 ... 4)))
                    TextField("Longitude:", value: $settings.dmrLongitude,
                              format: .number.precision(.fractionLength(0 ... 4)))
                    TextField("Location:", text: limited($settings.dmrLocation, 20))
                    TextField("Description:", text: limited($settings.dmrDescription, 19))
                    TextField("URL:", text: $settings.dmrUrl, prompt: Text("optional, e.g. a page about your station"))
                }
            }
        }
        .formStyle(.grouped)
        .fixedSize(horizontal: false, vertical: true)
    }

    // "AU 5051" for a listed master's hostname, else "Masters".
    private func masterLabel(_ host: String) -> String {
        model.dmr.masters.first { $0.host == host }?.label ?? "Masters"
    }

    // The Linux fields' limits: max length, upper case, and plain ASCII for
    // the TX message (D-Star slow data carries nothing else).
    private func limited(_ text: Binding<String>, _ length: Int, uppercase: Bool = false,
                         asciiOnly: Bool = false) -> Binding<String> {
        Binding(get: { text.wrappedValue }, set: { value in
            var v = asciiOnly ? String(value.unicodeScalars.filter { $0.value >= 0x20 && $0.value <= 0x7E }) : value
            if uppercase { v = v.uppercased() }
            text.wrappedValue = String(v.prefix(length))
        })
    }
}

struct DevicesSettings: View {
    @Environment(AppModel.self) private var model
    @State private var inputs: [AudioDevice] = []
    @State private var outputs: [AudioDevice] = []
    @State private var ports: [String] = []

    @State private var inputTest: InputTest?
    @State private var inputLevel = -120.0
    @State private var playingTone = false
    @State private var testError: String?
    @State private var thumbdvTesting = false
    @State private var thumbdvResult = ""

    private let meterTimer = Timer.publish(every: 0.05, on: .main, in: .common).autoconnect()

    var body: some View {
        @Bindable var settings = model.settings
        Form {
            Section {
                HStack {
                    Picker("Audio input device:", selection: $settings.inputDevice) {
                        Text("System default").tag("")
                        ForEach(inputs, id: \.name) { Text($0.name).tag($0.name) }
                    }
                    .disabled(inputTest != nil)
                    Toggle(inputTest == nil ? "Test" : "Stop", isOn: Binding(
                        get: { inputTest != nil }, set: { $0 ? startInputTest() : stopInputTest() }))
                        .toggleStyle(.button)
                        .frame(width: 60)
                        .help("Shows the input's level while you speak")
                }
                Picker("Mic channel:", selection: $settings.inputChannel) {
                    ForEach(1 ... max(1, inputChannels), id: \.self) { Text("Input \($0)").tag($0) }
                }
                .disabled(inputTest != nil)
                .help("Which input of the device the microphone is on")
                LabeledContent("Input level:") { LevelMeter(db: inputLevel) }

                HStack {
                    Picker("Audio output device:", selection: $settings.outputDevice) {
                        Text("System default").tag("")
                        ForEach(outputs, id: \.name) { Text($0.name).tag($0.name) }
                    }
                    Button("Test") { playTone() }
                        .frame(width: 60)
                        .disabled(playingTone)
                        .help("Plays a one-second tone")
                }
            }

            Section {
                Picker("ThumbDV:", selection: $settings.thumbdvMode) {
                    Text("Local serial device").tag(AppSettings.ThumbDVMode.serial)
                    Text("Network (AMBEServer 3000)").tag(AppSettings.ThumbDVMode.network)
                }
                switch settings.thumbdvMode {
                case .serial:
                    Picker("Serial device:", selection: $settings.thumbdvDevice) {
                        ForEach(portChoices, id: \.self) { Text($0).tag($0) }
                    }
                case .network:
                    TextField("Host:", text: $settings.thumbdvHost,
                              prompt: Text("hostname or IP of the machine running AMBEServer"))
                    TextField("Port:", value: $settings.thumbdvPort, format: .number.grouping(.never))
                    HStack {
                        Button("Test") { testThumbDV() }
                            .disabled(thumbdvTesting)
                        Text(thumbdvResult).foregroundStyle(.orange)
                    }
                }
            }

            Text("Changes apply at the next Connect.").font(.caption).foregroundStyle(.secondary)
        }
        .formStyle(.grouped)
        .fixedSize(horizontal: false, vertical: true)
        .onAppear(perform: refresh)
        .onDisappear(perform: stopInputTest)
        .onReceive(meterTimer) { _ in
            // VU-style: instant rise, ~20 dB a second fall.
            let peak = inputTest?.peakDb() ?? -120
            inputLevel = max(peak, inputLevel - 1)
        }
        .alert("Audio test", isPresented: Binding(get: { testError != nil }, set: { if !$0 { testError = nil } })) {
            Button("OK") {}
        } message: {
            Text(testError ?? "")
        }
    }

    // The saved port stays listed even while it's unplugged.
    private var portChoices: [String] {
        let saved = model.settings.thumbdvDevice
        return ports.contains(saved) || saved.isEmpty ? ports : [saved] + ports
    }

    private func device(_ name: String, in list: [AudioDevice]) -> AudioDevice? {
        name.isEmpty ? nil : list.first { $0.name == name }
    }

    private var inputChannels: Int {
        let name = model.settings.inputDevice
        let device = name.isEmpty ? AudioDevices.defaultDevice(.input) : inputs.first { $0.name == name }
        return device.flatMap { AudioDevices.format(of: $0, .input)?.channels } ?? 1
    }

    private func startInputTest() {
        do {
            inputTest = try AudioTests.startInput(device: device(model.settings.inputDevice, in: inputs),
                                                  channel: model.settings.inputChannel)
        } catch {
            testError = "\(error)"
        }
    }

    private func stopInputTest() {
        inputTest?.stop()
        inputTest = nil
    }

    private func playTone() {
        playingTone = true
        let output = device(model.settings.outputDevice, in: outputs)
        Task {
            do {
                try await AudioTests.playTone(device: output)
            } catch {
                testError = "\(error)"
            }
            playingTone = false
        }
    }

    private func testThumbDV() {
        let target = model.settings.thumbdvTarget
        guard !target.isEmpty, model.settings.thumbdvPort >= 1 else {
            thumbdvResult = "Enter a host and port first."
            return
        }
        thumbdvTesting = true
        thumbdvResult = "Testing \(target)..."
        Task {
            let ok = await Task.detached { DV3KSession.testThumbDV(std.string(target)) }.value
            thumbdvResult = ok ? "OK: the ThumbDV at \(target) responded."
                               : "No response from \(target) (server stopped, wrong address, or firewall?)."
            thumbdvTesting = false
        }
    }

    private func refresh() {
        inputs = AudioDevices.devices(.input)
        outputs = AudioDevices.devices(.output)
        ports = AppSettings.serialPorts()
    }
}
