#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace vocalstack {

class Multiband {
public:
    static constexpr int latencySamples = 512;
    using Bands = std::array<std::array<float, 2>, 3>;

private:
    static constexpr double pi = 3.14159265358979323846;
    static constexpr int updatePeriod = 64;
    static constexpr int ringSize = 2 * latencySamples + 1;
    static constexpr int radiusFor(int choice) noexcept {
        return choice == 2 ? 512 : choice == 1 ? 256 : 128;
    }
    static double validRate(double sr) noexcept {
        return std::isfinite(sr) && sr >= 8000 && sr <= 768000 ? sr : 48000;
    }

    struct Kernel {
        std::array<float, latencySamples + 1> taps{};
        int radius = 0;
        double cutoffHz = 0;

        void design(double hz, double rate, int newRadius) noexcept {
            radius = newRadius;
            cutoffHz = hz;
            const double w = 2 * pi * hz / rate;
            const double windowAngle = pi / (radius + 1);
            const double sincStep = 2 * std::cos(w), windowStep = 2 * std::cos(windowAngle);
            double sinPrev = 0, sinNow = std::sin(w);
            double cosPrev = 1, cosNow = .5 * windowStep;
            double dc = w / pi;
            taps[0] = float(dc);
            for (int k = 1; k <= radius; ++k) {
                // Centered Blackman window: .42 + .5 cos(a) + .08 cos(2a).
                const double tap = (.34 + cosNow * (.5 + .16 * cosNow)) * sinNow / (pi * k);
                taps[k] = float(tap);
                dc += 2 * tap;
                const double sinNext = sincStep * sinNow - sinPrev;
                const double cosNext = windowStep * cosNow - cosPrev;
                sinPrev = sinNow; sinNow = sinNext;
                cosPrev = cosNow; cosNow = cosNext;
            }
            for (int k = 0; k <= radius; ++k) taps[k] = float(taps[k] / dc);
            std::fill(taps.begin() + radius + 1, taps.end(), 0.f);
        }

        double gain(double omega) const noexcept {
            // Remove the common 512-sample phase before forming the complements.
            const double step = 2 * std::cos(omega);
            double prev = 1, current = .5 * step, result = taps[0];
            for (int k = 1; k <= radius; ++k) {
                result += 2. * taps[k] * current;
                const double next = step * current - prev;
                prev = current; current = next;
            }
            return result;
        }
    };

public:
    void prepare(double sampleRate) noexcept {
        rate = validRate(sampleRate);
        cutoffStep = -std::expm1(-updatePeriod / (rate * .025));
        reset();
    }
    void reset() noexcept {
        for (auto& channel : history) channel.fill(0.f);
        write = 0;
        remaining = 0;
        initialized = false;
    }
    static double cutoff(double hz, double sr, double fallback) noexcept {
        return std::clamp(std::isfinite(hz) ? hz : fallback, 10.0, std::max(10.0, sr * .45));
    }

    // Snapshot of the steady-state DSP, in output port order. Build once per
    // settings change and reuse across frequencies; no live audio state needed.
    class Response {
    public:
        Response(double sampleRate, double low, double high, int count, int slopeChoice = 0) noexcept
            : rate(validRate(sampleRate)), threeBands(count != 2) {
            const auto lo = cutoff(low, rate, 250);
            const auto radius = radiusFor(slopeChoice);
            lower.design(lo, rate, radius);
            if (threeBands) upper.design(std::max(lo, cutoff(high, rate, 4000)), rate, radius);
        }

        std::array<double, 3> magnitudes(double hz) const noexcept {
            const double omega = 2 * pi * (std::clamp(std::isfinite(hz) ? hz : 0., 0., rate * .5) / rate);
            const double lo = lower.gain(omega);
            if (!threeBands) return {std::abs(lo), std::abs(1 - lo), 0};
            const double hi = upper.gain(omega);
            return {std::abs(lo), std::abs(hi - lo), std::abs(1 - hi)};
        }

    private:
        double rate;
        bool threeBands;
        Kernel lower, upper;
    };

    static std::array<double, 3> responseMagnitudes(double hz, double rate, double low,
                                                    double high, int count, int slopeChoice = 0) noexcept {
        return Response(rate, low, high, count, slopeChoice).magnitudes(hz);
    }

    // Advance the same timeline on internal bypass without evaluating either FIR.
    std::array<float, 2> delayOnly(float left, float right) noexcept {
        const int center = push(left, right);
        return {history[0][center], history[1][center]};
    }

