#include "DV3KSession.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <algorithm>
#include <deque>
#include <functional>
#include <sstream>
#include <mutex>
#include <thread>
#include <vector>

#include "audio_gain.h"
#include "auto_level.h"
#include "dextra_client.h"
#include "dplus_client.h"
#include "dmr_client.h"
#include "dmr_rewind.h"
#include "http_get.h"
#include "dvcontroller.h"
#include "vocoder_pipeline.h"
#include "wav_recorder.h"
#include "xlx_directory.h"
#include "ysf_client.h"

namespace {

// One producer thread, one consumer thread, no locks on either side.
template <typename T>
class SpscRing {
public:
    explicit SpscRing(size_t capacity) : m_buf(capacity) {}

    // Producer. Drops the samples if the consumer has fallen a whole
    // buffer behind.
    void push(const T *data, size_t n) {
        size_t head = m_head.load(std::memory_order_relaxed);
        size_t tail = m_tail.load(std::memory_order_acquire);
        if (m_buf.size() - (head - tail) < n) return;
        for (size_t i = 0; i < n; i++) m_buf[(head + i) % m_buf.size()] = data[i];
        m_head.store(head + n, std::memory_order_release);
    }

    size_t available() const {
        return m_head.load(std::memory_order_acquire) - m_tail.load(std::memory_order_relaxed);
    }

    // Consumer.
    size_t pop(T *out, size_t n) {
        size_t tail = m_tail.load(std::memory_order_relaxed);
        size_t avail = m_head.load(std::memory_order_acquire) - tail;
        if (n > avail) n = avail;
        for (size_t i = 0; i < n; i++) out[i] = m_buf[(tail + i) % m_buf.size()];
        m_tail.store(tail + n, std::memory_order_release);
        return n;
    }

    // Consumer: throws away everything buffered so far.
    void clear() { m_tail.store(m_head.load(std::memory_order_acquire), std::memory_order_release); }

private:
    std::vector<T> m_buf;
    std::atomic<size_t> m_head{0}, m_tail{0};
};

constexpr int kSampleRate = 8000;
constexpr size_t kFrame = SerialDV::MBE_AUDIO_BLOCK_SIZE;       // 160 samples, 20 ms
constexpr size_t kStartSamples = 6 * kFrame;                    // 120 ms, as kPlaybackStartFrames on Linux
constexpr auto kFramePeriod = std::chrono::milliseconds(20);

double toDb(int peak) { return peak > 0 ? 20 * std::log10(peak / 32768.0) : -120.0; }

std::string trimmed(const std::string &s) {
    size_t end = s.find_last_not_of(' ');
    return end == std::string::npos ? std::string() : s.substr(0, end + 1);
}

} // namespace

struct DV3KSession::Impl {
    SpscRing<float> playback{2 * kSampleRate}; // vocoder reply thread -> render thread
    // steady_clock ticks of the last decoded frame, 0 before the first.
    std::atomic<int64_t> lastReceive{0};
    bool playing = false;                      // render thread only

    // Mic samples, Core Audio's input tap -> the transmit thread. Core
    // Audio hands them over ~100 ms at a time; transmitLoop() takes them
    // out one frame per 20 ms, so the ThumbDV gets a steady stream instead
    // of bursts (bursts of encodes are what timed out through AMBEServer
    // on Linux, before capture moved to 20 ms periods there).
    SpscRing<short> capture{kSampleRate};
    std::atomic<bool> ptt{false};
    // Largest batch writeCapture() has been handed: the transmit loop keeps
    // that much plus a frame buffered, or a batch arriving a little late
    // would leave it without a frame to send at its next 20 ms tick.
    std::atomic<size_t> largestBatch{kFrame};
    std::atomic<int> micPeak{0}; // latest batch's, 0..32767
    std::atomic<int> speakerPeak{0};
    std::atomic<float> micGain{1.0f}, speakerGain{1.0f};

    // Received audio, on the vocoder's reply thread: Auto level, then the
    // recorder, then the speaker volume -- the Linux playback thread's
    // order, so a recording doesn't depend on the volume slider.
    audio::AutoLevel autoLevel;
    std::chrono::steady_clock::time_point lastFrame{};

