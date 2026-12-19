#pragma once

#include <array>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include "AutoLevel.h"
#include "UtilityTelemetry.h"

namespace vocalstack {

struct FxMonitorFrame {
    static constexpr size_t sampleCount = 2048;
    static constexpr size_t historyCount = 128;
        static constexpr size_t gainReductionHistoryCount = 200;
        std::array<float, gainReductionHistoryCount> gainReductionHistory{};
        size_t gainReductionHistoryUsed = 0, gainReductionHistoryBinSamples = 960;
        bool hasGainReduction = false;
        UtilityHistorySnapshot utilityHistory{};
    // Latest controller state, before Mix and trim. For measured post-Mix gain
    // and RMS, read utilityHistory instead of treating correction as reduction.
    std::optional<AutoLevelSnapshot> autoLevel;
    // 20 ms stereo-union extrema and stereo power, before the slot Mix.
    struct HistoryBin {
        float inputMin = 0, inputMax = 0, wetMin = 0, wetMax = 0;
        float inputRms = 0, wetRms = 0;
        float inputPitch = 0, pitchRatio = 1;

    };
    std::array<HistoryBin, historyCount> history{};
    size_t historyUsed = 0;
    uint64_t historySamples = 0;
    size_t historyBinSamples = 960;
    using StereoWindow = std::array<std::array<float, sampleCount>, 2>;
    StereoWindow input{}, output{};
    // Actual crossover ports or Harmonics H2–H5 deltas after slot Mix, oldest first like input.
    std::array<StereoWindow, 4> bandSamples{};
    // Linear amplitude RMS: sqrt(mean((L*L + R*R)/2)), over this window.
    // Crossover bypass has one full-band port, unused entries zero.
    std::array<float, 4> bandRms{};
    float harmonicsPitchHz = 0, harmonicsBand1CutoffHz = 0;
    float wetRms = 0; // Measured creative FX: processed wet signal before slot blend.
    bool hasWet = false;
    // Left channel, sample-aligned with input[0]. Quantizer/hold output before LPF and Mix.
    std::array<float, sampleCount> crusherHeldLeft{};
    bool hasCrusherHold = false;
    double sampleRate = 48000;
    uint32_t nodeId = 0;
    int bandCount = 0, nodeKind = -1;
    float gainReductionDb = 0;
    uint64_t sequence = 0, epoch = 0;
};

// One audio producer, concurrent bounded snapshot readers. All large storage is
// heap allocated at construction, never in process/capture/read. Retain/release
// only change requests; no GUI thread reads or destroys live DSP state.
// Requests are polled every 64 samples; publication targets 30 Hz after a full
// 2048-sample warmup (overlapping windows at low rates, never decimated). Reads
// fail immediately when the last retain is released; a new subscription cannot
// reuse an old generation. Plan/reset/rate changes also require a fresh window.
class FxMonitor {
public:
    static constexpr size_t slotCount = 16;
    void setGainReduction(size_t slot, float db) noexcept {
        if (slot < slotCount) reductions[slot].store(std::isfinite(db) ? std::clamp(db, 0.f, 240.f) : 0.f, std::memory_order_relaxed);
    }
    float gainReduction(size_t slot) const noexcept {
        return slot < slotCount ? reductions[slot].load(std::memory_order_relaxed) : 0.f;
    }
    FxMonitor() : slots(std::make_unique<std::array<Slot, slotCount>>()) {}
    FxMonitor(const FxMonitor&) = delete;
    FxMonitor& operator=(const FxMonitor&) = delete;

    void retain(size_t slot) noexcept {
        if (slot >= slotCount) return;
        auto& request = (*slots)[slot].request;
        auto old = request.load(std::memory_order_relaxed);
        for (;;) {
            const auto count = uint32_t(old);
            if (count == std::numeric_limits<uint32_t>::max()) return;
            const auto next = count == 0 ? ((old + (uint64_t{1} << 32)) | 1) : old + 1;
            if (request.compare_exchange_weak(old, next, std::memory_order_release,
                                              std::memory_order_relaxed)) return;
        }
    }
    void release(size_t slot) noexcept {
        if (slot >= slotCount) return;
        auto& request = (*slots)[slot].request;
        auto old = request.load(std::memory_order_relaxed);
        while (uint32_t(old) != 0)
            if (request.compare_exchange_weak(old, old - 1, std::memory_order_release,
                                              std::memory_order_relaxed)) return;
    }
    // On false, callers must clear their display; out is unspecified. Sequence
    // increases per slot across subscriptions/resets; nodeId uses routing IDs.
    bool read(size_t slot, FxMonitorFrame& out) const noexcept {
        if (slot >= slotCount) return false;
        auto& s = (*slots)[slot];
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto request = s.request.load(std::memory_order_acquire);
            if (uint32_t(request) == 0) return false;
            const auto token = s.latest.load(std::memory_order_acquire);
            if (token == 0) return false;
            auto& b = s.buffers[(token & 3) - 1];
            int free = 0;
            if (!b.owner.compare_exchange_strong(free, 1, std::memory_order_acquire,
                                                 std::memory_order_relaxed)) continue;
            // Ownership prevents ALL concurrent plain payload access by writers.
            bool valid = s.latest.load(std::memory_order_acquire) == token
                && b.generation == (request >> 32);
            if (valid) out = b.frame;
            valid = valid && s.latest.load(std::memory_order_acquire) == token
                && s.request.load(std::memory_order_acquire) == request;
            b.owner.store(0, std::memory_order_release);
            if (valid) return true;
        }
        return false;
    }