    // slopeChoice 0/1/2 selects wide/medium/narrow transitions; unknown choices are wide.
    Bands process(float left, float right, int bands = 3, float lowHz = 250, float highHz = 4000,
                  int slopeChoice = 0) noexcept {
        if (remaining == 0) update(lowHz, highHz, radiusFor(slopeChoice));
        const float blend = float(updatePeriod - --remaining) / updatePeriod;
        const int center = push(left, right);
        const auto* l = history[0].data() + center;
        const auto* r = history[1].data() + center;
        Bands out{};
        out[0] = lower.convolve(l, r, blend);
        const std::array<float, 2> dry{*l, *r};
        if (bands == 2) {
            for (int ch = 0; ch < 2; ++ch) out[1][ch] = dry[ch] - out[0][ch];
        } else {
            const auto lowAndMid = upper.convolve(l, r, blend);
            for (int ch = 0; ch < 2; ++ch) {
                out[1][ch] = lowAndMid[ch] - out[0][ch];
                out[2][ch] = float(double(dry[ch]) - (double(out[0][ch]) + out[1][ch]));
            }
        }
        return out;
    }

private:
    struct SmoothedKernel {
        std::array<Kernel, 2> kernels;
        int active = 0;
        bool ramping = false;

        void initialize(double hz, double rate, int radius) noexcept {
            active = 0;
            ramping = false;
            kernels[active].design(hz, rate, radius);
        }

        void update(double hz, double rate, int radius) noexcept {
            if (ramping) active ^= 1;
            const auto& from = kernels[active];
            ramping = from.cutoffHz != hz || from.radius != radius;
            if (ramping) kernels[active ^ 1].design(hz, rate, radius);
        }

        template<bool interpolate>
        static std::array<float, 2> fold(const float* l, const float* r, const Kernel& from,
                                         const Kernel& to, float blend) noexcept {
            const auto tap = [&](int k) {
                if constexpr (interpolate) return from.taps[k] + blend * (to.taps[k] - from.taps[k]);
                else return from.taps[k];
            };
            const auto radius = interpolate ? std::max(from.radius, to.radius) : from.radius;
            std::array<float, 4> left{}, right{};
            // Every supported radius is a multiple of four. Independent sums
            // shorten the reduction chain and allow vectorizing the fold.
            for (int k = 1; k <= radius; k += 4) {
                for (int lane = 0; lane < 4; ++lane) {
                    const int offset = k + lane;
                    const float weight = tap(offset);
                    left[lane] += weight * (l[offset] + l[-offset]);
                    right[lane] += weight * (r[offset] + r[-offset]);
                }
            }
            const float center = tap(0);
            return {(left[0] + left[1]) + (left[2] + left[3]) + center * *l,
                    (right[0] + right[1]) + (right[2] + right[3]) + center * *r};
        }

        std::array<float, 2> convolve(const float* l, const float* r, float blend) const noexcept {
            const auto& from = kernels[active];
            return ramping ? fold<true>(l, r, from, kernels[active ^ 1], blend)
                           : fold<false>(l, r, from, from, 0.f);
        }
    };

    void update(float lowHz, float highHz, int radius) noexcept {
        const double lo = cutoff(lowHz, rate, 250);
        const double hi = std::max(lo, cutoff(highHz, rate, 4000));
        const double targetLow = std::log(lo), targetHigh = std::log(hi);
        if (!initialized) {
            logLow = targetLow; logHigh = targetHigh;
            lower.initialize(lo, rate, radius);
            upper.initialize(hi, rate, radius);
            initialized = true;
        } else {
            const auto smooth = [this](double& current, double target, double hz) {
                const double delta = target - current;
                if (std::abs(delta) < 1e-5) { current = target; return hz; }
                current += cutoffStep * delta;
                return std::exp(current);
            };
            lower.update(smooth(logLow, targetLow, lo), rate, radius);
            upper.update(smooth(logHigh, targetHigh, hi), rate, radius);
        }
        remaining = updatePeriod;
    }

    int push(float left, float right) noexcept {
        if (!std::isfinite(left)) left = 0;
        if (!std::isfinite(right)) right = 0;
        history[0][write] = history[0][write + ringSize] = left;
        history[1][write] = history[1][write + ringSize] = right;
        // Both wings of the fold are contiguous, including across ring wrap.
        const int center = write + ringSize - latencySamples;
        if (++write == ringSize) write = 0;
        return center;
    }

    std::array<std::array<float, 2 * ringSize>, 2> history{};
    SmoothedKernel lower, upper;
    double rate = 48000, cutoffStep = -std::expm1(-updatePeriod / (48000. * .025));
    double logLow = 0, logHigh = 0;
    int write = 0, remaining = 0;
    bool initialized = false;
};

} // namespace vocalstack