    void receive(const short *decoded) {
        short pcm[kFrame];
        std::memcpy(pcm, decoded, sizeof(pcm));
        auto now = std::chrono::steady_clock::now();
        if (now - lastFrame >= std::chrono::milliseconds(500)) autoLevel.reset(); // a new over
        lastFrame = now;
        lastReceive = now.time_since_epoch().count();

        autoLevel.process(pcm, kFrame);
        recorder.write(pcm, kFrame);

        float gain = speakerGain.load();
        float samples[kFrame];
        int peak = 0;
        for (size_t i = 0; i < kFrame; i++) {
            float v = std::clamp(pcm[i] * gain, -32768.0f, 32767.0f);
            peak = std::max(peak, int(std::fabs(v)));
            samples[i] = v / 32768.0f;
        }
        speakerPeak = peak;
        playback.push(samples, kFrame);
    }

    audio::WavRecorder recorder; // written on the vocoder's reply thread
    std::string txMessage;
    std::string suffix;

    std::mutex eventMutex;
    std::deque<DV3KEvent> events;


    // Declared in construction order; stop() tears them down in reverse.
    // One of client (D-Star), dmrLink (DMR) and ysfLink is live at a time;
    // rewind is dmrLink when it's BrandMeister's Open DMR Terminal
    // (subscriptions exist only there).
    std::unique_ptr<SerialDV::DVController> dv;
    std::unique_ptr<audio::VocoderPipeline> vocoder;
    std::unique_ptr<dstar::DStarTransport> client; // DExtra or DPlus
    std::string dplusList;
    std::unique_ptr<dmr::DmrTransport> dmrLink;
    dmr::rewind::RewindClient *rewind = nullptr;
    std::unique_ptr<ysf::YsfClient> ysfLink;
    volatile std::sig_atomic_t ysfRunning = 1; // YsfClient::run()'s flag
    // A frame of silence, to fill out the last YSF frame of a transmission.
    uint8_t ysfSilence[ysf::AMBE_FRAME_SIZE] = {};
    std::thread network;
    std::thread transmitter;
    std::atomic<bool> running{false};

    // The protocol's side of a transmission, for transmitLoop(): begin at
    // the press, frame for each encoded AMBE frame (on the vocoder's reply
    // thread), end once the vocoder has drained after the release.
    std::function<void()> txBegin;
    std::function<void(const uint8_t *)> txFrame;
    std::function<void()> txEnd;

    // DMR: the next transmission's target, and what's subscribed (main
    // thread), so stop() can unsubscribe it.
    std::atomic<unsigned> talkgroup{0};
    std::atomic<bool> privateCall{false};
    std::vector<std::pair<unsigned, bool>> subscriptions;

    void post(DV3KEvent event) {
        std::lock_guard<std::mutex> lock(eventMutex);
        events.push_back(std::move(event));
    }

    void post(std::string line, int kind = DV3KEvent::Log) {
        DV3KEvent event;
        event.kind = kind;
        event.text = std::move(line);
        post(std::move(event));
    }

    static DV3KEvent headerEvent(int kind, const dextra::DStarHeader &h) {
        DV3KEvent event;
        event.kind = kind;
        event.myCall = trimmed(h.myCall);
        event.myCall2 = trimmed(h.myCall2);
        event.urCall = trimmed(h.urCall);
        event.rpt1 = trimmed(h.rpt1);
        event.rpt2 = trimmed(h.rpt2);
        return event;
    }

