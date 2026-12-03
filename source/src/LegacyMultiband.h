#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace vocalstack {

// LR4/LR8/LR16: squared Butterworth low/high filters. In three-band mode
// split at Low, split its high branch at High, and all-pass the low branch
// through the High split. Thus L+M+H = AP(Low)*AP(High), unity magnitude,
// NOT a dry null. Parallel unfiltered/differently processed paths can comb;
// this frequency-dependent phase is not compensatable by integer latency.
// No explicit delay, no allocation. IIR tails decay asymptotically; the routing
// tail bound uses 8 seconds per filter (10 Hz minimum cutoff). Cutoffs smooth
// logarithmically over 25 ms, coefficients update every 32 samples, retaining
// history. Changing band count or slope resets history (a topology edit).
class LegacyMultiband {
public:
    static constexpr int latencySamples = 0;
    static constexpr double tailSeconds = 8;
    using Bands = std::array<std::array<float, 2>, 3>;
    void prepare(double sampleRate) noexcept {
        rate = validRate(sampleRate);
        step = -std::expm1(-32.0 / (rate * .025));
        reset();
    }
    void reset() noexcept {
        low = {}; upper = {}; alignment = {};
        initialized = false; position = 0; count = 3; slope = 0;
    }
    static double cutoff(double hz, double sr, double fallback) noexcept {
        return std::clamp(std::isfinite(hz) ? hz : fallback, 10.0, sr * .45);
    }
    // Steady-state band gains, in output port order; no cutoff smoothing here.
    static std::array<double, 3> responseMagnitudes(double hz, double rate, double low,
                                                    double high, int count, int slopeChoice = 0) noexcept {
        rate = validRate(rate);
        low = cutoff(low, rate, 250);
        high = std::max(cutoff(high, rate, 4000), low);
        const int order = 2 * stageCount(slopeIndex(slopeChoice));
        const double f = std::clamp(std::isfinite(hz) ? hz : 0., 0., rate * .5);
        const double warped = std::tan(pi * (f / rate));
        const auto gains = [&](double splitHz) {
            const double ratio = warped / std::tan(pi * splitHz / rate);
            // Squared Butterworth magnitude, evaluated without large powers.
            const double p = std::pow(ratio <= 1 ? ratio : 1 / ratio, order);
            const double pass = 1 / (1 + p), stop = p * pass;
            return ratio <= 1 ? std::array<double, 2>{pass, stop} : std::array<double, 2>{stop, pass};
        };
        const auto l = gains(low);
        if (count == 2) return {l[0], l[1], 0};
        const auto h = gains(high);
        return {l[0], l[1] * h[0], l[1] * h[1]};
    }
    // slopeChoice: 0 = 24, 1 = 48, 2 = 96 dB/oct; unknown choices fall back to 0.
    Bands process(float left, float right, int bands = 3, float lowHz = 250, float highHz = 4000,
                  int slopeChoice = 0) noexcept {
        const int targetCount = bands == 2 ? 2 : 3;
        const int targetSlope = slopeIndex(slopeChoice);
        if (initialized && (targetCount != count || targetSlope != slope)) reset();
        count = targetCount;
        slope = targetSlope;
        const int stages = stageCount(slope);
        if (position == 0) {
            const double lo = std::log(cutoff(lowHz, rate, 250));
            const double hi = std::log(std::max(cutoff(highHz, rate, 4000), std::exp(lo)));
            if (!initialized) { logLow = lo; logHigh = hi; }
            else { logLow += step * (lo - logLow); logHigh += step * (hi - logHigh); }
            low.configure(std::exp(logLow), rate, stages);
            upper.configure(std::exp(logHigh), rate, stages);
            alignment.configure(std::exp(logHigh), rate, stages);
            initialized = true;
        }
        position = (position + 1) % 32;
        Bands out{};
        const std::array<float, 2> input{left, right};
        for (size_t ch = 0; ch < 2; ++ch) {
            const double x = std::isfinite(input[ch]) ? input[ch] : 0;
            const auto a = low.process(x, ch, stages);
            if (count == 2) { out[0][ch] = float(a[0]); out[1][ch] = float(a[1]); }
            else {
                const auto b = upper.process(a[1], ch, stages);
                const auto ap = alignment.process(a[0], ch, stages);
                out[0][ch] = float(ap[0] + ap[1]);
                out[1][ch] = float(b[0]); out[2][ch] = float(b[1]);
            }
        }
        return out;
    }
private:
    static constexpr double pi = 3.14159265358979323846;
    static constexpr int slopeIndex(int choice) noexcept { return choice == 1 || choice == 2 ? choice : 0; }
    static constexpr int stageCount(int slope) noexcept { return 2 << slope; }
    static double validRate(double sr) noexcept {
        return std::isfinite(sr) && sr >= 8000 && sr <= 768000 ? sr : 48000;
    }
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        std::array<double, 2> z1{}, z2{};
        double process(double x, size_t ch) noexcept {
            const double y = b0*x + z1[ch];
            z1[ch] = b1*x - a1*y + z2[ch]; z2[ch] = b2*x - a2*y;
            if (!std::isfinite(y) || !std::isfinite(z1[ch]) || !std::isfinite(z2[ch])) {
                z1[ch] = z2[ch] = 0; return 0;
            }
            if (std::abs(z1[ch]) < 1e-30) z1[ch] = 0;
            if (std::abs(z2[ch]) < 1e-30) z2[ch] = 0;
            return y;
        }
    };
    struct Split {
        std::array<Biquad, 8> lp{}, hp{};
        void configure(double hz, double sr, int stages) noexcept {
            const double w = 6.2831853071795864769 * hz / sr;
            const double c = std::cos(w);
            if (stages == 2) {
                // Keep LR4 coefficient arithmetic and section order unchanged.
                const double alpha = std::sin(w) / std::sqrt(2.0), a0 = 1 + alpha;
                for (auto* branch : {&lp, &hp}) for (int i = 0; i < stages; ++i) {
                    auto& s = (*branch)[i];
                    const bool high = branch == &hp;
                    s.b0 = (1 + (high ? c : -c)) / (2*a0);
                    s.b1 = (high ? -2 : 2)*s.b0; s.b2 = s.b0;
                    s.a1 = -2*c/a0; s.a2 = (1-alpha)/a0;
                }
                return;
            }
            // BW4/BW8 pole damping cos((2k+1)*pi/(2*N)), low Q first.
            // Duplicating each section squares the Butterworth response.
            constexpr std::array<double, 2> bw4{.9238795325112867, .3826834323650898};
            constexpr std::array<double, 4> bw8{.9807852804032304, .8314696123025452,
                                                .5555702330196022, .1950903220161283};
            const double s = std::sin(w), sinHalf = std::sin(w*.5), cosHalf = std::cos(w*.5);
            for (int k = 0; k < stages / 2; ++k) {
                const double alpha = s * (stages == 4 ? bw4[k] : bw8[k]), a0 = 1 + alpha;
                for (int i = 2*k; i < 2*k+2; ++i) {
                    for (auto* branch : {&lp, &hp}) {
                        auto& q = (*branch)[i];
                        const bool high = branch == &hp;
                        q.b0 = (high ? cosHalf*cosHalf : sinHalf*sinHalf) / a0;
                        q.b1 = (high ? -2 : 2)*q.b0; q.b2 = q.b0;
                        q.a1 = -2*c/a0; q.a2 = (1-alpha)/a0;
                    }
                }
            }
        }
        std::array<double, 2> process(double x, size_t ch, int stages) noexcept {
            double l = x, h = x;
            for (int i = 0; i < stages; ++i) l = lp[i].process(l, ch);
            for (int i = 0; i < stages; ++i) h = hp[i].process(h, ch);
            return {l,h};
        }
    };
    Split low, upper, alignment;
    double rate = 48000, step = .026, logLow = 0, logHigh = 0;
    int position = 0, count = 3, slope = 0;
    bool initialized = false;
};

} // namespace vocalstack
