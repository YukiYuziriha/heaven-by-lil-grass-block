#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace vocalstack {

enum class VolumeMatchStatus { off, learning, matched };
struct VolumeMatchSnapshot {
    VolumeMatchStatus status = VolumeMatchStatus::off;
    float trimDb = 0;
    bool hasTrim = false;
};

namespace volume_match {
// Pack the request serial and payload into one lock-free word. Relearn keeps
// the old trim audible until a valid measurement can replace it.
inline constexpr float relearn = std::numeric_limits<float>::quiet_NaN();
inline constexpr float clear = std::numeric_limits<float>::infinity();
inline constexpr float maximumBoostDb = 12.f;
inline constexpr float maximumCutDb = 24.f;
inline uint64_t command(uint64_t previous, float seed) noexcept {
    const auto serial = ((previous >> 32) % 0x1fffffffu) + 1;
    return (serial << 32) | std::bit_cast<uint32_t>(seed);
}
inline float payload(uint64_t word) noexcept { return std::bit_cast<float>(uint32_t(word)); }
inline uint64_t pack(uint64_t request, const VolumeMatchSnapshot& state) noexcept {
    return ((request >> 32) << 35) | (uint64_t(state.hasTrim) << 34)
        | (uint64_t(state.status) << 32) | std::bit_cast<uint32_t>(state.trimDb);
}
inline VolumeMatchSnapshot unpack(uint64_t word) noexcept {
    return {static_cast<VolumeMatchStatus>((word >> 32) & 3u), payload(word), bool((word >> 34) & 1u)};
}
} // namespace volume_match

// Audio-owned, with no signal history buffers. Independent of host block size.
// Measure groups of 100 ms, then make one decision for the entire learning pass.
class FixedVolumeMatch {
public:
    enum class Profile { ordinary, dynamics, diffuse };

    void prepare(double rate) noexcept {
        window = std::max(8, int(rate * .1));
        fadeSamples = std::max(1, int(rate * .020));
        invalidateWindow();
        current = target = 1.f;
        remaining = 0;
        engaged = false;
    }

    void configure(bool enabled, uint64_t request) noexcept {
        if (request != lastRequest) {
            lastRequest = request;
            const float seed = volume_match::payload(request);
            if (!std::isnan(seed)) {
                setTrim(std::isfinite(seed) ? seed : 0.f);
                hasTrim = std::isfinite(seed);
                needsMatch = !hasTrim;
            } else needsMatch = true;
            invalidateWindow();
        }
        if (enabled != engaged) {
            engaged = enabled;
            if (!enabled) invalidateWindow();
        }
    }

    float process(float inL, float inR, float outL, float outR, bool enabled, bool eligible,
                  Profile profile, float exactGain = -1.f, int onsetSamples = 0) noexcept {
        if (!enabled && current == 1.f && target == 1.f) return 1.f;
        bool learned = false;
        if (enabled && needsMatch && eligible) {
            if (exactGain >= minimumRatio && std::isfinite(exactGain)) {
                setTrim(float(-20. * std::log10(exactGain)));
                needsMatch = false;
            } else if (exactGain < 0.f) {
                observe(power(inL, inR), power(outL, outR), profile, onsetSamples);
            }
            learned = !needsMatch;
        }
        if (!eligible && needsMatch) invalidateWindow();
        const float wanted = enabled ? heldGain : 1.f;
        if (wanted != target) {
            target = wanted;
            remaining = fadeSamples;
            increment = (target - current) / float(remaining);
            // An automatic change must not move the gain on an unexcited tail.
            sourceFade = learned && exactGain < 0.f;
        }
        if (remaining && (!sourceFade || (eligible && power(inL, inR) >= minimumPower))) {
            current += increment;
            if (--remaining == 0) current = target;
        }
        return current;
    }

    bool isRamping() const noexcept { return current != 1.f || remaining != 0; }

    VolumeMatchSnapshot snapshot() const noexcept {
        return {engaged ? (needsMatch ? VolumeMatchStatus::learning : VolumeMatchStatus::matched)
                        : VolumeMatchStatus::off, trimDb, hasTrim};
    }
    uint64_t packedSnapshot() const noexcept { return volume_match::pack(lastRequest, snapshot()); }

private:
    static constexpr double minimumPower = 1.e-6; // -60 dBFS RMS
    static constexpr float minimumRatio = .25118864f; // -12 dB; never undo a mute
    static double power(float l, float r) noexcept { return .5 * (double(l) * l + double(r) * r); }
    void setTrim(float db) noexcept {
        trimDb = std::clamp(db, -volume_match::maximumCutDb, volume_match::maximumBoostDb);
        heldGain = std::pow(10.f, trimDb * .05f);
        hasTrim = true;
    }
    void invalidateWindow() noexcept {
        frames = sourceFrames = 0;
        windows = warmupWindows = 0;
        inPower = outPower = totalIn = totalOut = 0;
        minRatio = maxRatio = 0;
    }
    void observe(double input, double output, Profile profile, int onsetSamples) noexcept {
        if (!std::isfinite(input) || !std::isfinite(output)) { invalidateWindow(); return; }
        const bool diffuse = profile == Profile::diffuse;
        if (input >= minimumPower) {
            ++sourceFrames;
            inPower += input;
            outPower += output;
        }
        if (++frames < window) return;
        const int occupancy = diffuse ? 85 : 30;
        if (int64_t(sourceFrames) * 100 < int64_t(window) * occupancy
           ) {
            invalidateWindow();
            return;
        }
        // Do not measure a short dry-only passage before a long audible tap.
        // A fresh learning pass needs source throughout the onset allowance.
        if (warmupWindows < onsetSamples / window) {
            ++warmupWindows;
            frames = sourceFrames = 0;
            inPower = outPower = 0;
            return;
        }
        if (outPower < minimumPower * sourceFrames || outPower < inPower * minimumRatio * minimumRatio) {
            invalidateWindow();
            return;
        }
        const double ratio = outPower / inPower;
        minRatio = windows == 0 ? ratio : std::min(minRatio, ratio);
        maxRatio = windows == 0 ? ratio : std::max(maxRatio, ratio);
        if (diffuse && maxRatio > minRatio * 2.0) { invalidateWindow(); return; }
        totalIn += inPower;
        totalOut += outPower;
        frames = sourceFrames = 0;
        inPower = outPower = 0;
        if (++windows < (diffuse ? 10 : profile == Profile::dynamics ? 15 : 4)) return;
        setTrim(float(10. * std::log10(totalIn / totalOut)));
        needsMatch = false;
        invalidateWindow();
    }

    int window = 4800, fadeSamples = 960, remaining = 0;
    int frames = 0, sourceFrames = 0, windows = 0, warmupWindows = 0;
    double inPower = 0, outPower = 0, totalIn = 0, totalOut = 0, minRatio = 0, maxRatio = 0;
    float trimDb = 0.f, heldGain = 1.f, current = 1.f, target = 1.f, increment = 0.f;
    uint64_t lastRequest = 0;
    bool needsMatch = true, hasTrim = false, engaged = false, sourceFade = false;
};

} // namespace vocalstack