    // Same shape as dextra::captureThread on Linux: PTT polled once per
    // frame; a press starts a stream, each frame is encoded and sent from
    // the vocoder's reply thread, a release drains the vocoder (the
    // end-of-stream packet must follow every voice frame) and ends it.
    //
    // Frames go out one per tick from a small jitter buffer (see
    // largestBatch): sending starts once it holds a batch plus a frame,
    // starts over the same way if it ever runs dry, and an extra frame
    // goes out when it has grown another batch and frame beyond that (the
    // mic's clock running a little faster than ours). After a release, what was
    // already buffered is still sent, so the end of the over isn't cut.
    void transmitLoop() {
        bool transmitting = false;
        bool buffering = true;
        size_t drainLeft = 0; // frames still to send after a release
        unsigned int frames = 0;
        int txPeak = 0;
        short pcm[kFrame];

        auto sendFrame = [&] {
            capture.pop(pcm, kFrame);
            for (short v : pcm) txPeak = std::max(txPeak, std::abs(int(v)));
            if (vocoder->encode(pcm, [this](const uint8_t *ambe) { txFrame(ambe); })) frames++;
        };

        auto endTransmission = [&] {
            vocoder->drain();
            txEnd();
            transmitting = false;
            DV3KEvent event;
            event.kind = DV3KEvent::TxEnd;
            event.seconds = frames * 0.02;
            event.peakDb = toDb(txPeak);
            event.text = "TX end (" + std::to_string(frames) + " frames, " + std::to_string(event.seconds).substr(0, 4) +
                         " s, mic peak " + std::to_string(int(std::lround(event.peakDb))) + " dBFS)";
            post(std::move(event));
        };

        auto next = std::chrono::steady_clock::now();
        while (running) {
            next += kFramePeriod;
            std::this_thread::sleep_until(next);
            // Fell well behind (machine asleep, debugger): start the clock again.
            auto now = std::chrono::steady_clock::now();
            if (now - next > 10 * kFramePeriod) next = now;

            bool pressed = ptt.load();

            if (!pressed && !transmitting) {
                capture.clear(); // a press starts with fresh audio, not what was said before it
                continue;
            }

            if (pressed && !transmitting) {
                txBegin();
                transmitting = true;
                buffering = true;
                drainLeft = 0;
                frames = 0;
                txPeak = 0;
                post("TX start", DV3KEvent::TxStart);
            }

            if (!pressed) {
                // Released: send only what was captured before the release.
                if (drainLeft == 0 && !buffering) drainLeft = capture.available() / kFrame + 1;
                if (buffering || --drainLeft == 0 || capture.available() < kFrame) {
                    endTransmission();
                    capture.clear();
                    drainLeft = 0;
                    continue;
                }
                sendFrame();
                continue;
            }

            size_t target = largestBatch.load() + kFrame;
            if (buffering) {
                if (capture.available() < target) continue;
                buffering = false;
            }
            if (capture.available() < kFrame) {
                buffering = true; // ran dry: build the buffer up again
                continue;
            }
            sendFrame();
            // The level swings by a whole batch as each one arrives, so
            // only a backlog beyond that means the mic is running ahead.
            if (capture.available() >= target + largestBatch.load() + kFrame) sendFrame();
        }
        if (transmitting) endTransmission();
    }

    // DMR: a 60 ms voice burst being assembled from encode replies (the
    // Linux dmr_audio.cpp Burst). Filled on the vocoder's reply thread;
    // txEnd only looks at it after VocoderPipeline::drain().
    uint32_t burstStream = 0;
    uint8_t burst[3][dmr::AMBE_FRAME_SIZE];
    int burstCount = 0;

    void addToBurst(const uint8_t *ambe) {
        std::memcpy(burst[burstCount++], ambe, dmr::AMBE_FRAME_SIZE);
        if (burstCount == 3) {
            dmrLink->sendVoiceFrame(burstStream, burst[0], burst[1], burst[2]);
            burstCount = 0;
        }
    }

    void attachDmrSinks(dmr::DmrTransport &link);
    void attachDStarSinks(dstar::DStarTransport &link, bool dplus);
    void startDStar(std::unique_ptr<dstar::DStarTransport> link, const std::string &logLine);
    void startDmr(std::unique_ptr<dmr::DmrTransport> link, const std::string &logLine);

    void stop() {
        running = false;
        dextra::g_running = 0;
        dmr::g_running = 0;
        ysfRunning = 0;
        if (transmitter.joinable()) transmitter.join(); // ends any transmission first
        if (network.joinable()) network.join();
        if (client) client->disconnect();
        client.reset();
        if (rewind) {
            // Dropped explicitly rather than left for the server to clean up.
            for (auto [id, priv] : subscriptions)
                rewind->unsubscribe(id, priv ? dmr::rewind::SessionType::PrivateVoice : dmr::rewind::SessionType::GroupVoice);
        }
        if (dmrLink) dmrLink->disconnect();
        subscriptions.clear();
        rewind = nullptr;
        dmrLink.reset();
        if (ysfLink) ysfLink->disconnect();
        ysfLink.reset();
        vocoder.reset(); // waits for what's in flight
        if (dv) dv->close();
        dv.reset();
        recorder.stop();
        ptt = false;
        dextra::g_running = 1;
        dmr::g_running = 1;
        ysfRunning = 1;
    }

    ~Impl() { stop(); }
};

DV3KSession::DV3KSession() : m_impl(std::make_shared<Impl>()) {}

