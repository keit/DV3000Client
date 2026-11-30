#include "DV3KSession.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "dextra_client.h"
#include "dvcontroller.h"
#include "vocoder_pipeline.h"
#include "wav_recorder.h"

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

std::string trimmed(const std::string &s) {
    size_t end = s.find_last_not_of(' ');
    return end == std::string::npos ? std::string() : s.substr(0, end + 1);
}

} // namespace

struct DV3KSession::Impl {
    SpscRing<float> playback{2 * kSampleRate}; // vocoder reply thread -> render thread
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

    audio::WavRecorder recorder; // written on the vocoder's reply thread
    std::string txMessage;

    std::mutex eventMutex;
    std::deque<std::string> events;

    // Declared in construction order; stop() tears them down in reverse.
    std::unique_ptr<SerialDV::DVController> dv;
    std::unique_ptr<audio::VocoderPipeline> vocoder;
    std::unique_ptr<dextra::DextraClient> client;
    std::thread network;
    std::thread transmitter;

    void post(std::string line) {
        std::lock_guard<std::mutex> lock(eventMutex);
        events.push_back(std::move(line));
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
        uint16_t streamId = 0;
        unsigned int frames = 0;
        short pcm[kFrame];
        dextra::DextraClient *c = client.get();

        auto sendFrame = [&] {
            capture.pop(pcm, kFrame);
            uint16_t id = streamId;
            if (vocoder->encode(pcm, [c, id](const uint8_t *ambe) { c->sendLiveTxFrame(id, ambe); })) frames++;
        };

        auto endTransmission = [&] {
            vocoder->drain();
            c->endLiveTx(streamId);
            transmitting = false;
            post("TX end (" + std::to_string(frames) + " frames, " + std::to_string(frames * 20 / 1000.0).substr(0, 4) +
                 " s)");
        };

        auto next = std::chrono::steady_clock::now();
        while (dextra::g_running) {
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
                streamId = c->beginLiveTx();
                transmitting = true;
                buffering = true;
                drainLeft = 0;
                frames = 0;
                post("TX start");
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

    void stop() {
        dextra::g_running = 0;
        if (transmitter.joinable()) transmitter.join(); // ends any transmission first
        if (network.joinable()) network.join();
        if (client) client->disconnect();
        client.reset();
        vocoder.reset(); // waits for what's in flight
        if (dv) dv->close();
        dv.reset();
        recorder.stop();
        ptt = false;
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

void DV3KSession::setTxMessage(const std::string &message) { m_impl->txMessage = message; }

std::string DV3KSession::connectDExtra(const std::string &host, char module, const std::string &callsign, char myModule) {
    Impl &s = *m_impl;
    if (!s.vocoder) return "ThumbDV is not open";

    Impl *impl = m_impl.get(); // outlives the client, which stop() destroys first
    auto client = std::make_unique<dextra::DextraClient>(
        s.dv.get(),
        [impl](const short *pcm) {
            float samples[kFrame];
            for (size_t i = 0; i < kFrame; i++) samples[i] = pcm[i] / 32768.0f;
            impl->playback.push(samples, kFrame);
            impl->recorder.write(pcm, kFrame);
        },
        nullptr);
    client->setVocoder(s.vocoder.get());
    client->setIdentity(callsign, myModule);
    client->setTxMessage(s.txMessage);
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
    s.transmitter = std::thread([impl]() { impl->transmitLoop(); });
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
    m_impl->capture.push(samples, n);
}

void DV3KSession::setPtt(bool on) { m_impl->ptt = on; }

bool DV3KSession::ptt() const { return m_impl->ptt.load(); }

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

double DV3KSession::encodeRoundTripMs() const {
    const auto &dv = m_impl->dv;
    return dv ? dv->recentEncodeMicros() / 1000.0 : 0.0;
}
