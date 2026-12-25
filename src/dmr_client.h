#pragma once

// DMR Homebrew/MMDVM repeater protocol client -- the protocol BrandMeister,
// DMR+, and other Homebrew-based DMR networks use for hotspot/repeater
// connections. A separate, independent protocol from DExtra/D-Star (see
// dextra_client.h) -- different transport framing, ID-based rather than
// callsign-based addressing, and a real login/auth handshake -- so this is
// a standalone client, not an extension of DextraClient.
//
// Covers the handshake and keepalive loop (RPTL -> RPTK -> RPTC, then
// RPTPING/MSTPONG) plus DMRD voice TX/RX (see dmr_voice.h for the actual
// burst framing -- BPTC/Golay/QR/Hamming FEC-encoded, unlike D-Star's much
// simpler raw-AMBE-in-a-packet framing). Not yet wired into a frontend
// (GUI integration, and driving voice TX from a real ThumbDV/PTT the way
// dextra_audio's captureThread does, are the remaining steps).
//
// Wire format confirmed against two independent, cross-checked sources:
// the vendored third_party/xlxd's server-side implementation
// (cdmrmmdvmprotocol.cpp) and g4klx/DMRGateway's client-side implementation
// (the software real BrandMeister hotspots run today).

#include "dmr_transport.h"
#include "dmr_voice.h"

#include <cstdint>
#include <csignal>
#include <functional>
#include <string>

namespace dmr {

constexpr uint16_t DEFAULT_PORT = 62030; // xlxd's own Homebrew listener
// The port real Homebrew masters (e.g. TGIF) listen on.
constexpr uint16_t HOMEBREW_MASTER_PORT = 62031;
constexpr int KEEPALIVE_PERIOD_SEC = 10; // matches DMRMMDVM_KEEPALIVE_PERIOD

// LinkResult and ToString() live in dmr_transport.h now -- shared with
// any other DmrTransport backend. Homebrew-specific meaning of each
// member: LoginRejected = MSTNAK after RPTL, AuthRejected = MSTNAK after
// RPTK, ConfigRejected = MSTNAK after RPTC.

// The RPTC packet's declared repeater info -- mostly cosmetic for a
// hotspot-style connection (shown on the network's dashboard). Mostly
// cosmetic, but not unvalidated: per the Homebrew protocol spec, the
// free-text fields (Location, Description, URL) must contain no HTML, no
// special/non-ASCII characters, and -- for URL specifically -- no
// advertisements or links unrelated to amateur radio. A real master (unlike
// xlxd's own minimal RPTC handling, which barely checks anything) can and
// does reject RPTC outright over content in these fields, which is why
// `url` defaults to empty rather than some placeholder link.
struct RepeaterConfig {
    std::string callsign;
    // Frequency, color code and time slot are RF concepts (which channel a
    // repeater or hotspot transmits on) with no meaning for a client that
    // only talks over IP -- but the Homebrew protocol's RPTC packet has
    // fixed fields for them and masters expect them filled in, so they're
    // hardcoded to plausible hotspot values rather than exposed as
    // settings. Simplex, so RX and TX are the same. The color code and
    // slot also go into every transmitted voice burst (see dmr_voice.h),
    // so a master sees a consistent CC2/TS2 hotspot.
    uint32_t rxFrequencyHz = 438325000; // 438.325 MHz
    uint32_t txFrequencyHz = 438325000;
    unsigned power = 1; // watts, 0-99
    unsigned colorCode = 2; // 0-15
    dmr::TimeSlot timeSlot = dmr::TimeSlot::Slot2;
    float latitude = 0.0f;
    float longitude = 0.0f;
    int heightMeters = 0;
    std::string location = "Unknown";
    std::string description = "DV3000Client";
    std::string url; // optional per spec; left blank rather than a generic (non-ham-related) placeholder
    // RPTC's software id / package id (40 bytes each) -- how this client
    // identifies itself to the master. Defaults to an honest identity;
    // BrandMeister's Homebrew master was found to accept only one exact
    // recognised pair (see dmr_client.cpp), which is no longer relevant
    // now that BrandMeister is reached via Open DMR Terminal instead --
    // whether TGIF's master is that picky is what dmr_test is for.
    std::string softwareId = "DV3000Client";
    std::string packageId = "DV3000Client";
};

class DmrClient : public DmrTransport {
public:
    bool open(const std::string &host, uint16_t port = DEFAULT_PORT);

    // dmrId is this client's own DMR ID (the subscriber/source ID carried in
    // DMRD and the LC, 24 bits). repeaterId is the ID declared to the master
    // in RPTL/RPTK/RPTC and pings -- 0 means "same as dmrId". BrandMeister
    // requires a unique 9-digit ID (7-digit DMR ID + 2-digit suffix) per
    // simultaneous connection using the same account, so a second client
    // instance passes dmrId*100+suffix here while dmrId stays the plain
    // 7-digit ID. Must be called before link().
    void setIdentity(uint32_t dmrId, const std::string &password, const RepeaterConfig &config,
                     uint32_t repeaterId = 0);