std::string DV3KSession::openThumbDV(const std::string &device, bool dmr) {
    Impl &s = *m_impl;
    s.dv = std::make_unique<SerialDV::DVController>();
    if (!s.dv->open(device)) {
        s.dv.reset();
        return "Failed to open ThumbDV " + device;
    }
    s.vocoder = std::make_unique<audio::VocoderPipeline>(*s.dv, dmr ? SerialDV::DVRate3600x2450 : SerialDV::DVRate3600x2400);
    if (!s.vocoder->ok()) {
        s.stop();
        return "ThumbDV " + device + (dmr ? " didn't accept DMR's AMBE+2 rate" : " didn't accept D-Star's AMBE rate");
    }
    return {};
}

void DV3KSession::setTxMessage(const std::string &message) { m_impl->txMessage = message; }

void DV3KSession::setSuffix(const std::string &suffix) { m_impl->suffix = suffix; }

// The header and TX message sinks every D-Star client gets. A DPlus
// session sees every module's streams, so its headers say which module.
void DV3KSession::Impl::attachDStarSinks(dstar::DStarTransport &link, bool dplus) {
    Impl *impl = this;
    link.setTxMessage(txMessage);
    link.setHeaderSink([impl, dplus](const dextra::DStarHeader &h) {
        DV3KEvent event = Impl::headerEvent(DV3KEvent::RxHeader, h);
        if (dplus) {
            char module = dplus::streamModule(h);
            event.module = module == ' ' ? "?" : std::string(1, module);
        }
        event.text = "RX " + event.myCall + (event.myCall2.empty() ? "" : "/" + event.myCall2) + "  UR " +
                     event.urCall + "  RPT1 " + event.rpt1 + "  RPT2 " + event.rpt2;
        impl->post(std::move(event));
    });
    link.setTxMessageSink([impl](const dextra::DStarHeader &h, const std::string &message) {
        DV3KEvent event = Impl::headerEvent(DV3KEvent::RxMessage, h);
        event.message = message;
        event.text = "   " + event.myCall + " TX message: \"" + message + "\"";
        impl->post(std::move(event));
    });
}

// Once linked: transmissions frame by frame, and the network and transmit
// threads. run() returning by itself means the link is gone (a server that
// went silent): LinkLost tells the front end to disconnect, as on Linux.
void DV3KSession::Impl::startDStar(std::unique_ptr<dstar::DStarTransport> link, const std::string &logLine) {
    Impl *impl = this;
    client = std::move(link);
    auto streamId = std::make_shared<uint16_t>(0);
    txBegin = [impl, streamId] { *streamId = impl->client->beginLiveTx(); };
    txFrame = [impl, streamId](const uint8_t *ambe) { impl->client->sendLiveTxFrame(*streamId, ambe); };
    txEnd = [impl, streamId] { impl->client->endLiveTx(*streamId); };
    running = true;
    network = std::thread([impl]() {
        impl->client->run();
        if (impl->running) impl->post("Link lost", DV3KEvent::LinkLost);
    });
    transmitter = std::thread([impl]() { impl->transmitLoop(); });
    post(logLine);
}

std::string DV3KSession::connectDExtra(const std::string &host, char module, const std::string &callsign, char myModule) {
    Impl &s = *m_impl;
    if (!s.vocoder) return "ThumbDV is not open";

    Impl *impl = m_impl.get(); // outlives the client, which stop() destroys first
    auto client = std::make_unique<dextra::DextraClient>(
        s.dv.get(),
        [impl](const short *pcm) { impl->receive(pcm); },
        nullptr);
    client->setVocoder(s.vocoder.get());
    client->setIdentity(callsign, myModule, s.suffix);
    s.attachDStarSinks(*client, false);

    dextra::g_running = 1;
    s.lastReceive = 0;
    if (!client->open(host, module)) return "Failed to open network socket to " + host;
    if (!client->link()) return "Reflector did not accept the connection (NAK or timeout)";
    s.startDStar(std::move(client), std::string("Linked to ") + host + " module " + module);
    return {};
}

namespace {
std::string listText(const std::vector<dplus::GatewayEntry> &list) {
    std::string out;
    for (const auto &g : list) out += g.name + '\t' + g.address + '\n';
    return out;
}
} // namespace

