// dv3k-listen: the first macOS milestone. Links to a DExtra reflector
// through the shared C++ core and plays what it hears through Core Audio,
// decoded by the ThumbDV -- no GUI yet.
//
// Usage: dv3k-listen [--output <device>] [--record <file.wav>]
//                    <thumbdv> <host> <module> <callsign> [my-module]
//        dv3k-listen --list-devices
//   e.g. dv3k-listen --output "Multi-Output Device" --record test.wav \
//            /dev/cu.usbserial-D30G0J77 xlx.example.org C N0CALL B

import AVFoundation
import DV3KCore
import Foundation

// Holds the C++ session for both threads that use it. Only readAudio() is
// called from Core Audio's render thread; DV3KSession makes that safe with
// its lock-free ring buffer. Everything else runs on the main thread.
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
    usage: dv3k-listen [--output <device>] [--record <file.wav>] <thumbdv> <host> <module> <callsign> [my-module]
           dv3k-listen --list-devices

    """

func fail(_ message: String) -> Never {
    FileHandle.standardError.write((message + "\n").data(using: .utf8)!)
    exit(2)
}

var outputName: String?
var recordPath: String?
var positional: [String] = []
var argIter = CommandLine.arguments.dropFirst().makeIterator()
while let arg = argIter.next() {
    switch arg {
    case "--list-devices":
        let defaultName = AudioDevices.defaultOutputName()
        for device in AudioDevices.outputs() {
            print(device.name + (device.name == defaultName ? "  (default)" : ""))
        }
        exit(0)
    case "--output":
        guard let value = argIter.next() else { fail(usage) }
        outputName = value
    case "--record":
        guard let value = argIter.next() else { fail(usage) }
        recordPath = value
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

var outputDevice: OutputDevice?
if let outputName {
    let outputs = AudioDevices.outputs()
    guard let match = outputs.first(where: { $0.name == outputName }) else {
        fail("no output device named \"\(outputName)\" -- available: " + outputs.map(\.name).joined(separator: ", "))
    }
    outputDevice = match
}

let listener = Listener()

var error = String(listener.session.openThumbDV(std.string(device)))
if !error.isEmpty { log(error); exit(1) }

// Core Audio pulls 8 kHz mono float samples straight from the session's
// ring buffer; the engine resamples to the output device's rate.
let engine = AVAudioEngine()
if let outputDevice {
    guard let unit = engine.outputNode.audioUnit, AudioDevices.use(outputDevice, on: unit) else {
        log("Cannot switch audio output to \(outputDevice.name)")
        exit(1)
    }
}
let format = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 8000, channels: 1, interleaved: false)!
let source = makeSourceNode(for: listener, format: format)
engine.attach(source)
engine.connect(source, to: engine.mainMixerNode, format: format)
do {
    try engine.start()
} catch {
    log("Cannot start audio output: \(error)")
    exit(1)
}
log("Playing through " + (outputDevice?.name ?? AudioDevices.defaultOutputName() ?? "the default output"))

if let recordPath {
    error = String(listener.session.startRecording(std.string(recordPath)))
    if !error.isEmpty { log(error); exit(1) }
    log("Recording to \(recordPath)")
}

error = String(listener.session.connectDExtra(std.string(host), module, std.string(callsign), myModule))
if !error.isEmpty { log(error); listener.session.stop(); exit(1) }

// Ctrl-C unlinks cleanly instead of leaving the reflector to time us out.
signal(SIGINT, SIG_IGN)
let sigint = DispatchSource.makeSignalSource(signal: SIGINT, queue: .main)
sigint.setEventHandler {
    log("Unlinking")
    engine.stop()
    listener.session.stop()
    exit(0)
}
sigint.resume()

var lastTimingLog = Date()
let timer = DispatchSource.makeTimerSource(queue: .main)
timer.schedule(deadline: .now(), repeating: .milliseconds(100))
timer.setEventHandler {
    while true {
        let line = String(listener.session.nextEvent())
        if line.isEmpty { break }
        log(line)
    }
    let ms = listener.session.decodeRoundTripMs()
    if ms > 0, Date().timeIntervalSince(lastTimingLog) >= 10 {
        log(String(format: "thumbdv: decode round trip %.1f ms", ms))
        lastTimingLog = Date()
    }
}
timer.resume()

log("Listening -- Ctrl-C to unlink")
// Keeps the real main thread serving the main queue (dispatchMain() would
// park it and hand the queue to a worker thread).
RunLoop.main.run()
