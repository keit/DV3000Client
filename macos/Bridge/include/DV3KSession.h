#pragma once

// The macOS app's window onto the shared C++ core (the same DextraClient,
// VocoderPipeline and serialDV the Linux Qt app uses). Swift imports this
// header through C++ interop, so it sticks to types that cross cleanly:
// std::string, char, int and plain pointers -- no std::function, threads
// or core headers. Everything else stays in DV3KSession.cpp.
//
// Audio crosses through lock-free ring buffers rather than callbacks into
// Swift: received audio comes out through readAudio(), which Core Audio's
// render callback pulls from, and mic audio goes in through
// writeCapture(), from the input tap.

#include <memory>
#include <string>

// What nextEvent() hands the front end. text is always a ready-made log
// line; the rest is filled in for the kinds that carry it.
struct DV3KEvent {
    enum Kind { None = 0, Log, RxHeader, RxMessage, TxStart, TxEnd };
    int kind = None;
    std::string text;
    // RxHeader and RxMessage: the transmission's header fields, trimmed.
    std::string myCall, myCall2, urCall, rpt1, rpt2;
    std::string message; // RxMessage: the station's TX message
    double seconds = 0;  // TxEnd: how long we transmitted
    double peakDb = -120; // TxEnd: the loudest sample sent, dBFS
};

class DV3KSession {
public:
    DV3KSession();

    // Opens the ThumbDV (a serial device such as /dev/cu.usbserial-XXXX, or
    // host:port for an AMBEServer) and starts the vocoder at D-Star's rate.
    // Returns an error message, or "" on success.
    std::string openThumbDV(const std::string &device);

    // The TX message sent in what we transmit (D-Star slow data, up to 20
    // characters). Set before connectDExtra().
    void setTxMessage(const std::string &message);

    // The MYCALL2 suffix sent in what we transmit (up to 4 characters,
    // blank by default). Set before connectDExtra().
    void setSuffix(const std::string &suffix);

    // Links to a DExtra (XLX/XRF) reflector module and starts receiving,
    // and transmitting whenever PTT is on.
    // host is a name or IP address (port 30001). Returns an error, or "".
    std::string connectDExtra(const std::string &host, char module, const std::string &callsign, char myModule);

    // Unlinks and closes everything. Safe to call more than once.
    void stop();

    // Render thread: fills out with frames mono float samples at 8 kHz and
    // returns how many were real audio (the rest is silence). Playback
    // starts once 120 ms is buffered, like the Linux build, and stops
    // again when the buffer runs dry, so late frames don't get zeros
    // inserted between them.
    int readAudio(float *out, int frames);

    // Input tap thread: mic samples, 8 kHz 16-bit mono, any amount at a
    // time. Only used while PTT is on; the rest is thrown away, so a
    // transmission starts with what's said after the press.
    void writeCapture(const short *samples, int count);

    // PTT, from any thread. Polled every 20 ms: on starts a transmission,
    // off ends it after the frames still being encoded.
    void setPtt(bool on);
    bool ptt() const;

    // Peak of the latest batch of mic audio, after the mic volume, dBFS
    // (-120 for silence), whether or not PTT is on -- for a level meter.
    double micPeakDb() const;
    // Same for the latest received frame, after Auto level and the speaker
    // volume.
    double speakerPeakDb() const;

    // Volume sliders, 0..100: 50 is unity, 100 is +12 dB, 0 mutes (the
    // Linux app's curve, audio_gain.h). Any time, from the main thread.
    void setVolumes(int mic, int speaker);

    // Auto level for received audio (auto_level.h): brings each station
    // towards a common speech level. On by default.
    void setAutoLevel(bool on);

    // Records every decoded frame, as it arrives, to a WAV file (8 kHz,
    // 16-bit mono, the same recorder as the Linux app's Record button).
    // Overs follow each other without the silence between them. Returns an
    // error, or "". stop() finishes the file too.
    std::string startRecording(const std::string &path);
    void stopRecording();

    // Next event (received headers and messages, transmissions, link
    // state); kind None when there's nothing new.
    DV3KEvent nextEvent();

    // Milliseconds since the last received voice frame was decoded, or -1
    // if nothing has been received since connecting. A front end treats a
    // transmission as over once this passes a few hundred ms.
    double msSinceReceive() const;

    // The XLX/XRF reflector directory: the live list from xlxapi.rlx.lu
    // plus fallbackHosts (DExtra_Hosts.txt's contents) for XRF reflectors
    // it doesn't list. One reflector per line: name, host, country,
    // comment, separated by tabs, sorted by name. Blocks on the network
    // (up to a few seconds); on failure, error is set and the result holds
    // only the fallback entries.
    static std::string fetchReflectors(const std::string &fallbackHosts, std::string &error);

    // The ThumbDV's recent round trips in milliseconds (0 when idle).
    double decodeRoundTripMs() const;
    double encodeRoundTripMs() const;

    // False while the ThumbDV has stopped answering (e.g. an AMBEServer
    // that went deaf), true again once it answers.
    bool thumbdvResponding() const;

    // Replies to requests this session never sent, since it opened the
    // ThumbDV: another program using it (VocoderPipeline::foreignReplies).
    int foreignReplies() const;

    // Settings' Test button for an AMBEServer: opens host:port and closes it
    // again. Blocks for up to a few seconds. True if the ThumbDV answered.
    static bool testThumbDV(const std::string &target);

private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};
