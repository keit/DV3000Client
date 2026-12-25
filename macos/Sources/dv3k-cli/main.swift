// dv3k-cli: a terminal D-Star client for macOS on the shared C++ core.
// Links to a DExtra reflector, plays what it hears through Core Audio
// (decoded by the ThumbDV) and transmits from the microphone while PTT is
// on -- Return toggles it. The step before the SwiftUI app.
//
// Usage: dv3k-cli [options] <thumbdv> <host> <module> <callsign> [my-module]
//        dv3k-cli --list-devices
//   e.g. dv3k-cli --output "Multi-Output Device" --input "Scarlett 2i2 4th Gen" \
//            /dev/cu.usbserial-D30G0J77 xlx.example.org C N0CALL B

import DV3KAudio
import DV3KCore
import Foundation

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

let listener = SessionBox()

var error = String(listener.session.openThumbDV(std.string(device), false))
if !error.isEmpty { log(error); exit(1) }

let audio = SessionAudio(box: listener)
do {
    log("Playing through " + (try audio.startPlayback(device: outputDevice)))
    if !listenOnly {
        log("Transmitting from " + (try audio.startCapture(device: inputDevice, channel: inputChannel)))
    }
} catch {
    log("\(error)")
    exit(1)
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
    audio.stop()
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
        let event = listener.session.nextEvent()
        if event.kind == 0 { break }
        log(String(event.text))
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
