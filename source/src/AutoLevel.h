#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace vocalstack {
struct AutoLevelSettings {
    float targetDb = -18, averageMs = 3000, responseMs = 1000, toleranceDb = 1;
    float amount = 100, maxBoostDb = 6, maxCutDb = 12;
    bool manualActivity = false;
    float activityThresholdDb = -55, outputTrimDb = 0;
    bool operator==(const AutoLevelSettings&) const = default;
};
enum class AutoLevelStatus { waiting, tracking, withinTarget, holding, silence, limited };
struct AutoLevelSnapshot {
    float correctionDb = 0;
    AutoLevelStatus status = AutoLevelStatus::waiting;
};

class AutoLevel {
public:
    void prepare(double sampleRate) noexcept {
        rate = std::isfinite(sampleRate) ? std::clamp(sampleRate, 8000., 384000.) : 48000.;
        tickSize = int(std::round(rate * .01));
        trimStep = coefficient(20);
        loudReleaseStep = coefficient(100);
        quietReleaseStep = coefficient(350);
        refreshTiming();
        reset();
    }
    void reset() noexcept {
        clearHistory();
        sampleCount = activeTicks = quietTicks = loudReturnTicks = 0;
        power = fastPower = 0;
        peak = recentPeak = priorPeak = olderPeak = 0;
        priorFastDb = -120; decayTicks = loudTicks = 0; hadSignal = false;
        requested = applied = trim = 0; active = false; status = AutoLevelStatus::waiting;
    }
    void setSettings(const AutoLevelSettings& settings) noexcept {
        if (settings == params) return;
        const auto safe = [](float v, float lo, float hi, float fallback) {
            return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
        };
        const bool timingChanged = settings.responseMs != params.responseMs;
        params = {safe(settings.targetDb,-60,0,-18), safe(settings.averageMs,10,30000,3000),
                  safe(settings.responseMs,10,10000,1000), safe(settings.toleranceDb,0,12,1),
                  safe(settings.amount,0,100,100), safe(settings.maxBoostDb,0,36,6),
                  safe(settings.maxCutDb,0,60,12), settings.manualActivity,
                  safe(settings.activityThresholdDb,-90,-20,-55), safe(settings.outputTrimDb,-24,24,0)};
        if (timingChanged) refreshTiming();
    }
    std::array<float, 2> process(float left, float right) noexcept {
        if (!std::isfinite(left)) left = 0;
        if (!std::isfinite(right)) right = 0;
        power += (double(left) * left + double(right) * right) * .5;
        peak = std::max({peak, std::abs(left), std::abs(right)});
        if (++sampleCount == tickSize) {
            update(power / tickSize, peak);
            sampleCount = 0; power = 0; peak = 0;
        }
        const float target = params.amount == 0 ? 0.f : std::clamp(requested, -params.maxCutDb, params.maxBoostDb);
        float change = (target - applied) * (target < applied ? cutStep : boostStep);
        if (applied > 0 && target <= 0) {
            // Retract boost toward unity only; new attenuation uses the normal response.
            if (loudReturnTicks >= loudReturnBins) change = std::min(change, -applied * loudReleaseStep);
            else if (quietTicks >= retireBoostBins) change = std::min(change, -applied * quietReleaseStep);
        }
        applied += change;
        trim += (params.outputTrimDb - trim) * trimStep;
        const float gain = std::exp((applied + trim) * .11512925465f);
        return {left * gain, right * gain};
    }
    AutoLevelSnapshot snapshot() const noexcept { return {applied, status}; }

private:
    struct Bin { double power = 0; bool valid = false; };
    static constexpr size_t capacity = 3000;
    static constexpr int loudReturnBins = 5, retireBoostBins = 150;
    void clearHistory() noexcept {
        position = count = windowBins = stored = 0;
        sum = 0;
    }
    float coefficient(float ms) const noexcept { return float(-std::expm1(-1000. / (rate * ms))); }
    void refreshTiming() noexcept {
        cutStep = coefficient(params.responseMs);
        boostStep = coefficient(std::max(35.f, params.responseMs * 1.5f));
    }
    static float decibels(double power) noexcept { return float(10. * std::log10(std::max(1.e-12, power))); }
    void push(Bin bin) noexcept {
        const size_t width = std::clamp<size_t>(size_t(std::round(params.averageMs * rate / (1000. * tickSize))), 1, capacity);
        if (width != windowBins) {
            // Bounded rebuild only when the quantized averaging window changes.
            sum = 0; count = 0; windowBins = width;
            for (size_t age = 1; age <= std::min(width, stored); ++age) {
                const auto& b = history[(position + capacity - age) % capacity];
                if (b.valid) { sum += b.power; ++count; }
            }
        }
        const auto& outgoing = history[(position + capacity - width) % capacity];
        if (stored >= width && outgoing.valid) { sum -= outgoing.power; --count; }
        history[position] = bin;
        if (bin.valid) { sum += bin.power; ++count; }
        if (count == 0) sum = 0;
        position = (position + 1) % capacity;
        stored = std::min(stored + 1, capacity);
    }
    void update(double energy, float peakNow) noexcept {
        const float floor = params.manualActivity ? params.activityThresholdDb : -55.f;
        const float level = decibels(energy);
        fastPower += (energy - fastPower) * (energy > fastPower ? .45 : .18);
        const float fastDb = decibels(fastPower);
        // Qualify peak headroom over three bins so a click or short plosive
        // doesn't duck the correction for the following syllable.
        recentPeak = std::max(std::min({peakNow, priorPeak, olderPeak}), recentPeak * .98f);
        olderPeak = priorPeak;
        priorPeak = peakNow;
        const bool audible = level > floor + (active ? -3.f : 0.f);
        activeTicks = audible ? std::min(activeTicks + 1, 20) : 0;
        if (activeTicks >= 5) active = true;
        if (!audible) active = false;
        const float loudDb = params.targetDb + params.toleranceDb;
        loudReturnTicks = audible && level > loudDb && fastDb > loudDb
            ? std::min(loudReturnTicks + 1, loudReturnBins) : 0;
        const double oldAverage = count ? sum / count : energy;
        // Require sustained falling energy before protecting a decay, not merely a quiet syllable.
        if (fastDb < priorFastDb - .06f && fastDb < decibels(oldAverage) - 3.f)
            decayTicks = std::min(decayTicks + 1, 20);
        else decayTicks = std::max(0, decayTicks - 1);
        priorFastDb = fastDb;
        // An isolated high-energy bin must not dominate several seconds of quiet vocal.
        // A real level step can enter the measurement after 40 ms of sustained evidence.
        loudTicks = count && energy > oldAverage * 8 ? std::min(loudTicks + 1, 4) : 0;
        push({loudTicks > 0 && loudTicks < 4 ? oldAverage * 8 : energy, active});
        if (!active) {
            if (!audible) {
                quietTicks = std::min(quietTicks + 1, 300);
                if (quietTicks == 1) requested = applied;
                if (quietTicks == retireBoostBins) clearHistory();
                if (quietTicks >= retireBoostBins) requested = std::min(requested, 0.f);
            }
            status = audible ? AutoLevelStatus::waiting : hadSignal && quietTicks <= 50 ? AutoLevelStatus::holding : AutoLevelStatus::silence;
            return;
        }
        quietTicks = 0; hadSignal = true;
        const bool loudReturn = loudReturnTicks >= loudReturnBins;
        if (count < std::min<size_t>(windowBins, 12)) {
            if (loudReturn) requested = std::min(requested, 0.f);
            status = AutoLevelStatus::waiting;
            return;
        }
        const float error = params.targetDb - decibels(sum / count);
        const float over = std::max(0.f, std::abs(error) - params.toleranceDb);
        const float desired = std::copysign(over, error) * (params.amount * .01f);
        float next = std::clamp(desired, -params.maxCutDb, params.maxBoostDb);
        // Remove carried boost on a sustained loud return even while the long average catches up.
        if (loudReturn) next = std::min(0.f, next);
        if (decayTicks >= 7) next = std::min(next, requested);
        if (next > 0) {
            const float headroom = std::max(0.f, -2.f - decibels(double(recentPeak) * recentPeak) - std::max(0.f, params.outputTrimDb));
            next = std::min(next, headroom);
        }
        status = std::abs(next - desired) > .05f ? AutoLevelStatus::limited
                  : over <= 0 ? AutoLevelStatus::withinTarget : AutoLevelStatus::tracking;
        requested = next;
    }
    AutoLevelSettings params;
    std::array<Bin, capacity> history{};
    size_t position = 0, count = 0, windowBins = 0, stored = 0;
    double rate = 48000, sum = 0, power = 0, fastPower = 0;
    int tickSize = 480, sampleCount = 0, activeTicks = 0, quietTicks = 0, decayTicks = 0, loudTicks = 0, loudReturnTicks = 0;
    float peak = 0, recentPeak = 0, priorPeak = 0, olderPeak = 0, priorFastDb = -120;
    float requested = 0, applied = 0, trim = 0, cutStep = 1, boostStep = 1, trimStep = 1;
    float loudReleaseStep = 1, quietReleaseStep = 1;
    bool active = false, hadSignal = false;
    AutoLevelStatus status = AutoLevelStatus::waiting;
};
}
