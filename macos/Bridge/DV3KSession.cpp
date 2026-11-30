#include "DV3KSession.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "dextra_client.h"
#include "dvcontroller.h"
#include "vocoder_pipeline.h"
#include "wav_recorder.h"

namespace {

// Single producer (the vocoder's reply thread), single consumer (Core
// Audio's render thread), no locks on either side.
class PcmRing {
public:
    explicit PcmRing(size_t capacity) : m_buf(capacity) {}

    // Producer. Drops the frame if the reader has fallen 2 s behind.
    void push(const short *pcm, size_t n) {
        size_t head = m_head.load(std::memory_order_relaxed);
        size_t tail = m_tail.load(std::memory_order_acquire);
        if (m_buf.size() - (head - tail) < n) return;
        for (size_t i = 0; i < n; i++) m_buf[(head + i) % m_buf.size()] = pcm[i] / 32768.0f;
        m_head.store(head + n, std::memory_order_release);
    }

    size_t available() const {
        return m_head.load(std::memory_order_acquire) - m_tail.load(std::memory_order_relaxed);
    }

    // Consumer.
    size_t pop(float *out, size_t n) {
        size_t tail = m_tail.load(std::memory_order_relaxed);
        size_t avail = m_head.load(std::memory_order_acquire) - tail;
        if (n > avail) n = avail;
        for (size_t i = 0; i < n; i++) out[i] = m_buf[(tail + i) % m_buf.size()];
        m_tail.store(tail + n, std::memory_order_release);
        return n;
    }

private:
    std::vector<float> m_buf;
    std::atomic<size_t> m_head{0}, m_tail{0};
};

constexpr int kSampleRate = 8000;
constexpr size_t kStartSamples = 6 * SerialDV::MBE_AUDIO_BLOCK_SIZE; // 120 ms, as kPlaybackStartFrames on Linux

std::string trimmed(const std::string &s) {
    size_t end = s.find_last_not_of(' ');
    return end == std::string::npos ? std::string() : s.substr(0, end + 1);
}

} // namespace

struct DV3KSession::Impl {
    PcmRing ring{2 * kSampleRate};
    bool playing = false; // render thread only

    audio::WavRecorder recorder; // written on the vocoder's reply thread

    std::mutex eventMutex;
    std::deque<std::string> events;

    // Declared in construction order; stop() tears them down in reverse.
    std::unique_ptr<SerialDV::DVController> dv;
    std::unique_ptr<audio::VocoderPipeline> vocoder;
    std::unique_ptr<dextra::DextraClient> client;
    std::thread network;

    void post(std::string line) {
        std::lock_guard<std::mutex> lock(eventMutex);
        events.push_back(std::move(line));
    }

    void stop() {
        dextra::g_running = 0;
        if (network.joinable()) network.join();
        if (client) client->disconnect();
        client.reset();
        vocoder.reset(); // waits for what's in flight
        if (dv) dv->close();
        dv.reset();
        recorder.stop();
        dextra::g_running = 1;
    }

    ~Impl() { stop(); }
};

DV3KSession::DV3KSession() : m_impl(std::make_shared<Impl>()) {}

std::string DV3KSession::openThumbDV(const std::string &device) {
    Impl &s = *m_impl;
    s.dv = std::make_unique<SerialDV::DVController>();
    if (!s.dv->open(device)) {
        s.dv.reset();
        return "Failed to open ThumbDV " + device;
    }
    s.vocoder = std::make_unique<audio::VocoderPipeline>(*s.dv, SerialDV::DVRate3600x2400);
    if (!s.vocoder->ok()) {
        s.stop();
        return "ThumbDV " + device + " didn't accept D-Star's AMBE rate";
    }
    return {};
}

std::string DV3KSession::connectDExtra(const std::string &host, char module, const std::string &callsign, char myModule) {
    Impl &s = *m_impl;
    if (!s.vocoder) return "ThumbDV is not open";

    Impl *impl = m_impl.get(); // outlives the client, which stop() destroys first
    auto client = std::make_unique<dextra::DextraClient>(
        s.dv.get(), [impl](const short *pcm) {
            impl->ring.push(pcm, SerialDV::MBE_AUDIO_BLOCK_SIZE);
            impl->recorder.write(pcm, SerialDV::MBE_AUDIO_BLOCK_SIZE);
        }, nullptr);
    client->setVocoder(s.vocoder.get());
    client->setIdentity(callsign, myModule);
    client->setHeaderSink([impl](const dextra::DStarHeader &h) {
        std::string my = trimmed(h.myCall);
        std::string my2 = trimmed(h.myCall2);
        impl->post("RX " + my + (my2.empty() ? "" : "/" + my2) + "  UR " + trimmed(h.urCall) + "  RPT1 " +
                   trimmed(h.rpt1) + "  RPT2 " + trimmed(h.rpt2));
    });
    client->setTxMessageSink([impl](const dextra::DStarHeader &h, const std::string &message) {
        impl->post("   " + trimmed(h.myCall) + " TX message: \"" + message + "\"");
    });

    dextra::g_running = 1;
    if (!client->open(host, module)) return "Failed to open network socket to " + host;
    if (!client->link()) return "Reflector did not accept the connection (NAK or timeout)";

    s.client = std::move(client);
    s.network = std::thread([impl]() { impl->client->run(); });
    s.post(std::string("Linked to ") + host + " module " + module);
    return {};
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
    if (!s.playing && s.ring.available() >= kStartSamples) s.playing = true;

    size_t got = s.playing ? s.ring.pop(out, n) : 0;
    if (s.playing && got < n) s.playing = false; // ran dry: wait for 120 ms again
    for (size_t i = got; i < n; i++) out[i] = 0.0f;
    return static_cast<int>(got);
}

std::string DV3KSession::nextEvent() {
    Impl &s = *m_impl;
    std::lock_guard<std::mutex> lock(s.eventMutex);
    if (s.events.empty()) return {};
    std::string line = std::move(s.events.front());
    s.events.pop_front();
    return line;
}

double DV3KSession::decodeRoundTripMs() const {
    const auto &dv = m_impl->dv;
    return dv ? dv->recentDecodeMicros() / 1000.0 : 0.0;
}