    // Runs the full RPTL -> RPTK -> RPTC handshake, retrying each step
    // (matching DExtra's link() retry pattern) until it succeeds, is
    // rejected, or times out.
    LinkResult link() override;

    // Sends RPTCL and closes the socket.
    void disconnect() override;

    // Live-mode RX: called with each voice burst's 3 AMBE half-rate
    // frames as they arrive, for immediate decode/playback -- same shape
    // as DextraClient's liveRxSink. Optional; unset means received voice
    // is silently ignored (still logged via run()'s own diagnostics).
    void setVoiceRxSink(std::function<void(const uint8_t *, const uint8_t *, const uint8_t *)> sink) override;

    // Fires once per incoming transmission, when its Voice LC Header frame
    // arrives (before any voice bursts) -- gives (srcId, dstId) straight
    // from the DMRD packet fields, for a "last heard" log. Unlike D-Star's
    // header, this carries no callsign -- the Homebrew wire protocol is
    // purely numeric ID-based; a receiving client resolves callsigns (if
    // it wants to show one) via a separate public directory, same as
    // MMDVMHost/Pi-Star and xlxd do -- see src/gui/dmriddirectory.h.
    void setHeaderSink(std::function<void(uint32_t srcId, uint32_t dstId)> sink) override;

    // Live-mode TX, driven by a capture thread's PTT state machine --
    // same shape as DextraClient::beginLiveTx/sendLiveTxFrame/endLiveTx.
    // dstId is the talkgroup (Group call) or target DMR ID (Private call)
    // to transmit to, chosen per-transmission (dynamic TG selection, not a
    // static RPTO assignment -- see the project's protocol-roadmap notes
    // on why). Returns a fresh stream ID and sends the DMRD header frame.
    // callType defaults to Group since that's the overwhelmingly common
    // case; some network features (e.g. BrandMeister's Parrot echo test,
    // ID 9990) only respond to a genuine Private call.
    uint32_t beginVoiceTx(uint32_t dstId, dmr::CallType callType = dmr::CallType::Group) override;
    // The burst's sync/EMB position (0-5 -- see dmr_voice.h's
    // buildVoiceFrame for what each position means) is tracked internally
    // via m_txFrameInBurst, cycling across successive calls within one
    // transmission; callers don't need to track dstId or embeddedLC
    // themselves either, beginVoiceTx() already captured both for the
    // duration of this transmission.
    void sendVoiceFrame(uint32_t streamId, const uint8_t ambe0[dmr::AMBE_FRAME_SIZE],
                         const uint8_t ambe1[dmr::AMBE_FRAME_SIZE], const uint8_t ambe2[dmr::AMBE_FRAME_SIZE]) override;
    void endVoiceTx(uint32_t streamId) override;

    // Keepalive/receive loop: sends RPTPING every KEEPALIVE_PERIOD_SEC,
    // delivers incoming DMRD voice frames to the RX sink (if set), and
    // logs anything else that comes back. Returns when g_running is cleared.
    void run() override;

private:
    ssize_t recvWithTimeout(uint8_t *buf, size_t len, int timeoutMs);
    void sendPing();
    void sendRaw(const std::vector<uint8_t> &packet);

    int m_fd = -1;
    uint32_t m_dmrId = 0;      // subscriber/source ID -- 24 bits on the wire (DMRD srcId, LC)
    uint32_t m_repeaterId = 0; // login/repeater ID -- RPTL/RPTK/RPTC/pings and DMRD rptrId; may be dmrId + 2-digit suffix
    std::string m_password;
    RepeaterConfig m_config;
    uint8_t m_salt[4] = {};

    uint32_t m_txStreamCounter = 0;
    uint8_t m_txSeqId = 0;
    uint32_t m_txDstId = 0;
    dmr::TxParams m_txParams; // colorCode/timeSlot come from m_config, callType is set per-transmission
    dmr::EmbeddedLC m_txEmbeddedLC{};
    int m_txFrameInBurst = 0; // cycles 0-5 across sendVoiceFrame() calls within one transmission

    std::function<void(const uint8_t *, const uint8_t *, const uint8_t *)> m_voiceRxSink;
    std::function<void(uint32_t, uint32_t)> m_headerSink;

    // The incoming stream whose header has been passed on (network thread
    // only), so its repeated headers aren't -- cleared by its terminator.
    bool m_rxHaveStream = false;
    uint32_t m_rxStreamId = 0;
};

} // namespace dmr
