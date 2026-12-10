#pragma once
// Align session: capture (dub = main input, guide = sidechain), background alignment with the
// AlignEngine, and playback of the aligned dub by host position, in front of the effect graph.
// Pure std, no JUCE. Audio-thread entry point: process(). Everything else: message thread / worker.
#include "AlignEngine.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace heaven::align
{
class Session
{
public:
    enum class State : int { empty, armed, capturing, captured, working, ready, failed };
    static constexpr int kEnvelope = 900;
    static constexpr double kMaxCaptureSeconds = 120.0;

    struct Take
    {
        std::vector<float> aligned, map;
        std::vector<float> envGuide, envDub, envAligned; // kEnvelope peaks, 0..1
        unsigned sampleRate = 48000;
        int64_t startPos = 0;
        size_t hop = 480;
        float meanShiftMs = 0, maxShiftMs = 0, voicedPercent = 0;
        double seconds = 0;
    };

    Session() { worker = std::thread([this] { workerLoop(); }); }
    ~Session()
    {
        quit.store(true);
        cv.notify_all();
        if (worker.joinable()) worker.join();
    }

    // ---- message thread ----
    void prepare(double sampleRate, int maxBlock)
    {
        std::lock_guard<std::mutex> lock(control);
        sr = (unsigned) sampleRate;
        scratch.assign((size_t) std::max(maxBlock, 64) * 2, 0.0f);
        scratchCap = (size_t) std::max(maxBlock, 64);
    }
    State state() const { return (State) st.load(std::memory_order_acquire); }
    std::shared_ptr<const Take> take() const { std::lock_guard<std::mutex> l(control); return current; }

    void arm()
    {
        std::lock_guard<std::mutex> lock(control);
        CapturePause pause(*this);
        const State s = state();
        if (s == State::armed)
        {
            st.store((int) (current ? State::ready : recording ? State::failed : State::empty));
            return;
        }
        if (s == State::capturing) { stopRequested.store(true); return; }
        if (s == State::working || s == State::captured) return;
        const size_t cap = (size_t) (kMaxCaptureSeconds * sr);
        capGuide.assign(cap, 0.0f);
        capDub.assign(cap, 0.0f);
        capLen = 0;
        capRate = sr;
        stopRequested.store(false);
        st.store((int) State::armed, std::memory_order_release);
    }
    void clear()
    {
        std::lock_guard<std::mutex> lock(control);
        CapturePause pause(*this);
        const State s = state();
        if (s == State::capturing || s == State::working || s == State::captured) return;
        recording.reset();
        publish({});
        st.store((int) State::empty);
    }
    void rerun()
    {
        std::lock_guard<std::mutex> lock(control);
        rerunLocked();
    }
    Settings settings() const { std::lock_guard<std::mutex> l(control); return cfg; }
    // Changing settings re-aligns the existing capture (the original's "Auto").
    void setSettings(const Settings& s)
    {
        std::lock_guard<std::mutex> lock(control);
        if (cfg == s) return;
        cfg = s;
        rerunLocked();
    }
    // Project state: the capture (dub + guide, raw float) so the take re-aligns identically on reload.
    bool exportCapture(std::vector<float>& dub, std::vector<float>& guide, int64_t& start, unsigned& rate) const
    {
        std::lock_guard<std::mutex> lock(control);
        const State s = state();
        if (s == State::captured && newCapture)
        {
            dub.assign(capDub.begin(), capDub.begin() + (std::ptrdiff_t) capLen);
            guide.assign(capGuide.begin(), capGuide.begin() + (std::ptrdiff_t) capLen);
            start = startPos;
            rate = capRate;
            return true;
        }
        if (!recording) return false;
        dub = recording->dub;
        guide = recording->guide;
        start = recording->start;
        rate = recording->rate;
        return true;
    }
    void restoreProject(const Settings& settings, std::vector<float> dub, std::vector<float> guide,
                        int64_t start, unsigned rate)
    {
        std::lock_guard<std::mutex> lock(control);
        CapturePause pause(*this);
        cfg = settings;
        ++revision;
        newCapture = false;
        stopRequested.store(false);
        sidechainHeard.store(std::any_of(guide.begin(), guide.end(), [](float v) { return std::fabs(v) > 1e-4f; }));
        publish({});
        recording.reset();
        if (rate > 0 && dub.size() == guide.size() && dub.size() >= 2 && dub.size() <= kMaxCaptureSeconds * rate)
            recording = std::make_shared<Recording>(Recording{std::move(dub), std::move(guide), start, rate});
        st.store((int) (recording ? State::captured : State::empty), std::memory_order_release);
        cv.notify_one();
    }
    bool sidechainWasHeard() const { return sidechainHeard.load(); }
    void setMix(float m) { mix.store(m, std::memory_order_relaxed); }
    float getMix() const { return mix.load(std::memory_order_relaxed); }
    void setUseAligned(bool b) { useAligned.store(b, std::memory_order_relaxed); }
    bool getUseAligned() const { return useAligned.load(std::memory_order_relaxed); }

    // Test helper: run the aligner synchronously on the captured material.
    void waitIdle() const
    {
        while (true)
        {
            const State s = state();
            if (s != State::captured && s != State::working) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    // ---- audio thread ----
    // dub/guide: up to 2 channel pointers each (guide may be empty: nGuide == 0). Returns true when
    // `outL/outR` (valid for n samples) hold the signal that must replace the main input.
    bool process(const float* const* dub, int nDub, const float* const* guide, int nGuide, int n,
                 bool playing, int64_t pos, const float*& outL, const float*& outR)
    {
        {
            AudioRead read(captureReading);
            if (!capturePaused.load())
            {
                const State s = state();
                if (s == State::armed || s == State::capturing)
                    capture(dub, nDub, guide, nGuide, n, playing, pos, s);
            }
        }
        const float m = mix.load(std::memory_order_relaxed);
        if (m == 0.0f) return false;
        AudioRead read(takeReading);
        const Take* t = active.load();
        const State s2 = state();
        if (!t || t->sampleRate != sr || !playing || s2 == State::capturing || s2 == State::armed || !getUseAligned()
            || (size_t) n > scratchCap)
            return false;
        float* L = scratch.data();
        float* R = scratch.data() + scratchCap;
        bool touched = false;
        for (int i = 0; i < n; ++i)
        {
            L[i] = dub[0][i];
            R[i] = dub[std::min(1, nDub - 1)][i];
            const int64_t idx = pos + i - t->startPos;
            if (idx < 0 || (size_t) idx >= t->aligned.size()) continue;
            const float wet = t->aligned[(size_t) idx] * m;
            L[i] = wet + L[i] * (1.0f - m);
            R[i] = wet + R[i] * (1.0f - m);
            touched = true;
        }
        if (!touched) return false;
        outL = L;
        outR = R;
        return true;
    }

private:
    struct Recording
    {
        std::vector<float> dub, guide;
        int64_t start;
        unsigned rate;
    };

    // The sequentially consistent flags order reader entry against pause/publication.
    struct AudioRead
    {
        explicit AudioRead(std::atomic<bool>& flag) : reading(flag) { reading.store(true); }
        ~AudioRead() { reading.store(false); }
        std::atomic<bool>& reading;
    };

    struct CapturePause
    {
        explicit CapturePause(Session& s) : session(s)
        {
            session.capturePaused.store(true);
            while (session.captureReading.load()) std::this_thread::yield();
        }
        ~CapturePause() { session.capturePaused.store(false); }
        Session& session;
    };

    // Called with control held. Keep retired takes until the audio reader can no longer see them.
    void publish(std::shared_ptr<const Take> next)
    {
        if (current) retired.push_back(std::move(current));
        current = std::move(next);
        active.store(current.get());
        if (!takeReading.load()) retired.clear();
    }

    void rerunLocked()
    {
        const State s = state();
        if (s == State::captured || s == State::working || ((s == State::ready || s == State::failed) && recording))
        {
            ++revision;
            st.store((int) State::captured, std::memory_order_release);
            cv.notify_one();
        }
    }

    void capture(const float* const* dub, int nDub, const float* const* guide, int nGuide, int n,
                 bool playing, int64_t pos, State s)
    {
        const bool stop = stopRequested.load(std::memory_order_relaxed);
        if (!playing || stop)
        {
            if (s == State::capturing) finishCapture();
            else if (stop) st.store((int) State::empty, std::memory_order_release);
            return;
        }
        const int64_t gap = pos - nextPos;
        const bool jumped = s == State::capturing && (gap < 0 || gap > (int64_t) (sr * 2));
        if (jumped) { finishCapture(); return; }
        if (s == State::armed)
        {
            capLen = 0;
            startPos = pos;
            sidechainHeard.store(false, std::memory_order_relaxed);
            st.store((int) State::capturing, std::memory_order_release);
        }
        else if (gap > 0)
            capLen = std::min(capGuide.size(), capLen + (size_t) gap); // zero-filled (buffers start cleared)
        bool heard = false;
        for (int i = 0; i < n; ++i)
        {
            if (capLen >= capGuide.size()) { finishCapture(); return; }
            float d = 0.0f, g = 0.0f;
            for (int c = 0; c < nDub; ++c) d += dub[c][i];
            d /= (float) std::max(nDub, 1);
            for (int c = 0; c < nGuide; ++c) g += guide[c][i];
            if (nGuide > 0) g /= (float) nGuide;
            heard |= std::fabs(g) > 1e-4f;
            capDub[capLen] = d;
            capGuide[capLen] = g;
            ++capLen;
        }
        if (heard) sidechainHeard.store(true, std::memory_order_relaxed);
        nextPos = pos + n;
    }
    void finishCapture()
    {
        newCapture = capLen > 0;
        st.store((int) (newCapture ? State::captured : State::empty), std::memory_order_release);
    }

    static std::vector<float> envelope(const std::vector<float>& x)
    {
        std::vector<float> e((size_t) kEnvelope, 0.0f);
        if (x.empty()) return e;
        for (int b = 0; b < kEnvelope; ++b)
        {
            const size_t a = x.size() * (size_t) b / kEnvelope, z = std::max(a + 1, x.size() * (size_t) (b + 1) / kEnvelope);
            float p = 0.0f;
            for (size_t i = a; i < z && i < x.size(); ++i) p = std::max(p, std::fabs(x[i]));
            e[(size_t) b] = p;
        }
        return e;
    }

    void workerLoop()
    {
        std::unique_lock<std::mutex> lock(cvMutex);
        while (!quit.load())
        {
            cv.wait_for(lock, std::chrono::milliseconds(50));
            if (quit.load()) break;
            std::shared_ptr<const Recording> input;
            Settings settings;
            uint64_t jobRevision;
            {
                std::lock_guard<std::mutex> stateLock(control);
                if (!takeReading.load()) retired.clear();
                if (state() != State::captured) continue;
                if (newCapture)
                {
                    capDub.resize(capLen);
                    capGuide.resize(capLen);
                    recording = std::make_shared<Recording>(
                        Recording{std::move(capDub), std::move(capGuide), startPos, capRate});
                    newCapture = false;
                    publish({});
                }
                input = recording;
                settings = cfg;
                jobRevision = revision;
                st.store((int) State::working, std::memory_order_release);
            }
            const auto& g = input->guide;
            const auto& d = input->dub;
            const size_t len = g.size();
            Result r;
            const bool ok = len > 1 && heaven::align::process(g, d, input->rate, settings, r, &quit);
            if (!ok)
            {
                std::lock_guard<std::mutex> stateLock(control);
                if (jobRevision == revision) st.store((int) State::failed, std::memory_order_release);
                continue;
            }
            auto t = std::make_shared<Take>();
            t->sampleRate = input->rate;
            t->startPos = input->start;
            t->hop = r.hop;
            t->seconds = (double) len / input->rate;
            t->envGuide = envelope(g);
            t->envDub = envelope(d);
            t->envAligned = envelope(r.output);
            float peak = 1e-6f;
            for (auto* e : {&t->envGuide, &t->envDub, &t->envAligned}) for (float v : *e) peak = std::max(peak, v);
            for (auto* e : {&t->envGuide, &t->envDub, &t->envAligned}) for (float& v : *e) v /= peak;
            double sum = 0; size_t cnt = 0; float mx = 0;
            for (size_t j = 0; j < r.map.size() && j < r.guideSilent.size(); ++j)
                if (!r.guideSilent[j])
                {
                    const float sh = std::fabs(r.map[j] - (float) j) * (1000.0f * r.hop / input->rate);
                    sum += sh; mx = std::max(mx, sh); ++cnt;
                }
            t->meanShiftMs = cnt ? (float) (sum / (double) cnt) : 0.0f;
            t->maxShiftMs = mx;
            t->voicedPercent = r.map.empty() ? 0.0f : 100.0f * (float) cnt / (float) r.map.size();
            t->aligned = std::move(r.output);
            t->map = std::move(r.map);
            {
                std::lock_guard<std::mutex> stateLock(control);
                if (jobRevision != revision) continue;
                publish(std::move(t));
                st.store((int) State::ready, std::memory_order_release);
            }
        }
    }

    unsigned sr = 48000;
    std::atomic<int> st{(int) State::empty};
    std::atomic<bool> stopRequested{false}, sidechainHeard{false}, quit{false}, useAligned{true};
    std::atomic<float> mix{1.0f};
    std::atomic<const Take*> active{nullptr};
    std::atomic<bool> capturePaused{false}, captureReading{false}, takeReading{false};
    std::vector<float> capGuide, capDub, scratch;
    size_t capLen = 0, scratchCap = 0;
    int64_t startPos = 0, nextPos = 0;
    bool newCapture = false;
    unsigned capRate = 48000;
    Settings cfg;
    uint64_t revision = 0;
    mutable std::mutex control;
    std::shared_ptr<const Recording> recording;
    std::shared_ptr<const Take> current;
    std::vector<std::shared_ptr<const Take>> retired;
    std::mutex cvMutex;
    std::condition_variable cv;
    std::thread worker;
};
} // namespace heaven::align
