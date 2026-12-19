#pragma once
#include "AlignTimeline.h"
#include "AlignTempoMap.h"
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
    struct Lane {
        bool assigned = false;
        std::vector<Clip> clips;
        std::vector<std::pair<double, double>> audioSpans;
    };
    std::array<Lane, 8> lanes;
    std::unique_ptr<AlignPlayback> auditionPlayback;
    double rate = 48000, bpm = 120;
    heaven::align::TempoMap tempo;
    uint64_t generation = 0;
    static std::unique_ptr<AlignPlayback> render(const std::array<heaven::align::ReferenceLane, 8>& lanes,
                                                  double rate, double bpm, const heaven::align::TempoMap* tempo = nullptr) {
        if (!(rate >= 8000 && rate <= 384000 && bpm >= 10 && bpm <= 1000)) return {};
        auto out = std::make_unique<AlignPlayback>(); out->rate = rate; out->bpm = bpm;
        if (tempo) out->tempo = *tempo;
        const auto seconds = [&out](double beat) { return out->secondsAt(beat); };
        for (size_t n = 0; n < lanes.size(); ++n) {
            out->lanes[n].assigned = !lanes[n].empty();
            auto& spans = out->lanes[n].audioSpans;
            for (const auto& clip : lanes[n]) {
                if (clip.muted) continue;
                const double end = clip.beat + clip.beats;
                if (!clip.container) spans.emplace_back(clip.beat, end);
                else for (const auto& event : clip.events) {
                    const double first = std::max(clip.beat, clip.beat + event.beat);
                    const double last = std::min(end, clip.beat + event.beat + event.beats);
                    if (!event.muted && last > first) spans.emplace_back(first, last);
                }
            }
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
                const double frames = (seconds(last) - seconds(first)) * rate;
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
    std::array<float, 2> sample(size_t slot, double beat, bool* present = nullptr) const noexcept {
        if (present) *present = false;
        if (slot >= lanes.size()) return {};
        const auto& lane = lanes[slot];
        const auto& clips = lane.clips;
        const auto it = std::upper_bound(clips.begin(), clips.end(), beat,
            [](double b, const Clip& c) { return b < c.beat; });
        if (it == clips.begin()) return {};
        const auto& c = *std::prev(it);
        if (beat >= c.beat + c.beats) return {};
        const double pos = (secondsAt(beat) - secondsAt(c.beat)) * rate;
        if (!(pos >= 0.0 && pos < double(c.left.size()))) return {};
        const size_t i = size_t(pos), j = std::min(i + 1, c.left.size() - 1);
        const float frac = float(pos - double(i));
        const auto left = std::lerp(c.left[i], c.left[j], frac);
        const auto right = std::lerp(c.right[i], c.right[j], frac);
        if (present) {
            const auto upper = std::upper_bound(lane.audioSpans.begin(), lane.audioSpans.end(), beat,
                [](double b, const auto& span) { return b < span.first; });
            *present = left != 0.0f || right != 0.0f
                || (upper != lane.audioSpans.begin() && beat < std::prev(upper)->second);
        }
        return {left, right};
    }

private:
    double secondsAt(double beat) const noexcept {
        if (tempo.observations().empty()) return beat * 60.0 / bpm;
        return tempo.secondsAt(beat);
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