std::string DV3KSession::connectDPlus(const std::string &host, const std::string &name, char module,
                                      const std::string &callsign, char suffix, bool &listenOnly, std::string &note) {
    Impl &s = *m_impl;
    listenOnly = module == '*';
    note.clear();
    if (!s.vocoder) return "ThumbDV is not open";
    Impl *impl = m_impl.get();

    // Reflectors and gateways only accept callsigns the authentication
    // server has vouched for; its reply is the current list, so the
    // address comes from there when it's listed.
    std::vector<dplus::GatewayEntry> list;
    std::string authError;
    if (!dplus::authenticate(callsign, &list, authError))
        return "Couldn't log in to the DPlus authentication server: " + authError;
    s.dplusList = listText(list);
    std::string address = host;
    for (const auto &g : list)
        if (g.name == name) address = g.address;

    std::string login = callsign + (suffix == ' ' ? "" : std::string(" ") + suffix);
    auto client = std::make_unique<dplus::DPlusClient>();
    client->setIdentity(callsign, suffix, s.suffix);
    client->setTarget(name, module);
    client->setLiveRx(s.vocoder.get(), [impl](const short *pcm) { impl->receive(pcm); });
    s.attachDStarSinks(*client, true);

    dextra::g_running = 1;
    s.lastReceive = 0;
    if (!client->open(address)) return "Failed to open network socket to " + address;
    switch (client->link()) {
    case dplus::LinkResult::Accepted:
        break;
    case dplus::LinkResult::ReadOnly:
        note = "listen only: " + login + " isn't one of " + callsign +
               "'s registered D-Star terminals (module suffix in Settings)";
        listenOnly = true;
        break;
    case dplus::LinkResult::Refused:
        if (client->loginReply() == "BUSY")
            return name + " says " + login + " is already connected. Each name gets one login: turn off whatever " +
                   "else is linked as " + login + " (a radio's Repeater Monitor or Terminal Mode, a hotspot), or " +
                   "pick a different module suffix in Settings.";
        return name + " refused the login as " + login + " (" + client->loginReply() + "). Is " + callsign +
               " registered for D-Star?";
    case dplus::LinkResult::NoAnswer:
        return "No answer from " + name + " (" + address + ")";
    }
    s.startDStar(std::move(client), "Linked to " + name + " (DPlus) as " + login +
                                        (module == '*' ? ", all modules" : std::string(", module ") + module));
    return {};
}

std::string DV3KSession::dplusList() const { return m_impl->dplusList; }

std::string DV3KSession::fetchDPlusList(const std::string &callsign, std::string &error) {
    std::vector<dplus::GatewayEntry> list;
    error.clear();
    if (!dplus::authenticate(callsign, &list, error)) {
        if (error.empty()) error = "DPlus authentication failed";
        return {};
    }
    return listText(list);
}

namespace {

// "host" or "host:port".
void splitServer(const std::string &server, uint16_t defaultPort, std::string &host, uint16_t &port) {
    host = server;
    port = defaultPort;
    size_t colon = host.rfind(':');
    if (colon != std::string::npos) {
        port = static_cast<uint16_t>(std::atoi(host.c_str() + colon + 1));
        host = host.substr(0, colon);
    }
}

} // namespace

// What every DMR backend does the same way: received bursts decoded in
// order (Linux makeVoiceRxHandler), and headers posted for Last Heard.
void DV3KSession::Impl::attachDmrSinks(dmr::DmrTransport &link) {
    Impl *impl = this;
    link.setVoiceRxSink([impl](const uint8_t *a0, const uint8_t *a1, const uint8_t *a2) {
        for (const uint8_t *ambe : {a0, a1, a2})
            impl->vocoder->decode(ambe, [impl](const short *pcm) { impl->receive(pcm); });
    });
    link.setHeaderSink([impl](uint32_t src, uint32_t dst) {
        DV3KEvent event;
        event.kind = DV3KEvent::DmrHeader;
        event.srcId = src;
        event.dstId = dst;
        event.text = "RX " + std::to_string(src) + " -> " + std::to_string(dst);
        impl->post(std::move(event));
    });
}

// Once linked: transmissions as 60 ms bursts (Linux dmr::captureThread),
// and the network and transmit threads.
void DV3KSession::Impl::startDmr(std::unique_ptr<dmr::DmrTransport> link, const std::string &logLine) {
    Impl *impl = this;
    impl->dmrLink = std::move(link);
    impl->txBegin = [impl] {
        impl->burstCount = 0;
        impl->burstStream = impl->dmrLink->beginVoiceTx(
            impl->talkgroup.load(), impl->privateCall.load() ? dmr::CallType::Private : dmr::CallType::Group);
    };
    impl->txFrame = [impl](const uint8_t *ambe) { impl->addToBurst(ambe); };
    impl->txEnd = [impl] {
        // A partial burst (released part-way through its 3 frames) goes
        // out padded with silence rather than short.
        if (impl->burstCount > 0) {
            static const short silence[kFrame] = {};
            for (int i = impl->burstCount; i < 3; i++)
                impl->vocoder->encode(silence, [impl](const uint8_t *ambe) { impl->addToBurst(ambe); });
            impl->vocoder->drain();
            impl->burstCount = 0; // a padding frame that failed: drop the partial burst
        }
        impl->dmrLink->endVoiceTx(impl->burstStream);
    };
    impl->running = true;
    impl->network = std::thread([impl]() {
        impl->dmrLink->run();
        if (impl->running) impl->post("dmr: the master stopped answering", DV3KEvent::LinkLost);
    });
    impl->transmitter = std::thread([impl]() { impl->transmitLoop(); });
    impl->post(logLine);
}

