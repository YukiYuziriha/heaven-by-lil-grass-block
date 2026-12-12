#pragma once
#include "AlignTimeline.h"
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace vocalstack {
// Immutable audio prepared away from the callback. Clips remain separate so long
// gaps do not require huge silent buffers. A snapshot is acquired once per block.
struct AlignPlayback {
    struct Clip { double beat = 0, beats = 0; std::vector<float> left, right; };
    struct Lane { bool assigned = false; std::vector<Clip> clips; };
    std::array<Lane, 8> lanes;
    double rate = 48000, bpm = 120;
    uint64_t generation = 0;
    static std::unique_ptr<AlignPlayback> render(const std::array<heaven::align::ReferenceLane, 8>& lanes,
                                                  double rate, double bpm) {
        if (!(rate >= 8000 && rate <= 384000 && bpm >= 10 && bpm <= 1000)) return {};
        auto out = std::make_unique<AlignPlayback>(); out->rate = rate; out->bpm = bpm;
        const auto seconds = [bpm](double beat) { return beat * 60.0 / bpm; };
        for (size_t n = 0; n < lanes.size(); ++n) {
            out->lanes[n].assigned = !lanes[n].empty();
            // Render connected clip groups together so their crossfades are preserved,
            // without allocating buffers covering unrelated gaps on the timeline.
            for (size_t begin = 0; begin < lanes[n].size();) {
                const double first = lanes[n][begin].beat;
                double last = first + lanes[n][begin].beats;
                size_t end = begin + 1;
                while (end < lanes[n].size() && lanes[n][end].beat <= last + 0.1) {
                    last = std::max(last, lanes[n][end].beat + lanes[n][end].beats);
                    ++end;
                }
                const double frames = (last - first) * 60.0 / bpm * rate;
                if (!(last > first) || !std::isfinite(frames) || frames >= double(std::numeric_limits<int>::max())) return {};
                heaven::align::ReferenceLane group(lanes[n].begin() + begin, lanes[n].begin() + end);
                auto audio = heaven::align::renderReferenceStereo(group, first, last, unsigned(rate), seconds);
                if (audio.first.empty() || audio.second.size() != audio.first.size()) return {};
                out->lanes[n].clips.push_back({first, last - first, std::move(audio.first), std::move(audio.second)});
                begin = end;
            }
        }
        return out;
    }
    std::array<float, 2> sample(size_t slot, double beat) const noexcept {
        const auto& clips = lanes[slot].clips;
        const auto it = std::upper_bound(clips.begin(), clips.end(), beat,
            [](double b, const Clip& c) { return b < c.beat; });
        if (it == clips.begin()) return {};
        const auto& c = *std::prev(it);
        if (beat >= c.beat + c.beats) return {};
        const double pos = (beat - c.beat) * 60.0 / bpm * rate;
        if (!(pos >= 0.0 && pos < double(c.left.size()))) return {};
        const size_t i = size_t(pos), j = std::min(i + 1, c.left.size() - 1);
        const float frac = float(pos - double(i));
        return {std::lerp(c.left[i], c.left[j], frac), std::lerp(c.right[i], c.right[j], frac)};
    }
};

// One audio reader and one serialized publisher. Reclamation happens only off audio.
class AlignPlaybackExchange {
public:
    const AlignPlayback* acquire() noexcept {
        // Bounded retry avoids blocking the real-time thread under rapid publication.
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto* p = current.load(std::memory_order_seq_cst);
            hazard.store(p, std::memory_order_seq_cst);
            if (p == current.load(std::memory_order_seq_cst)) return p;
        }
        hazard.store(nullptr, std::memory_order_seq_cst);
        return nullptr;
    }
    void release() noexcept { hazard.store(nullptr, std::memory_order_seq_cst); }
    void publish(std::unique_ptr<AlignPlayback> next) {
        std::lock_guard lock(mutex);
        auto* raw = next.get();
        if (owned) retired.push_back(std::move(owned));
        owned = std::move(next);
        current.store(raw, std::memory_order_seq_cst);
        collectLocked();
    }
    void collect() { std::lock_guard lock(mutex); collectLocked(); }
private:
    void collectLocked() {
        const auto* held = hazard.load(std::memory_order_seq_cst);
        std::erase_if(retired, [held](const auto& p) { return p.get() != held; });
    }
    std::atomic<const AlignPlayback*> current{nullptr}, hazard{nullptr};
    std::mutex mutex;
    std::unique_ptr<AlignPlayback> owned;
    std::vector<std::unique_ptr<AlignPlayback>> retired;
};
}
