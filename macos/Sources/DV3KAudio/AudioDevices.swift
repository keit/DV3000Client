import AudioToolbox
import CoreAudio

// Core Audio devices, so a session can play and record somewhere other than
// the system defaults (e.g. a Multi-Output Device that also feeds BlackHole).
public struct AudioDevice: Hashable, Sendable {
    public let id: AudioDeviceID
    public let name: String
}

public enum AudioDevices {
    public enum Direction: Sendable {
        case input, output

        var scope: AudioObjectPropertyScope {
            self == .input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput
        }
        var defaultSelector: AudioObjectPropertySelector {
            self == .input ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice
        }
    }

    public static func devices(_ direction: Direction) -> [AudioDevice] {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDevices,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size) == noErr else {
            return []
        }
        var ids = [AudioDeviceID](repeating: 0, count: Int(size) / MemoryLayout<AudioDeviceID>.size)
        guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size, &ids) == noErr else {
            return []
        }
        return ids.compactMap { id in
            guard channels(of: id, direction) > 0, let name = name(of: id) else { return nil }
            return AudioDevice(id: id, name: name)
        }
    }

    public static func defaultName(_ direction: Direction) -> String? {
        var address = AudioObjectPropertyAddress(
            mSelector: direction.defaultSelector,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        var id = AudioDeviceID(0)
        var size = UInt32(MemoryLayout<AudioDeviceID>.size)
        guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &address, 0, nil, &size, &id) == noErr else {
            return nil
        }
        return name(of: id)
    }

    // Points an AVAudioEngine input or output node's audio unit at device.
    // Call before the engine starts.
    public static func use(_ device: AudioDevice, on unit: AudioUnit) -> Bool {
        var id = device.id
        return AudioUnitSetProperty(unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0,
                                    &id, UInt32(MemoryLayout<AudioDeviceID>.size)) == noErr
    }

    public struct Format: Sendable {
        public let sampleRate: Double
        public let channels: Int
    }

    // The device's own format: every channel it has, at its current rate.
    // Not an AVAudioFormat, which can't describe more than 2 channels
    // without a channel layout (the Scarlett 2i2 has 4 inputs).
    public static func format(of device: AudioDevice, _ direction: Direction) -> Format? {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyNominalSampleRate,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        var rate = Float64(0)
        var size = UInt32(MemoryLayout<Float64>.size)
        let count = channels(of: device.id, direction)
        guard AudioObjectGetPropertyData(device.id, &address, 0, nil, &size, &rate) == noErr, rate > 0, count > 0 else {
            return nil
        }
        return Format(sampleRate: rate, channels: count)
    }

    public static func defaultDevice(_ direction: Direction) -> AudioDevice? {
        guard let name = defaultName(direction) else { return nil }
        return devices(direction).first { $0.name == name }
    }

    private static func name(of id: AudioDeviceID) -> String? {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioObjectPropertyName,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        var name: Unmanaged<CFString>?
        var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
        guard AudioObjectGetPropertyData(id, &address, 0, nil, &size, &name) == noErr, let name else { return nil }
        return name.takeRetainedValue() as String
    }

    private static func channels(of id: AudioDeviceID, _ direction: Direction) -> Int {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyStreamConfiguration,
            mScope: direction.scope,
            mElement: kAudioObjectPropertyElementMain)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(id, &address, 0, nil, &size) == noErr, size > 0 else { return 0 }
        let raw = UnsafeMutableRawPointer.allocate(byteCount: Int(size), alignment: MemoryLayout<AudioBufferList>.alignment)
        defer { raw.deallocate() }
        let list = raw.bindMemory(to: AudioBufferList.self, capacity: 1)
        guard AudioObjectGetPropertyData(id, &address, 0, nil, &size, list) == noErr else { return 0 }
        return UnsafeMutableAudioBufferListPointer(list).reduce(0) { $0 + Int($1.mNumberChannels) }
    }
}