std::string DV3KSession::connectBrandMeister(const std::string &server, unsigned dmrId, const std::string &password) {
    Impl &s = *m_impl;
    if (!s.vocoder) return "ThumbDV is not open";
    std::string host;
    uint16_t port;
    splitServer(server, dmr::rewind::DEFAULT_PORT, host, port);

    auto client = std::make_unique<dmr::rewind::RewindClient>();
    dmr::g_running = 1;
    s.lastReceive = 0;
    if (!client->open(host, port)) return "Failed to open network socket to " + server;
    client->setIdentity(dmrId, password, "DV3000Client");
    s.attachDmrSinks(*client);
    dmr::LinkResult result = client->link();
    if (result != dmr::LinkResult::Success) {
        client->disconnect();
        return std::string("Master rejected the connection: ") + dmr::ToString(result);
    }
    s.rewind = client.get();
    s.startDmr(std::move(client), "Logged in to " + server + " as DMR ID " + std::to_string(dmrId));
    return {};
}

std::string DV3KSession::connectHomebrew(const std::string &server, unsigned dmrId, unsigned repeaterId,
                                         const std::string &password, const std::string &callsign, double latitude,
                                         double longitude, const std::string &location,
                                         const std::string &description, const std::string &url) {
    Impl &s = *m_impl;
    if (!s.vocoder) return "ThumbDV is not open";
    std::string host;
    uint16_t port;
    splitServer(server, dmr::HOMEBREW_MASTER_PORT, host, port);

    auto client = std::make_unique<dmr::DmrClient>();
    dmr::g_running = 1;
    s.lastReceive = 0;
    if (!client->open(host, port)) return "Failed to open network socket to " + server;
    // Frequency, color code and time slot keep RepeaterConfig's hotspot
    // defaults, as on Linux.
    dmr::RepeaterConfig config;
    config.callsign = callsign;
    config.latitude = static_cast<float>(latitude);
    config.longitude = static_cast<float>(longitude);
    config.location = location;
    config.description = description;
    config.url = url;
    std::fprintf(stderr, "dmr: repeater ID %u (DMR ID %u%s)\n", repeaterId, dmrId,
                 repeaterId == dmrId ? "" : " + suffix");
    client->setIdentity(dmrId, password, config, repeaterId);
    s.attachDmrSinks(*client);
    dmr::LinkResult result = client->link();
    if (result != dmr::LinkResult::Success) {
        client->disconnect();
        return std::string("Master rejected the connection: ") + dmr::ToString(result);
    }
    s.startDmr(std::move(client), "Logged in to " + server + " as repeater ID " + std::to_string(repeaterId));
    return {};
}