    // Audio/quiescent thread only, including setter/prepare/reset/plan changes.
    // Invalidate immediately, retaining UI subscriptions and monotonic sequences.
    void reset(double sampleRate) noexcept {
        rate = sampleRate;
        poll = 0;
        for (auto& x : reductions) x.store(0, std::memory_order_relaxed);
        interval = size_t(std::max(1.0, sampleRate / 30.0));
        historyInterval = size_t(std::max(1.0, std::round(sampleRate * .020)));
        for (auto& s : *slots) {
            s.latest.store(0, std::memory_order_release);
            ++s.epoch;
            s.generation = 0;
            s.enabled = false;
            clearHistory(s);
            s.used = s.position = s.elapsed = 0;
        }
    }
    void beginSample() noexcept {
        if (poll++ % 64 != 0) return;
        for (auto& s : *slots) {
            const auto request = s.request.load(std::memory_order_acquire);
            const bool enabled = uint32_t(request) != 0;
            const auto generation = request >> 32;
            if (enabled != s.enabled || generation != s.generation) {
                s.latest.store(0, std::memory_order_release);
                ++s.epoch;
                s.used = s.position = s.elapsed = 0;
                clearHistory(s);
                s.generation = generation;
                s.enabled = enabled;
            }
        }
    }
    bool capturing(size_t slot) const noexcept {
        return slot < slotCount && (*slots)[slot].enabled;
    }
    void capture(size_t slot, uint32_t nodeId, float inL, float inR,
                 float outL, float outR, int bandCount,
                 const std::array<std::array<float, 2>, 4>& bands,
                                  bool hasWet = false, float wetL = 0, float wetR = 0,
                                  int nodeKind = -1, bool hasGainReduction = false,
                                  UtilityDynamicsSnapshot utilityDynamics = {}, bool hasUtilityDynamics = false,
                                  std::optional<float> crusherHeldLeft = {},
                                  const std::optional<AutoLevelSnapshot>& autoLevel = std::nullopt,
                                  float pitch = 0, float ratio = 1,
                                  float harmonicsPitchHz = 0, float harmonicsBand1CutoffHz = 0) noexcept {
        if (slot >= slotCount) return;
        auto& s = (*slots)[slot];
        if (!s.enabled) return;
        s.staging.harmonicsPitchHz = harmonicsPitchHz;
        s.staging.harmonicsBand1CutoffHz = harmonicsBand1CutoffHz;
        const bool hasCrusherHold = crusherHeldLeft && std::isfinite(*crusherHeldLeft);
        if (s.staging.nodeId != nodeId || s.staging.bandCount != bandCount || s.staging.hasWet != hasWet
                    || s.staging.nodeKind != nodeKind || s.staging.hasGainReduction != hasGainReduction
                    || s.hasUtilityDynamics != hasUtilityDynamics || s.staging.hasCrusherHold != hasCrusherHold) {
            s.latest.store(0, std::memory_order_release);
            ++s.epoch;
            s.used = s.position = s.elapsed = 0;
            clearHistory(s);
            s.staging.nodeId = nodeId;
            s.staging.bandCount = bandCount;
        }
        s.staging.hasWet = hasWet;
        s.staging.hasCrusherHold = hasCrusherHold;
        s.staging.nodeKind = nodeKind;
        s.staging.hasGainReduction = hasGainReduction;
        s.staging.gainReductionDb = hasGainReduction ? gainReduction(slot) : 0;
        s.hasUtilityDynamics = hasUtilityDynamics;
        s.staging.autoLevel = autoLevel;
        if (hasGainReduction) {
            s.reductionPeak = std::max(s.reductionPeak, s.staging.gainReductionDb);
            if (++s.reductionSamples == historyInterval) {
                s.reductionHistory[s.reductionPosition] = s.reductionPeak;
                s.reductionPosition = (s.reductionPosition + 1) % FxMonitorFrame::gainReductionHistoryCount;
                s.reductionUsed = std::min(s.reductionUsed + 1, FxMonitorFrame::gainReductionHistoryCount);
                s.reductionSamples = 0; s.reductionPeak = 0;
            }
        }
        if (hasUtilityDynamics) s.utilityHistory.push(inL, inR, outL, outR, utilityDynamics);
        if (hasWet) {
            auto& bin = s.partial;

            bin.inputMin = std::min({bin.inputMin, inL, inR});
            bin.inputMax = std::max({bin.inputMax, inL, inR});
            bin.wetMin = std::min({bin.wetMin, wetL, wetR});
            bin.wetMax = std::max({bin.wetMax, wetL, wetR});
            s.inputPower += (double(inL) * inL + double(inR) * inR) * .5;
            s.wetPower += (double(wetL) * wetL + double(wetR) * wetR) * .5;
            if (++s.partialSamples == historyInterval) {
                bin.inputPitch = pitch; bin.pitchRatio = ratio;
                bin.inputRms = float(std::sqrt(s.inputPower / historyInterval));
                bin.wetRms = float(std::sqrt(s.wetPower / historyInterval));
                s.staging.history[s.historyPosition] = bin;
                s.historyPosition = (s.historyPosition + 1) % FxMonitorFrame::historyCount;
                s.staging.historyUsed = std::min(s.staging.historyUsed + 1, FxMonitorFrame::historyCount);
                s.staging.historySamples += historyInterval;
                s.partial = {}; s.partialSamples = 0; s.inputPower = s.wetPower = 0;
            }
        }
        const auto p = s.position;
        if (hasCrusherHold) s.staging.crusherHeldLeft[p] = *crusherHeldLeft;
        s.staging.input[0][p] = inL; s.staging.input[1][p] = inR;
        s.staging.output[0][p] = outL; s.staging.output[1][p] = outR;
        for (size_t b = 0; b < bands.size() && int(b) < bandCount; ++b) {
            s.staging.bandSamples[b][0][p] = bands[b][0];
            s.staging.bandSamples[b][1][p] = bands[b][1];
        }
        if (hasWet) s.wetPowers[p] = (double(wetL) * wetL + double(wetR) * wetR) * .5;
        s.position = (p + 1) % FxMonitorFrame::sampleCount;
        s.used = std::min(s.used + 1, FxMonitorFrame::sampleCount);
        ++s.elapsed;
        if (s.used != FxMonitorFrame::sampleCount || s.elapsed < interval) return;
        s.elapsed = 0;
        publish(s);
    }

private:
    std::array<std::atomic<float>, slotCount> reductions{};
    struct Buffer {
        // 0=unowned, -1=writer, 1=reader. Nobody waits for an owner.
        std::atomic<int> owner{0};
        FxMonitorFrame frame;
        uint64_t generation = 0;
    };
    struct Slot {
        // High word is the subscription generation; low word is retain count.
        std::atomic<uint64_t> request{0}, latest{0};
        std::array<Buffer, 3> buffers;
        FxMonitorFrame staging;
        std::array<double, FxMonitorFrame::sampleCount> wetPowers{};
        uint64_t generation = 0, sequence = 0, epoch = 0;
        size_t used = 0, position = 0, elapsed = 0;
        bool enabled = false, hasUtilityDynamics = false;
        UtilityHistoryAccumulator utilityHistory;
        std::array<float, FxMonitorFrame::gainReductionHistoryCount> reductionHistory{};
        size_t reductionPosition = 0, reductionUsed = 0, reductionSamples = 0;
        float reductionPeak = 0;
        FxMonitorFrame::HistoryBin partial{};
        size_t partialSamples = 0, historyPosition = 0;
        double inputPower = 0, wetPower = 0;
    };
    void clearHistory(Slot& s) noexcept {
        s.utilityHistory.reset(rate);
        s.reductionHistory = {}; s.reductionPosition = s.reductionUsed = s.reductionSamples = 0;
        s.reductionPeak = 0;
        s.staging.history = {}; s.staging.historyUsed = 0; s.staging.historySamples = 0;
        s.partial = {}; s.partialSamples = s.historyPosition = 0;
        s.inputPower = s.wetPower = 0;
    }
    void publish(Slot& s) noexcept {
        const auto latest = s.latest.load(std::memory_order_relaxed);
        for (size_t i = 0; i < s.buffers.size(); ++i) {
            if ((latest & 3) == i + 1) continue;
            auto& b = s.buffers[i];
            int free = 0;
            if (!b.owner.compare_exchange_strong(free, -1, std::memory_order_acquire,
                                                 std::memory_order_relaxed)) continue;
            auto& frame = b.frame;
            // Ring windows are full-rate, oldest first. FFT belongs to the UI.
            const auto copy = [&](const auto& from, auto& to) {
                std::copy(from.begin() + s.position, from.end(), to.begin());
                std::copy(from.begin(), from.begin() + s.position,
                          to.begin() + (FxMonitorFrame::sampleCount - s.position));
            };
            for (size_t ch = 0; ch < 2; ++ch) {
                copy(s.staging.input[ch], frame.input[ch]);
                copy(s.staging.output[ch], frame.output[ch]);
            }
            frame.hasCrusherHold = s.staging.hasCrusherHold;
            if (frame.hasCrusherHold) copy(s.staging.crusherHeldLeft, frame.crusherHeldLeft);
            frame.bandRms = {};
            for (size_t band = 0; band < frame.bandSamples.size(); ++band) {
                if (int(band) >= s.staging.bandCount) {
                    if (int(band) < frame.bandCount) frame.bandSamples[band] = {};
                    continue;
                }
                const auto& samples = s.staging.bandSamples[band];
                for (size_t ch = 0; ch < samples.size(); ++ch)
                    copy(samples[ch], frame.bandSamples[band][ch]);
                double power = 0;
                for (size_t j = 0; j < FxMonitorFrame::sampleCount; ++j) {
                    const double left = samples[0][j], right = samples[1][j];
                    power += (left * left + right * right) * .5;
                }
                frame.bandRms[band] = float(std::sqrt(power / FxMonitorFrame::sampleCount));
            }
            // Same exclusive payload ownership as the full-rate windows: no
            // seqlock races, and the producer skips busy buffers rather than waits.
            frame.history = {};
            const auto used = s.staging.historyUsed;
            for (size_t j = 0; j < used; ++j)
                frame.history[FxMonitorFrame::historyCount - used + j] =
                    s.staging.history[(s.historyPosition + FxMonitorFrame::historyCount - used + j) % FxMonitorFrame::historyCount];
            frame.historyUsed = used;
            frame.historySamples = s.staging.historySamples;
            frame.historyBinSamples = historyInterval;
            frame.hasWet = s.staging.hasWet;
            frame.wetRms = 0;
            if (frame.hasWet) {
                double power = 0;
                for (auto x : s.wetPowers) power += x;
                frame.wetRms = float(std::sqrt(power / FxMonitorFrame::sampleCount));
            }
            frame.nodeId = s.staging.nodeId;
            frame.bandCount = s.staging.bandCount;
            frame.harmonicsPitchHz = s.staging.harmonicsPitchHz;
            frame.harmonicsBand1CutoffHz = s.staging.harmonicsBand1CutoffHz;
            frame.nodeKind = s.staging.nodeKind;
            frame.gainReductionDb = s.staging.gainReductionDb;
            frame.hasGainReduction = s.staging.hasGainReduction;
            frame.gainReductionHistory = {};
            frame.gainReductionHistoryUsed = s.reductionUsed;
            frame.gainReductionHistoryBinSamples = historyInterval;
            for (size_t j = 0; j < s.reductionUsed; ++j)
                frame.gainReductionHistory[FxMonitorFrame::gainReductionHistoryCount - s.reductionUsed + j] =
                    s.reductionHistory[(s.reductionPosition + FxMonitorFrame::gainReductionHistoryCount - s.reductionUsed + j) % FxMonitorFrame::gainReductionHistoryCount];
            frame.utilityHistory = s.hasUtilityDynamics ? s.utilityHistory.snapshot() : UtilityHistorySnapshot{};
            frame.autoLevel = s.staging.autoLevel;
            frame.sampleRate = rate;
            frame.sequence = ++s.sequence;
            frame.epoch = s.epoch;
            b.generation = s.generation;
            b.owner.store(0, std::memory_order_release);
            s.latest.store((frame.sequence << 2) | (i + 1), std::memory_order_release);
            return;
        }
    }
    static_assert(std::atomic<uint64_t>::is_always_lock_free
                  && std::atomic<int>::is_always_lock_free && std::atomic<float>::is_always_lock_free,
                  "FX telemetry requires lock-free snapshot ownership");
    std::unique_ptr<std::array<Slot, slotCount>> slots;
    double rate = 48000;
    size_t interval = 1600, poll = 0, historyInterval = 960;
};

} // namespace vocalstack
