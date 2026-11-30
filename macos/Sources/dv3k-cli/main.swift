// dv3k-cli: a terminal D-Star client for macOS on the shared C++ core.
// Links to a DExtra reflector, plays what it hears through Core Audio
// (decoded by the ThumbDV) and transmits from the microphone while PTT is
// on -- Return toggles it. The step before the SwiftUI app.
//
// Usage: dv3k-cli [options] <thumbdv> <host> <module> <callsign> [my-module]
//        dv3k-cli --list-devices
//   e.g. dv3k-cli --output "Multi-Output Device" --input "Scarlett 2i2 4th Gen" \
//            /dev/cu.usbserial-D30G0J77 xlx.example.org C N0CALL B

import AVFoundation
import DV3KCore
import Foundation

// Holds the C++ session for every thread that uses it: readAudio() on Core
// Audio's render thread, writeCapture() on the input IOProc's, setPtt() on the
// keyboard thread -- DV3KSession makes those safe with lock-free rings and
// an atomic -- and everything else on the main thread.
final class Listener: @unchecked Sendable {
    var session = DV3KSession()
}

// Built outside the main actor: Core Audio calls the render block on its
// own real-time thread, so it must not inherit main.swift's @MainActor
// isolation.
nonisolated func makeSourceNode(for listener: Listener, format: AVAudioFormat) -> AVAudioSourceNode {
    AVAudioSourceNode(format: format) { _, _, frameCount, bufferList -> OSStatus in
        let buffers = UnsafeMutableAudioBufferListPointer(bufferList)
        let samples = buffers[0].mData!.assumingMemoryBound(to: Float.self)
        _ = listener.session.readAudio(samples, Int32(frameCount))
        return noErr
    }
}

func log(_ line: String) {
    let stamp = Date().formatted(date: .omitted, time: .standard)
    print("\(stamp)  \(line)")
    fflush(stdout)
}

let usage = """
    usage: dv3k-cli [options] <thumbdv> <host> <module> <callsign> [my-module]
           dv3k-cli --list-devices
    options:
      --output <device>     play through this output device (default: system default)
      --input <device>      transmit from this input device (default: system default)
      --input-channel <n>   which input channel carries the mic, from 1 (default 1)
      --message <text>      D-Star TX message, up to 20 characters
      --record <file.wav>   also record what's received
      --listen-only         don't open the microphone

    """

func fail(_ message: String) -> Never {
    FileHandle.standardError.write((message + "\n").data(using: .utf8)!)
    exit(2)
}

func listDevices() -> Never {
    for (title, direction) in [("Output devices:", AudioDevices.Direction.output), ("Input devices:", .input)] {
        print(title)
        let defaultName = AudioDevices.defaultName(direction)
        for device in AudioDevices.devices(direction) {
            print("  " + device.name + (device.name == defaultName ? "  (default)" : ""))
        }
    }
    exit(0)
}

func findDevice(_ name: String, _ direction: AudioDevices.Direction) -> AudioDevice {
    let devices = AudioDevices.devices(direction)
    guard let match = devices.first(where: { $0.name == name }) else {
        fail("no \(direction) device named \"\(name)\" -- available: " + devices.map(\.name).joined(separator: ", "))
    }
    return match
}

var outputName: String?
var inputName: String?
var inputChannel = 1
var txMessage = ""
var recordPath: String?
var listenOnly = false
var positional: [String] = []
var argIter = CommandLine.arguments.dropFirst().makeIterator()
@MainActor func value(for option: String) -> String {
    guard let value = argIter.next() else { fail("\(option) needs a value\n" + usage) }
    return value
}
while let arg = argIter.next() {
    switch arg {
    case "--list-devices": listDevices()
    case "--output": outputName = value(for: arg)
    case "--input": inputName = value(for: arg)
    case "--input-channel":
        guard let n = Int(value(for: arg)), n >= 1 else { fail("--input-channel takes a number from 1") }
        inputChannel = n
    case "--message": txMessage = String(value(for: arg).prefix(20))
    case "--record": recordPath = value(for: arg)
    case "--listen-only": listenOnly = true
    default:
        if arg.hasPrefix("--") { fail("unknown option \(arg)\n" + usage) }
        positional.append(arg)
    }
}
guard positional.count >= 4, positional[2].count == 1, positional[3].count >= 3 else { fail(usage) }
let device = positional[0], host = positional[1]
let module = CChar(positional[2].uppercased().utf8.first!)
let callsign = positional[3].uppercased()
let myModule = CChar((positional.count > 4 ? positional[4] : "B").uppercased().utf8.first!)
let outputDevice = outputName.map { findDevice($0, .output) }
let inputDevice = inputName.map { findDevice($0, .input) }