std::string DV3KSession::connectYSF(const std::string &host, int port, const std::string &name,
                                    const std::string &callsign, int dgId) {
    Impl &s = *m_impl;
    if (!s.vocoder) return "ThumbDV is not open";
    Impl *impl = m_impl.get();

    static const short silentPcm[kFrame] = {};
    s.vocoder->encode(silentPcm, [impl](const uint8_t *ambe) { std::memcpy(impl->ysfSilence, ambe, ysf::AMBE_FRAME_SIZE); });
    s.vocoder->drain();

    auto client = std::make_unique<ysf::YsfClient>();
    client->setDgId(dgId);
    client->setVoiceSink([impl](const uint8_t *ambe) {
        impl->vocoder->decode(ambe, [impl](const short *pcm) { impl->receive(pcm); });
    });
    client->setStreamStartSink([impl](const ysf::StreamInfo &info) {
        DV3KEvent event; // no text: YsfClient logs the stream itself
        event.kind = DV3KEvent::YsfHeader;
        event.myCall = info.source;
        event.urCall = info.destination;
        event.gateway = info.gateway;
        event.dataType = info.dataType;
        event.dgId = info.dgId;
        impl->post(std::move(event));
    });
    s.ysfRunning = 1;
    s.lastReceive = 0;
    if (!client->open(host, port)) return "Failed to open network socket to " + host;
    if (!client->link(callsign)) return "No answer from " + name + " (" + host + ":" + std::to_string(port) + ")";

    s.ysfLink = std::move(client);
    s.txBegin = [impl] { impl->ysfLink->beginTx(); };
    s.txFrame = [impl](const uint8_t *ambe) { impl->ysfLink->sendVoice(ambe); };
    s.txEnd = [impl] { impl->ysfLink->endTx(impl->ysfSilence); };
    s.running = true;
    // run() returning by itself means the reflector went silent for 30 s.
    s.network = std::thread([impl]() {
        impl->ysfLink->run(&impl->ysfRunning);
        if (impl->running) impl->post("Link lost", DV3KEvent::LinkLost);
    });
    s.transmitter = std::thread([impl]() { impl->transmitLoop(); });
    s.post("Linked to " + name + " (" + host + ":" + std::to_string(port) + ") as " + callsign);
    return {};
}

void DV3KSession::setDgId(int dgId) {
    if (m_impl->ysfLink) m_impl->ysfLink->setDgId(dgId);
}

std::string DV3KSession::fetchYsfReflectors(std::string &error) {
    std::vector<ysf::ReflectorEntry> list;
    error.clear();
    if (!ysf::fetchReflectorList(list, error)) {
        if (error.empty()) error = "Cannot fetch the YSF reflector list";
        return {};
    }
    std::string out;
    for (const auto &r : list)
        out += r.id + ";" + r.name + ";" + r.description + ";" + r.host + ";" + std::to_string(r.port) + ";\n";
    return out;
}

void DV3KSession::subscribe(unsigned id, bool privateCall) {
    Impl &s = *m_impl;
    if (!s.rewind || id == 0) return;
    s.rewind->subscribe(id, privateCall ? dmr::rewind::SessionType::PrivateVoice : dmr::rewind::SessionType::GroupVoice);
    s.subscriptions.emplace_back(id, privateCall);
}

void DV3KSession::unsubscribe(unsigned id, bool privateCall) {
    Impl &s = *m_impl;
    if (!s.rewind || id == 0) return;
    s.rewind->unsubscribe(id, privateCall ? dmr::rewind::SessionType::PrivateVoice : dmr::rewind::SessionType::GroupVoice);
    auto &subs = s.subscriptions;
    subs.erase(std::remove(subs.begin(), subs.end(), std::make_pair(id, privateCall)), subs.end());
}

void DV3KSession::setTalkgroup(unsigned id, bool privateCall) {
    m_impl->talkgroup = id;
    m_impl->privateCall = privateCall;
}

std::string DV3KSession::httpGet(const std::string &host, const std::string &path, std::string &error) {
    std::string body;
    error.clear();
    if (!httpGetRaw(host, path, 80, body, error)) {
        if (error.empty()) error = "HTTP request to " + host + " failed";
        return {};
    }
    return body;
}

void DV3KSession::stop() { m_impl->stop(); }

std::string DV3KSession::startRecording(const std::string &path) {
    if (!m_impl->recorder.start(path)) return "Cannot create " + path;
    return {};
}

void DV3KSession::stopRecording() { m_impl->recorder.stop(); }

int DV3KSession::readAudio(float *out, int frames) {
    Impl &s = *m_impl;
    size_t n = static_cast<size_t>(frames);
    if (!s.playing && s.playback.available() >= kStartSamples) s.playing = true;

    size_t got = s.playing ? s.playback.pop(out, n) : 0;
    if (s.playing && got < n) s.playing = false; // ran dry: wait for 120 ms again
    for (size_t i = got; i < n; i++) out[i] = 0.0f;
    return static_cast<int>(got);
}

void DV3KSession::writeCapture(const short *samples, int count) {
    if (count <= 0) return;
    size_t n = static_cast<size_t>(count);
    size_t largest = m_impl->largestBatch.load();
    while (n > largest && !m_impl->largestBatch.compare_exchange_weak(largest, n)) {
    }
    // The mic volume, applied in chunks (a batch can be any size).
    float gain = m_impl->micGain.load();
    int peak = 0;
    short scaled[512];
    for (size_t done = 0; done < n;) {
        size_t chunk = std::min(n - done, sizeof(scaled) / sizeof(scaled[0]));
        std::memcpy(scaled, samples + done, chunk * sizeof(short));
        applyGain(scaled, chunk, gain);
        for (size_t i = 0; i < chunk; i++) peak = std::max(peak, std::abs(int(scaled[i])));
        m_impl->capture.push(scaled, chunk);
        done += chunk;
    }
    m_impl->micPeak = peak;
}

