#pragma once

// The macOS app's window onto the shared C++ core (the same DextraClient,
// VocoderPipeline and serialDV the Linux Qt app uses). Swift imports this
// header through C++ interop, so it sticks to types that cross cleanly:
// std::string, char, int and plain pointers -- no std::function, threads
// or core headers. Everything else stays in DV3KSession.cpp.
//
// Audio comes out through readAudio(), which Core Audio's render callback
// pulls from, instead of a callback into Swift: the vocoder's reply thread
// fills a lock-free ring buffer and the render thread drains it.

#include <memory>
#include <string>

class DV3KSession {
public:
    DV3KSession();

    // Opens the ThumbDV (a serial device such as /dev/cu.usbserial-XXXX, or
    // host:port for an AMBEServer) and starts the vocoder at D-Star's rate.
    // Returns an error message, or "" on success.
    std::string openThumbDV(const std::string &device);

    // Links to a DExtra (XLX/XRF) reflector module and starts receiving.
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

    // Records every decoded frame, as it arrives, to a WAV file (8 kHz,
    // 16-bit mono, the same recorder as the Linux app's Record button).
    // Overs follow each other without the silence between them. Returns an
    // error, or "". stop() finishes the file too.
    std::string startRecording(const std::string &path);
    void stopRecording();

    // Next line for the log (received headers, link state), or "" if none.
    std::string nextEvent();

    // The ThumbDV's recent decode round trip in milliseconds (0 when idle).
    double decodeRoundTripMs() const;

private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};
