#pragma once
#include "TuneEffect.h"
#include <atomic>
#include <memory>
#include <vector>

namespace vocalstack {
struct AlignTuneSnapshot {
    CreativeSettings settings;
    float mix = 1.f;
};

inline bool renderAlignTune(std::vector<float>& left, std::vector<float>& right, unsigned rate,
                            const AlignTuneSnapshot& preset, const std::atomic<bool>& cancel) {
    if (left.size() != right.size() || rate == 0) return false;
    const auto mix = std::clamp(preset.mix, 0.f, 1.f);
    if (mix == 0.f) return !cancel.load();
    auto tune = std::make_unique<TuneEffect>();
    tune->prepare(int(rate));
    const auto latency = size_t(tune->latency());
    const auto samples = left.size();
    const auto finite = [](float sample) { return std::isfinite(sample) ? sample : 0.f; };
    // Future input has not been overwritten. Advance through the latency tail
    // so the corrected output starts at sample zero and keeps the original size.
    for (size_t i = 0; i < samples + latency; ++i) {
        if ((i & 255) == 0 && cancel.load()) return false;
        const auto wet = tune->process(i < samples ? finite(left[i]) : 0.f,
                                       i < samples ? finite(right[i]) : 0.f, preset.settings);
        if (i < latency) continue;
        const auto output = i - latency;
        left[output] = std::lerp(finite(left[output]), finite(wet[0]), mix);
        right[output] = std::lerp(finite(right[output]), finite(wet[1]), mix);
    }
    return !cancel.load();
}
}