double DV3KSession::speakerPeakDb() const { return toDb(m_impl->speakerPeak.load()); }

void DV3KSession::setVolumes(int mic, int speaker) {
    m_impl->micGain = sliderToGain(mic);
    m_impl->speakerGain = sliderToGain(speaker);
}

void DV3KSession::setAutoLevel(bool on) { m_impl->autoLevel.setEnabled(on); }

double DV3KSession::micPeakDb() const { return toDb(m_impl->micPeak.load()); }

void DV3KSession::setPtt(bool on) { m_impl->ptt = on; }

bool DV3KSession::ptt() const { return m_impl->ptt.load(); }

DV3KEvent DV3KSession::nextEvent() {
    Impl &s = *m_impl;
    std::lock_guard<std::mutex> lock(s.eventMutex);
    if (s.events.empty()) return {};
    DV3KEvent event = std::move(s.events.front());
    s.events.pop_front();
    return event;
}

double DV3KSession::msSinceReceive() const {
    int64_t last = m_impl->lastReceive.load();
    if (last == 0) return -1;
    auto elapsed = std::chrono::steady_clock::now().time_since_epoch() - std::chrono::steady_clock::duration(last);
    return std::chrono::duration<double, std::milli>(elapsed).count();
}

namespace {
// Tab-separated lines: a field can't hold tabs or newlines.
std::string cleanField(std::string field) {
    std::replace(field.begin(), field.end(), '\t', ' ');
    std::replace(field.begin(), field.end(), '\n', ' ');
    std::replace(field.begin(), field.end(), '\r', ' ');
    return field;
}

std::string reflectorLines(const std::vector<xlx::ReflectorInfo> &list) {
    std::string out;
    for (const auto &r : list)
        out += cleanField(r.name) + '\t' + cleanField(r.host) + '\t' + cleanField(r.country) + '\t' +
               cleanField(r.comment) + '\n';
    return out;
}
} // namespace

std::string DV3KSession::fetchReflectorsXml(std::string &error) {
    std::string body;
    error.clear();
    if (!xlx::fetchReflectorListRaw(body, error)) {
        if (error.empty()) error = "Cannot fetch the XLX reflector list";
        return {};
    }
    if (xlx::parseReflectorList(body).empty()) {
        error = "no reflectors in the list from xlxapi.rlx.lu";
        return {};
    }
    return body;
}

std::string DV3KSession::parseReflectorsXml(const std::string &xml, const std::string &fallbackHosts) {
    std::vector<xlx::ReflectorInfo> live = xlx::parseReflectorList(xml), fallback;
    std::istringstream in(fallbackHosts);
    xlx::loadStaticFallback(in, fallback);

    // The live list wins: a fallback XRF entry only fills a number it lacks.
    std::vector<xlx::ReflectorInfo> all = live;
    auto number = [](const std::string &name) { return name.size() > 3 ? name.substr(3) : name; };
    for (const auto &f : fallback) {
        bool listed = std::any_of(live.begin(), live.end(), [&](const auto &l) { return number(l.name) == number(f.name); });
        if (!listed) all.push_back(f);
    }
    std::sort(all.begin(), all.end(), [](const auto &a, const auto &b) { return a.name < b.name; });
    return reflectorLines(all);
}

double DV3KSession::decodeRoundTripMs() const {
    const auto &dv = m_impl->dv;
    return dv ? dv->recentDecodeMicros() / 1000.0 : 0.0;
}

double DV3KSession::encodeRoundTripMs() const {
    const auto &dv = m_impl->dv;
    return dv ? dv->recentEncodeMicros() / 1000.0 : 0.0;
}

bool DV3KSession::thumbdvResponding() const {
    const auto &dv = m_impl->dv;
    return !dv || dv->isResponding();
}

int DV3KSession::foreignReplies() const {
    const auto &vocoder = m_impl->vocoder;
    return vocoder ? static_cast<int>(vocoder->foreignReplies()) : 0;
}

bool DV3KSession::testThumbDV(const std::string &target) {
    SerialDV::DVController dv;
    bool ok = dv.open(target);
    if (ok) dv.close();
    return ok;
}
