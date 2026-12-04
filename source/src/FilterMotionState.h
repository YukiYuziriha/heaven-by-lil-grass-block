#pragma once

#include "FilterMotion.h"
#include <atomic>
#include <type_traits>

namespace vocalstack {

// Fixed field order for preset serialization and the control-to-audio mailbox.
using FilterMotionFields = std::array<float, 5 + 9 * (3 + 7)>;

template <typename State, typename Field>
void visitFilterMotion(State& s, Field&& field) {
    field(s.keytrack, false, true); field(s.audioPitch, false, true);
    field(s.keytrackPerBand, false, true); field(s.envelopePerBand, false, true);
    field(s.offset, -36.f, 36.f);
    const auto track = [&](auto& t) {
        field(t.enabled, false, true); field(t.offset, -36.f, 36.f); field(t.tracking, 0.f, 200.f);
    };
    const auto envelope = [&](auto& e) {
        field(e.enabled, false, true); field(e.amount, -36.f, 36.f);
        field(e.attack, 0.f, 10000.f); field(e.hold, 0.f, 10000.f); field(e.decay, 0.f, 10000.f);
        field(e.sustain, 0.f, 100.f); field(e.release, 0.f, 10000.f);
    };
    track(s.track); envelope(s.envelope);
    for (size_t i = 0; i < s.bandTracks.size(); ++i) {
        track(s.bandTracks[i]); envelope(s.bandEnvelopes[i]);
    }
}

inline FilterMotionFields packFilterMotion(const FilterMotionSettings& s) {
    FilterMotionFields values{};
    size_t i = 0;
    visitFilterMotion(s, [&](const auto& value, auto, auto) { values[i++] = float(value); });
    return values;
}

inline FilterMotionSettings unpackFilterMotion(const FilterMotionFields& values) {
    FilterMotionSettings s;
    size_t i = 0;
    visitFilterMotion(s, [&](auto& field, auto lo, auto hi) {
        const auto value = values[i++];
        if (std::isfinite(value)) {
            using T = decltype(lo);
            if constexpr (std::is_same_v<T, bool>) field = value >= .5f;
            else field = std::clamp(value, lo, hi);
        }
    });
    return s;
}

class FilterMotionMailbox {
public:
    // Writers are serialized by the processor control lock. The reader keeps
    // its prior complete snapshot if an edit overlaps the audio callback.
    void publish(const FilterMotionFields& values) noexcept {
        sequence.fetch_add(1);
        for (size_t i = 0; i < values.size(); ++i) fields[i].store(values[i]);
        sequence.fetch_add(1);
    }

    bool read(FilterMotionSettings& out, unsigned& revision) const noexcept {
        const auto before = sequence.load();
        if (before == revision || (before & 1u)) return false;
        FilterMotionFields values{};
        for (size_t i = 0; i < values.size(); ++i) values[i] = fields[i].load();
        if (before != sequence.load()) return false;
        out = unpackFilterMotion(values);
        revision = before;
        return true;
    }
private:
    static_assert(std::atomic<float>::is_always_lock_free && std::atomic<unsigned>::is_always_lock_free);
    std::array<std::atomic<float>, FilterMotionFields{}.size()> fields{};
    std::atomic<unsigned> sequence{0};
};

class FilterMotionEnvelopeMailbox {
public:
    void publish(const FilterMotionEnvelopeSnapshot& snapshot) noexcept {
        if (snapshot == last) return;
        last = snapshot;
        const std::array values{float(snapshot.stage), snapshot.level, snapshot.stageElapsedMs,
            snapshot.noteElapsedMs, snapshot.attackStartLevel, snapshot.releaseStartLevel, snapshot.releaseStartMs};
        sequence.fetch_add(1);
        for (size_t i = 0; i < fields.size(); ++i) fields[i].store(values[i]);
        trigger.store(snapshot.trigger);
        sequence.fetch_add(1);
    }

    FilterMotionEnvelopeSnapshot read() const noexcept {
        for (int attempt = 0; attempt < 2; ++attempt) {
            const auto before = sequence.load();
            if (before & 1u) continue;
            std::array<float, 7> values{};
            for (size_t i = 0; i < fields.size(); ++i) values[i] = fields[i].load();
            const auto event = trigger.load();
            if (before == sequence.load())
                return {FilterMotionEnvelopeStage(int(values[0])), values[1], values[2], values[3], values[4], values[5], values[6], event};
        }
        return {};
    }
private:
    FilterMotionEnvelopeSnapshot last; // Audio-thread writer; reset runs only with audio quiescent.
    std::array<std::atomic<float>, 7> fields{};
    std::atomic<unsigned> sequence{0}, trigger{0};
};

} // namespace vocalstack
