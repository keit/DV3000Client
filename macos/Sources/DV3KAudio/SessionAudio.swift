import AVFoundation
import DV3KCore

// Holds the C++ session for every thread that uses it: readAudio() on Core
// Audio's render thread, writeCapture() on the input IOProc's, setPtt() on
// whichever thread the front end presses it from -- DV3KSession makes those
// safe with lock-free rings and an atomic -- and everything else on the
// main thread.
public final class SessionBox: @unchecked Sendable {
    public var session = DV3KSession()
    public init() {}
}

public struct AudioError: Error, CustomStringConvertible {
    public let description: String
}

// A session's sound: received audio out through an AVAudioEngine, mic audio
// in through DeviceCapture (not the engine's input node -- see there), so
// input and output can be different devices.
@MainActor
public final class SessionAudio {
    private let box: SessionBox
    private var engine: AVAudioEngine?
    private var capture: DeviceCapture?

    public init(box: SessionBox) {
        self.box = box
    }

    // Plays through device, or the system default. Returns the device's name.
    @discardableResult
    public func startPlayback(device: AudioDevice?) throws -> String {
        let engine = AVAudioEngine()
        if let device {
            guard let unit = engine.outputNode.audioUnit, AudioDevices.use(device, on: unit) else {
                throw AudioError(description: "Cannot switch audio output to \(device.name)")
            }
        }
        // Core Audio pulls 8 kHz mono float straight from the session's ring
        // buffer; the engine resamples to the device's rate.
        let format = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 8000, channels: 1, interleaved: false)!
        let source = Self.makeSourceNode(for: box, format: format)
        engine.attach(source)
        engine.connect(source, to: engine.mainMixerNode, format: format)
        do {
            try engine.start()
        } catch {
            throw AudioError(description: "Cannot start audio output: \(error.localizedDescription)")
        }
        self.engine = engine
        return device?.name ?? AudioDevices.defaultName(.output) ?? "the default output"
    }

    // Captures channel (from 1) of device, or the system default input.
    // Returns a description such as "Scarlett 2i2 4th Gen, channel 2 of 4 at
    // 44100 Hz". The first start asks for Microphone access.
    @discardableResult
    public func startCapture(device: AudioDevice?, channel: Int) throws -> String {
        guard let device = device ?? AudioDevices.defaultDevice(.input) else {
            throw AudioError(description: "No audio input device")
        }
        guard let capture = DeviceCapture(device: device, channel: channel - 1, box: box) else {
            let channels = AudioDevices.format(of: device, .input)?.channels ?? 0
            throw AudioError(description: "Cannot capture channel \(channel) of \(device.name) (\(channels) channels)")
        }
        let status = capture.start()
        guard status == noErr else {
            throw AudioError(description: "Cannot start audio input (\(status)) -- check Microphone access in System Settings > Privacy & Security")
        }
        self.capture = capture
        return "\(device.name), channel \(channel) of \(capture.format.channels) at \(Int(capture.format.sampleRate)) Hz"
    }

    public func stop() {
        capture?.stop()
        capture = nil
        engine?.stop()
        engine = nil
    }

    // Built outside the main actor: Core Audio calls the render block on its
    // own real-time thread, so it must not inherit this class's isolation.
    nonisolated private static func makeSourceNode(for box: SessionBox, format: AVAudioFormat) -> AVAudioSourceNode {
        AVAudioSourceNode(format: format) { _, _, frameCount, bufferList -> OSStatus in
            let buffers = UnsafeMutableAudioBufferListPointer(bufferList)
            let samples = buffers[0].mData!.assumingMemoryBound(to: Float.self)
            _ = box.session.readAudio(samples, Int32(frameCount))
            return noErr
        }
    }
}

// Settings' audio Test buttons, as on Linux.
@MainActor
public enum AudioTests {
    // Captures channel (from 1) of device, or the default input, until the
    // returned test is stopped; its peakDb() feeds the Settings meter. The
    // first start asks for Microphone access.
    public static func startInput(device: AudioDevice?, channel: Int) throws -> InputTest {
        let test = InputTest()
        let audio = SessionAudio(box: test.box)
        try audio.startCapture(device: device, channel: channel)
        test.audio = audio
        return test
    }

    // One second of a 440 Hz sine wave through device, or the default
    // output -- enough to confirm the right output was picked. Same tone as
    // the Linux app's (amplitude 8000 of 32767).
    public static func playTone(device: AudioDevice?) async throws {
        let engine = AVAudioEngine()
        if let device {
            guard let unit = engine.outputNode.audioUnit, AudioDevices.use(device, on: unit) else {
                throw AudioError(description: "Cannot switch audio output to \(device.name)")
            }
        }
        let format = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 8000, channels: 1, interleaved: false)!
        let source = makeToneNode(format: format)
        engine.attach(source)
        engine.connect(source, to: engine.mainMixerNode, format: format)
        do {
            try engine.start()
        } catch {
            throw AudioError(description: "Cannot start audio output: \(error.localizedDescription)")
        }
        try? await Task.sleep(for: .seconds(1))
        engine.stop()
    }

    nonisolated private static func makeToneNode(format: AVAudioFormat) -> AVAudioSourceNode {
        let step = 2 * Double.pi * 440 / 8000
        nonisolated(unsafe) var phase = 0.0 // render thread only
        return AVAudioSourceNode(format: format) { _, _, frameCount, bufferList -> OSStatus in
            let samples = UnsafeMutableAudioBufferListPointer(bufferList)[0].mData!.assumingMemoryBound(to: Float.self)
            for i in 0 ..< Int(frameCount) {
                samples[i] = Float(8000.0 / 32768.0 * sin(phase))
                phase += step
                if phase >= 2 * Double.pi { phase -= 2 * Double.pi }
            }
            return noErr
        }
    }
}

@MainActor
public final class InputTest {
    let box = SessionBox()
    var audio: SessionAudio?

    // Peak of the latest batch, dBFS (-120 for silence), before any volume.
    public func peakDb() -> Double { box.session.micPeakDb() }

    public func stop() {
        audio?.stop()
        audio = nil
    }
}
