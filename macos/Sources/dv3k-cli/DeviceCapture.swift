import AVFoundation
import CoreAudio
import DV3KCore

// Records one channel of an input device straight through a Core Audio
// IOProc and hands it to the session as 8 kHz 16-bit mono.
//
// Not AVAudioEngine's input node: pointed at anything but the default input,
// that node keeps the default device's format (the iMac's 1-channel mic) and
// refuses the real one, so a mic on a Scarlett's input 2 was unreachable. An
// IOProc sees every channel the device has, as Float32 at the device's rate.
final class DeviceCapture: @unchecked Sendable {
    let device: AudioDevice
    let channel: Int // from 0
    let format: AudioDevices.Format // the device's: all channels, its rate
    private let listener: Listener
    private let mono: AVAudioPCMBuffer
    private let output: AVAudioPCMBuffer
    private let converter: AVAudioConverter
    private var procID: AudioDeviceIOProcID?

    init?(device: AudioDevice, channel: Int, listener: Listener) {
        guard let format = AudioDevices.format(of: device, .input), channel < format.channels,
              let monoFormat = AVAudioFormat(standardFormatWithSampleRate: format.sampleRate, channels: 1),
              let outFormat = AVAudioFormat(commonFormat: .pcmFormatInt16, sampleRate: 8000, channels: 1, interleaved: true),
              let converter = AVAudioConverter(from: monoFormat, to: outFormat),
              let mono = AVAudioPCMBuffer(pcmFormat: monoFormat, frameCapacity: 16384),
              let output = AVAudioPCMBuffer(pcmFormat: outFormat, frameCapacity: AVAudioFrameCount(16384 * 8000 / format.sampleRate) + 64)
        else { return nil }
        self.device = device
        self.channel = channel
        self.format = format
        self.listener = listener
        self.mono = mono
        self.output = output
        self.converter = converter
    }

    // Starting is what asks for Microphone access the first time.
    func start() -> OSStatus {
        var id: AudioDeviceIOProcID?
        var status = AudioDeviceCreateIOProcIDWithBlock(&id, device.id, nil) { [self] _, input, _, _, _ in
            self.receive(input)
        }
        guard status == noErr, let id else { return status }
        procID = id
        status = AudioDeviceStart(device.id, id)
        return status
    }

    func stop() {
        guard let procID else { return }
        AudioDeviceStop(device.id, procID)
        AudioDeviceDestroyIOProcID(device.id, procID)
        self.procID = nil
    }

    // IOProc thread only.
    private func receive(_ input: UnsafePointer<AudioBufferList>) {
        // Find the buffer holding our channel; buffers may be interleaved.
        var first = 0
        for buffer in UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: input)) {
            let count = Int(buffer.mNumberChannels)
            defer { first += count }
            guard channel < first + count, let data = buffer.mData else { continue }
            let samples = data.assumingMemoryBound(to: Float.self)
            let frames = min(Int(buffer.mDataByteSize) / (4 * count), Int(mono.frameCapacity))
            let dest = mono.floatChannelData![0]
            let offset = channel - first
            for i in 0 ..< frames { dest[i] = samples[i * count + offset] }
            mono.frameLength = AVAudioFrameCount(frames)
            convertAndSend()
            return
        }
    }

    private func convertAndSend() {
        var supplied = false
        var error: NSError?
        output.frameLength = 0
        converter.convert(to: output, error: &error) { [mono] _, status in
            if supplied {
                status.pointee = .noDataNow
                return nil
            }
            supplied = true
            status.pointee = .haveData
            return mono
        }
        if error == nil, output.frameLength > 0, let samples = output.int16ChannelData?[0] {
            listener.session.writeCapture(samples, Int32(output.frameLength))
        }
    }
}
