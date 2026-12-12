#pragma once
#include "CreativeEffects.h"
#include "Tune.h"

namespace vocalstack {
inline unsigned tuneMask(unsigned key, unsigned scale, unsigned custom) noexcept {
    // Relative to the selected root, C in bit zero.
    constexpr unsigned masks[] = {4095, 0xab5, 0x5ad, 0x9ad};
    const unsigned bits = scale < 4 ? masks[scale] : custom;
    return ((bits << key) | (bits >> (12-key))) & 4095;
}

class TuneEffect {
public:
    void prepare(int sampleRate) { rate = sampleRate; reset(); }
    void reset() { engine.prepare(rate); }
    std::array<float, 2> process(float left, float right, const CreativeSettings& params) noexcept {
        using P = CreativeParameter;
        const auto value = [&](P p) {
            const auto& d = creativeParameters[size_t(p)];
            return std::isfinite(params[p]) ? std::clamp(params[p], d.min, d.max) : d.initial;
        };
        const auto index = [&](P p) { return unsigned(value(p) + .5f); };
        const heaven::TuneSettings settings{
            value(P::tuneRetune), value(P::tuneHold), value(P::tuneAmount), value(P::tuneFlex),
            value(P::tuneHumanize), value(P::tuneReference), value(P::tuneTranspose),
            tuneMask(index(P::tuneKey), index(P::tuneScale), index(P::tuneMask)),
            value(P::tuneImpact), value(P::tuneTail)};
        return engine.processStereo(left, right, settings);
    }
    float pitch() const noexcept { return engine.detectedPitch(); }
    float ratio() const noexcept { return engine.ratio(); }
private:
    heaven::Tune engine;
    int rate = 48000;
};
}
