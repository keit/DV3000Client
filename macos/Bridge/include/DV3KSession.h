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

    // Records every decoded frame, as it arrives, to a WAV file (8 kHz,
    // 16-bit mono, the same recorder as the Linux app's Record button).
    // Overs follow each other without the silence between them. Returns an
    // error, or "". stop() finishes the file too.
    std::string startRecording(const std::string &path);
    void stopRecording();

    // Next line for the log (received headers, link state), or "" if none.
    std::string nextEvent();

    // The ThumbDV's recent round trips in milliseconds (0 when idle).
    double decodeRoundTripMs() const;
    double encodeRoundTripMs() const;

private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};
