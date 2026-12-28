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
    int latency() const noexcept { return engine.latency(); }
    std::array<float, 2> process(float left, float right, const CreativeSettings& params) noexcept {
        using P = CreativeParameter;
        const auto value = [&](P p) {
            const auto& d = creativeParameters[size_t(p)];
            return std::isfinite(params[p]) ? std::clamp(params[p], d.min, d.max) : d.initial;
        };
        const auto index = [&](P p) { return unsigned(value(p) + .5f); };
        // Retune drives the sample-by-sample glide. All other controls are
        // consumed only by detect(), so sample them on that exact frame.
        if (engine.detectsNextSample()) {
            settings.holdCents = value(P::tuneHold);
            settings.amount = value(P::tuneAmount);
            settings.flex = value(P::tuneFlex);
            settings.humanize = value(P::tuneHumanize);
            settings.referenceHz = value(P::tuneReference);
            settings.transpose = value(P::tuneTranspose);
            settings.notes = tuneMask(index(P::tuneKey), index(P::tuneScale), index(P::tuneMask));
            settings.impact = value(P::tuneImpact);
            settings.tailMs = value(P::tuneTail);
        }
        settings.retuneMs = value(P::tuneRetune);
        return engine.processStereo(left, right, settings);
    }
    float pitch() const noexcept { return engine.detectedPitch(); }
    float ratio() const noexcept { return engine.ratio(); }
private:
    heaven::Tune engine;
    heaven::TuneSettings settings;
    int rate = 48000;
};
}