let listener = Listener()

var error = String(listener.session.openThumbDV(std.string(device)))
if !error.isEmpty { log(error); exit(1) }

// Playback: Core Audio pulls 8 kHz mono float samples straight from the
// session's ring buffer; the engine resamples to the device's rate.
let playbackEngine = AVAudioEngine()
if let outputDevice {
    guard let unit = playbackEngine.outputNode.audioUnit, AudioDevices.use(outputDevice, on: unit) else {
        log("Cannot switch audio output to \(outputDevice.name)")
        exit(1)
    }
}
let playbackFormat = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 8000, channels: 1, interleaved: false)!
let source = makeSourceNode(for: listener, format: playbackFormat)
playbackEngine.attach(source)
playbackEngine.connect(source, to: playbackEngine.mainMixerNode, format: playbackFormat)
do {
    try playbackEngine.start()
} catch {
    log("Cannot start audio output: \(error)")
    exit(1)
}
log("Playing through " + (outputDevice?.name ?? AudioDevices.defaultName(.output) ?? "the default output"))

// Capture reads the input device directly (see DeviceCapture), so input and
// output can be different devices.
var capture: DeviceCapture?
if !listenOnly {
    guard let device = inputDevice ?? AudioDevices.defaultDevice(.input) else {
        log("No audio input device")
        exit(1)
    }
    guard let started = DeviceCapture(device: device, channel: inputChannel - 1, listener: listener) else {
        let format = AudioDevices.format(of: device, .input)
        log("Cannot capture channel \(inputChannel) of \(device.name) (\(format?.channels ?? 0) channels)")
        exit(1)
    }
    let status = started.start()
    if status != noErr {
        log("Cannot start audio input (\(status)) -- check Microphone access for this terminal app in System Settings > Privacy & Security")
        exit(1)
    }
    capture = started
    log("Transmitting from \(device.name), channel \(inputChannel) of \(started.format.channels) at \(Int(started.format.sampleRate)) Hz")
}

if let recordPath {
    error = String(listener.session.startRecording(std.string(recordPath)))
    if !error.isEmpty { log(error); exit(1) }
    log("Recording to \(recordPath)")
}

listener.session.setTxMessage(std.string(txMessage))
error = String(listener.session.connectDExtra(std.string(host), module, std.string(callsign), myModule))
if !error.isEmpty { log(error); listener.session.stop(); exit(1) }

@MainActor func shutdown() -> Never {
    log("Unlinking")
    listener.session.setPtt(false)
    capture?.stop()
    playbackEngine.stop()
    listener.session.stop() // ends a transmission in progress first
    exit(0)
}

// Ctrl-C unlinks cleanly instead of leaving the reflector to time us out.
signal(SIGINT, SIG_IGN)
let sigint = DispatchSource.makeSignalSource(signal: SIGINT, queue: .main)
sigint.setEventHandler { shutdown() }
sigint.resume()

// Return toggles PTT. If stdin closes, PTT goes off for good.
if !listenOnly {
    Thread.detachNewThread {
        while readLine() != nil {
            listener.session.setPtt(!listener.session.ptt())
        }
        listener.session.setPtt(false)
    }
}

var lastTimingLog = Date()
let timer = DispatchSource.makeTimerSource(queue: .main)
timer.schedule(deadline: .now(), repeating: .milliseconds(100))
timer.setEventHandler {
    while true {
        let line = String(listener.session.nextEvent())
        if line.isEmpty { break }
        log(line)
    }
    let decode = listener.session.decodeRoundTripMs(), encode = listener.session.encodeRoundTripMs()
    if decode > 0 || encode > 0, Date().timeIntervalSince(lastTimingLog) >= 10 {
        log(String(format: "thumbdv: round trip encode %.1f ms, decode %.1f ms", encode, decode))
        lastTimingLog = Date()
    }
}
timer.resume()

log(listenOnly ? "Listening -- Ctrl-C to unlink" : "Listening -- Return toggles PTT, Ctrl-C to unlink")
// Keeps the real main thread serving the main queue (dispatchMain() would
// park it and hand the queue to a worker thread).
RunLoop.main.run()
