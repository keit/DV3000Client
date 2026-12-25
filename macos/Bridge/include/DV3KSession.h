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
    enum Kind { None = 0, Log, RxHeader, RxMessage, TxStart, TxEnd, DmrHeader, LinkLost, YsfHeader };
    int kind = None;
    std::string text;
    // RxHeader and RxMessage: the transmission's header fields, trimmed.
    std::string myCall, myCall2, urCall, rpt1, rpt2;
    std::string message; // RxMessage: the station's TX message
    // RxHeader on DPlus, which sends every module's streams: the stream's
    // module letter ("?" if it doesn't say). Empty on DExtra.
    std::string module;
    double seconds = 0;  // TxEnd: how long we transmitted
    double peakDb = -120; // TxEnd: the loudest sample sent, dBFS
    // DmrHeader: a received DMR call's source DMR ID and destination
    // (talkgroup, or our ID for a private call).
    unsigned srcId = 0, dstId = 0;
    // YsfHeader: a received YSF stream -- the talking station in myCall,
    // its destination ("ALL", a Wires-X room...) in urCall, plus the
    // hotspot or repeater it came through, its data type (2 DN, 3 VW, 0 V/D
    // mode 1, 1 data; only DN is played) and DG-ID (-1 if unknown).
    std::string gateway;
    int dataType = -1, dgId = -1;
};

class DV3KSession {
public:
    DV3KSession();

    // Opens the ThumbDV (a serial device such as /dev/cu.usbserial-XXXX, or
    // host:port for an AMBEServer) and starts the vocoder at D-Star's rate,
    // or DMR's AMBE+2 rate when dmr is true. Returns an error message, or ""
    // on success.
    std::string openThumbDV(const std::string &device, bool dmr);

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

    // Logs in to a BrandMeister master over Open DMR Terminal (Rewind, the
    // Linux app's BrandMeister path) and starts receiving whatever is
    // subscribed, and transmitting to setTalkgroup()'s target whenever PTT
    // is on. server is "host" or "host:port" (port 54006 by default);
    // password is the Hotspot Security password. Returns an error, or "".
    std::string connectBrandMeister(const std::string &server, unsigned dmrId, const std::string &password);

    // Logs in to a Homebrew/MMDVM master (TGIF), as the Linux DMR tab does
    // for TGIF. server is "host" or "host:port" (port 62031 by default);
    // repeaterId is dmrId, or dmrId*100 + a 2-digit suffix (TGIF's ESSID);
    // password is TGIF's Hotspot Security Key. callsign and the rest are
    // the RPTC fields shown on the master's dashboard. Homebrew has no
    // subscriptions: the master relays the talkgroup last transmitted to.
    std::string connectHomebrew(const std::string &server, unsigned dmrId, unsigned repeaterId,
                                const std::string &password, const std::string &callsign, double latitude,
                                double longitude, const std::string &location, const std::string &description,
                                const std::string &url);

    // BrandMeister subscriptions (additive: unsubscribe the old target to
    // switch). From the main thread, while connected.
    void subscribe(unsigned id, bool privateCall);
    void unsubscribe(unsigned id, bool privateCall);

    // Where the next DMR transmission goes: a talkgroup, or a DMR ID for a
    // private call. Read once at each PTT press.
    void setTalkgroup(unsigned id, bool privateCall);

    // Links to a DPlus REF reflector or gateway (e.g. "REF001", "ZL2VH"),
    // as the Linux D-Star tab does: logs callsign in to the DPlus
    // authentication server, then logs in as "CALLSIGN suffix". module '*'
    // plays every module, listen only. host is the address the list gave
    // (the server's fresh list overrides it). listenOnly comes back true
    // when transmitting isn't possible (all modules, or a read-only login
    // for a suffix that isn't a registered terminal), with note saying
    // why. Returns an error, or "".
    std::string connectDPlus(const std::string &host, const std::string &name, char module,
                             const std::string &callsign, char suffix, bool &listenOnly, std::string &note);

    // The DPlus list from the last authentication ("name\taddress" lines).
    std::string dplusList() const;

    // Logs callsign in to the DPlus authentication server for its list of
    // REF reflectors and gateways ("name\taddress" lines). Blocks.
    static std::string fetchDPlusList(const std::string &callsign, std::string &error);

    // Links to a YSF reflector (port 42000 usually), as the Linux YSF tab
    // does: polls as callsign until it answers, then receives DN-mode
    // streams and transmits DN mode whenever PTT is on. Open the ThumbDV
    // with dmr true first: DN mode's AMBE+2 is DMR's rate. dgId (0-99) is
    // the DG-ID to transmit with. name is for messages. Returns an error,
    // or "".
    std::string connectYSF(const std::string &host, int port, const std::string &name, const std::string &callsign,
                           int dgId);

    // The DG-ID for the next YSF transmission; any time while connected.
    void setDgId(int dgId);

    // The YSF reflector list (Pi-Star's YSF_Hosts.txt, plain HTTP), as
    // "id;name;description;host;port;" lines, the format the Linux app
    // caches. Blocks; on failure error is set and the result is empty.
    static std::string fetchYsfReflectors(std::string &error);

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

    // The XLX/XRF reflector directory from xlxapi.rlx.lu, as the XML it
    // sends (what the app caches, as the Linux app does). Blocks on the
    // network (up to a few seconds); on failure, or a reply with no
    // reflectors in it, error is set and the result is empty.
    static std::string fetchReflectorsXml(std::string &error);

    // Reflectors in the directory's XML format (its reply, or a local
    // reflectors.xml) plus fallbackHosts (DExtra_Hosts.txt's contents, or
    // "") for XRF reflectors it doesn't list. One reflector per line: name,
    // host, country, comment, separated by tabs, sorted by name.
    static std::string parseReflectorsXml(const std::string &xml, const std::string &fallbackHosts);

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

    // A plain-HTTP GET on port 80 (the directories the Linux app reads:
    // BrandMeister talkgroups and masters, the DMR ID list), through the
    // core's own small client so App Transport Security doesn't block it.
    // Blocks; on failure error is set and the result is empty.
    static std::string httpGet(const std::string &host, const std::string &path, std::string &error);

private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};
