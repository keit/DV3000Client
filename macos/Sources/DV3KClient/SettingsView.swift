import DV3KAudio
import SwiftUI

struct SettingsView: View {
    @Environment(AppModel.self) private var model
    @State private var inputs: [AudioDevice] = []
    @State private var outputs: [AudioDevice] = []
    @State private var ports: [String] = []

    var body: some View {
        @Bindable var settings = model.settings
        Form {
            Section("Station") {
                TextField("Callsign", text: $settings.callsign)
                Picker("Terminal letter", selection: $settings.moduleSuffix) {
                    ForEach(AppModel.modules, id: \.self) { Text($0).tag($0) }
                }
                .help("The letter after your callsign in MY and the DExtra login, e.g. ZL2MIM C")
                TextField("TX message", text: Binding(
                    get: { settings.txMessage },
                    set: { settings.txMessage = String($0.prefix(20)) }))
                    .help("Up to 20 characters, shown on other radios and dashboards")
            }

            Section("ThumbDV") {
                Picker("Serial port", selection: $settings.thumbdv) {
                    ForEach(portChoices, id: \.self) { Text($0).tag($0) }
                }
                TextField("Or AMBEServer host:port", text: $settings.thumbdv)
            }

            Section("Audio") {
                Picker("Output", selection: $settings.outputDevice) {
                    Text("System default").tag("")
                    ForEach(outputs, id: \.name) { Text($0.name).tag($0.name) }
                }
                Picker("Microphone", selection: $settings.inputDevice) {
                    Text("System default").tag("")
                    ForEach(inputs, id: \.name) { Text($0.name).tag($0.name) }
                }
                Picker("Mic channel", selection: $settings.inputChannel) {
                    ForEach(1 ... max(1, inputChannels), id: \.self) { Text("Input \($0)").tag($0) }
                }
                Text("Changes apply at the next Connect.").font(.caption).foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
        .frame(width: 460)
        .fixedSize(horizontal: false, vertical: true)
        .onAppear(perform: refresh)
    }

    // The saved port stays listed even while it's unplugged.
    private var portChoices: [String] {
        let saved = model.settings.thumbdv
        return ports.contains(saved) || saved.isEmpty ? ports : [saved] + ports
    }

    private var inputChannels: Int {
        let name = model.settings.inputDevice
        let device = name.isEmpty ? AudioDevices.defaultDevice(.input) : inputs.first { $0.name == name }
        return device.flatMap { AudioDevices.format(of: $0, .input)?.channels } ?? 1
    }

    private func refresh() {
        inputs = AudioDevices.devices(.input)
        outputs = AudioDevices.devices(.output)
        ports = AppSettings.serialPorts()
    }
}
