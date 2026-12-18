#pragma once

#include "HalfBandResampler.h"
#include "HarmonicsMatch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace vocalstack {

// The level floor represents silence. Levels above it are ordinary amplitude dB.
struct HarmonicsParameterDescriptor {
    const char* id;
    const char* name;
    const char* unit;
    float min, max, defaultValue;
    bool discrete;
};
enum class HarmonicsParameter : size_t {
    h1, h2, h3, h4, h5, dynamics, drive, spread, strength,
    band1On, band1Frequency, band1Bandwidth, band1Gain,
    band2On, band2Frequency, band2Bandwidth, band2Gain,
    band3On, band3Frequency, band3Bandwidth, band3Gain,
    band4On, band4Frequency, band4Bandwidth, band4Gain, pitchTracking, soloH1, soloH2, soloH3, soloH4, soloH5
};
inline constexpr std::array harmonicsParameters{
    HarmonicsParameterDescriptor{"H1", "Dry", "dB", -96, 12, 0, false},
    HarmonicsParameterDescriptor{"H2", "H2", "dB", -96, 12, -12, false},
    HarmonicsParameterDescriptor{"H3", "H3", "dB", -96, 12, -19, false},
    HarmonicsParameterDescriptor{"H4", "H4", "dB", -96, 12, -24, false},
    HarmonicsParameterDescriptor{"H5", "H5", "dB", -96, 12, -28, false},
    HarmonicsParameterDescriptor{"Dynamics", "Dynamics", "", 0, 1, 0, false},
    HarmonicsParameterDescriptor{"Drive", "Drive", "dB", -30, 30, 0, false},
    HarmonicsParameterDescriptor{"Spread", "Spread", "", -1, 1, 0, false},
    HarmonicsParameterDescriptor{"Strength", "Strength", "", 0, 2, 1, false},
    HarmonicsParameterDescriptor{"Band1On", "Band 1", "", 0, 1, 1, true},
    HarmonicsParameterDescriptor{"Band1Frequency", "Frequency", "Hz", 20, 20000, 67.1f, false},
    HarmonicsParameterDescriptor{"Band1Bandwidth", "Bandwidth", "oct", .17f, 12, 4.32f, false},
    HarmonicsParameterDescriptor{"Band1Gain", "Gain", "dB", -20, 20, 0, false},
    HarmonicsParameterDescriptor{"Band2On", "Band 2", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"Band2Frequency", "Frequency", "Hz", 20, 20000, 1000, false},
    HarmonicsParameterDescriptor{"Band2Bandwidth", "Bandwidth", "oct", .17f, 12, .5f, false},
    HarmonicsParameterDescriptor{"Band2Gain", "Gain", "dB", -20, 20, 0, false},
    HarmonicsParameterDescriptor{"Band3On", "Band 3", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"Band3Frequency", "Frequency", "Hz", 20, 20000, 1500, false},
    HarmonicsParameterDescriptor{"Band3Bandwidth", "Bandwidth", "oct", .17f, 12, .5f, false},
    HarmonicsParameterDescriptor{"Band3Gain", "Gain", "dB", -20, 20, 0, false},
    HarmonicsParameterDescriptor{"Band4On", "Band 4", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"Band4Frequency", "Frequency", "Hz", 20, 20000, 2000, false},
    HarmonicsParameterDescriptor{"Band4Bandwidth", "Bandwidth", "oct", .17f, 12, .5f, false},
    HarmonicsParameterDescriptor{"Band4Gain", "Gain", "dB", -20, 20, 0, false},
    HarmonicsParameterDescriptor{"PitchTracking", "Pitch Track", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"SoloH1", "Solo H1", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"SoloH2", "Solo H2", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"SoloH3", "Solo H3", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"SoloH4", "Solo H4", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"SoloH5", "Solo H5", "", 0, 1, 0, true}
};
inline constexpr size_t harmonicsParameterCount = harmonicsParameters.size();
struct HarmonicsSettings {
    std::array<float, harmonicsParameterCount> values{};
    constexpr HarmonicsSettings() {
        for (size_t i = 0; i < values.size(); ++i) values[i] = harmonicsParameters[i].defaultValue;
    }
    float operator[](HarmonicsParameter p) const noexcept { return values[size_t(p)]; }
};

inline constexpr float harmonicsBound(size_t i, float value) noexcept {
    const auto& d = harmonicsParameters[i];
    return std::isfinite(value) ? std::clamp(value, d.min, d.max) : d.defaultValue;
}

class Harmonics {
public:
    static constexpr int matchLatency(double sampleRate) noexcept { return int(.04 * sampleRate + .5); }
    void prepare(double sampleRate, bool match = false) {
        rate = sampleRate >= 8000 && sampleRate <= 768000 ? sampleRate : 48000;
        controlStep = -std::expm1(-1.0 / (.015 * rate));
        dcPole = std::exp(-2 * pi * (match ? 1 : 5) / rate);
        phaseMatch = match;
        if (!phaseMatch) {
            const auto coefficients = Quadrature::design(rate * 4);
            for (auto& lane : lanes)
                for (auto& band : lane.bands) band.quadrature.coefficients = coefficients;
        } else {
            (void) HarmonicsLinearHalfBand::coefficients();
            for (auto& lane : lanes) {
                lane.matchAnalyzer.prepare(rate, matchLatency(rate), HarmonicsLinearHalfBand::cascadeLatency);
                lane.dryDelay.resize(size_t(matchLatency(rate)));
            }
        }
        reset();
    }
    void reset() noexcept {
        for (auto& lane : lanes) {
            for (auto& band : lane.bands) {
                band.filter = {};
                band.quadrature.reset();
                band.upFirst = {}; band.upSecond = {};
                band.linearUpFirst = {}; band.linearUpSecond = {};
                band.running = false;
            }
            lane.downFirst = {}; lane.downSecond = {};
            lane.linearDownFirst = {}; lane.linearDownSecond = {};
            lane.dcInput = lane.dcOutput = 0;
            if (phaseMatch) {
                lane.matchAnalyzer.reset();
                std::fill(lane.dryDelay.begin(), lane.dryDelay.end(), 0.f);
                lane.dryWrite = 0;
            }
        }
        initialized = false;
        tick = 0;
    }
    void process(float& left, float& right, const HarmonicsSettings& settings) noexcept {
        if (tick == 0) {
            for (size_t i = 0; i < target.size(); ++i) target[i] = harmonicsBound(i, settings.values[i]);
            const size_t soloStart = size_t(HarmonicsParameter::soloH1);
            const bool anySolo = std::any_of(target.begin() + soloStart, target.end(), [](double value) { return value >= .5; });
            for (size_t i = 0; i < 5; ++i) {
                const bool audible = !anySolo || target[soloStart + i] >= .5;
                target[i] = !audible || target[i] <= -96 ? 0 : dbGain(target[i]);
            }
            target[6] = dbGain(target[6]);
            for (size_t i = 9; i < 25; i += 4) {
                target[i + 3] = dbGain(target[i + 3]) * target[i];
            }
            if (!initialized) { smoothed = target; initialized = true; }
            for (size_t i = 0; i < 4; ++i) {
                const size_t field = 9 + 4 * i;
                const double frequency = std::clamp(smoothed[field + 1], 20., .45 * rate);
                const double bw = smoothed[field + 2];
                // Band 1 becomes low-pass at the lower limit or during pitch
                // tracking. The remaining bands retain both logarithmic edges.
                const double high = std::min(.45 * rate, frequency * std::exp2(bw / 2));
                const double lower = frequency * std::exp2(-bw / 2);
                const bool lowPass = i == 0 && (lower <= 20. || target[size_t(HarmonicsParameter::pitchTracking)] >= .5);
                const double low = lowPass ? 0. : std::max(20., lower);
                edges[i] = {low, high};
                if (!phaseMatch)
                    for (auto& lane : lanes) lane.bands[i].filter.coefficients(rate, low, high);
            }
        }
        tick = (tick + 1) % 16;
        for (size_t i = 0; i < target.size(); ++i) {
            smoothed[i] += controlStep * (target[i] - smoothed[i]);
            if (std::abs(target[i] - smoothed[i]) < 1e-8) smoothed[i] = target[i];
        }
        left = processLane(lanes[0], left, -1.);
        right = processLane(lanes[1], right, 1.);
    }
private:
    static constexpr double pi = 3.141592653589793238462643;
    static double dbGain(double db) noexcept { return std::pow(10., db / 20.); }
    struct Filter {
        double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void set(double rate, double cutoff, bool highPass) noexcept {
            const double w = 2 * pi * std::clamp(cutoff, 5., .45 * rate) / rate;
            const double cosine = std::cos(w);
            const double scale = 1. / (1. + std::sin(w) * .7071067811865475);
            b0 = .5 * (1. + (highPass ? cosine : -cosine)) * scale;
            b1 = (highPass ? -2. : 2.) * b0; b2 = b0;
            a1 = -2. * cosine * scale;
            a2 = (1. - std::sin(w) * .7071067811865475) * scale;
        }
        double process(double x) noexcept {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y;
            if (std::abs(z1) < 1e-25) z1 = 0;
            if (std::abs(z2) < 1e-25) z2 = 0;
            return y;
        }
    };
    struct Band {
        Filter hp, lp;
        double highPassBlend = 0, targetHighPass = 0, blendStep = 0;
        bool initialized = false;
        void coefficients(double rate, double low, double high) noexcept {
            targetHighPass = low != 0 ? 1. : 0.;
            if (!initialized) { highPassBlend = targetHighPass; initialized = true; }
            blendStep = -std::expm1(-1. / (.015 * rate));
            hp.set(rate, std::max(20., low), true); lp.set(rate, high, false);
        }
        double process(double x) noexcept {
            highPassBlend += blendStep * (targetHighPass - highPassBlend);
            const double filtered = hp.process(x);
            return lp.process(x + highPassBlend * (filtered - x));
        }
    };
    struct Quadrature {
        struct Coefficients {
            std::array<double, 17> first{}, second{};
            size_t count = 0;
        } coefficients;
        std::array<double, 17> firstState{}, secondState{};
        void reset() noexcept { firstState = {}; secondState = {}; }

        // The two-path elliptic prototype follows the standard halfband
        // construction published in Laurent de Soras's HIIR (WTFPL v2).
        // https://github.com/LostRobotMusic/hiir/blob/main/PolyphaseIir2Designer.h
        // Compute the elliptic nome directly by arithmetic-geometric mean,
        // then evaluate Jacobi theta series for each prototype pole. A real
        // allpass substitution places the quadrature band at 20 Hz..Fs/8.
        static double ellipticIntegral(double complementaryModulus) noexcept {
            double a = 1., b = complementaryModulus;
            for (int i = 0; i < 32 && std::abs(a - b) > 1e-15; ++i) {
                const double next = .5 * (a + b);
                b = std::sqrt(a * b); a = next;
            }
            return pi / (2 * a);
        }
        static Coefficients design(double sampleRate) noexcept {
            Coefficients result;
            constexpr double high = .125;
            const double low = 20. / sampleRate;
            const double ratio = std::log2(high / low);
            const size_t count = ratio > 12 ? 16 : ratio > 11 ? 14 : 12;
            const double lowerWarped = std::tan(pi * low), upperWarped = std::tan(pi * high);
            const double center = std::sqrt(lowerWarped * upperWarped);
            const double warp = (center - 1.) / (center + 1.);
            const double transition = 2 * std::atan(std::sqrt(lowerWarped / upperWarped)) / pi;
            const double tangent = std::tan((1. - 2 * transition) * pi / 4.);
            const double modulus = tangent * tangent;
            const double complementary = std::sqrt(1. - modulus * modulus);
            const double nome = std::exp(-pi * ellipticIntegral(modulus) / ellipticIntegral(complementary));
            const auto transform = [warp](double pole) { return (pole + warp) / (1. + pole * warp); };
            const double order = 2. * count + 1.;
            size_t first = 0, second = 0;
            for (size_t i = 0; i < count; ++i) {
                const double angle = (i + 1.) * pi / order;
                double theta1 = 0., theta4 = .5;
                for (int j = 0; j < 32; ++j) {
                    const double sign = j % 2 == 0 ? 1. : -1.;
                    theta1 += sign * std::pow(nome, j * (j + 1)) * std::sin((2 * j + 1) * angle);
                    if (j != 0) theta4 += sign * std::pow(nome, j * j) * std::cos(2 * j * angle);
                }
                const double w = std::pow(nome, .25) * theta1 / theta4;
                const double ww = w * w;
                const double x = std::sqrt(std::max(0., (1. - ww * modulus) * (1. - ww / modulus))) / (1. + ww);
                const double pole = std::sqrt(std::clamp((1. - x) / (1. + x), 0., 1. - 1e-12));
                auto& chain = i % 2 == 0 ? result.second : result.first;
                auto& position = i % 2 == 0 ? second : first;
                chain[position++] = transform(pole);
                chain[position++] = transform(-pole);
            }
            // Higher prototype poles form the phase-reference path, with its
            // additional unit delay transformed by the same allpass mapping.
            result.first[first++] = warp;
            result.second[second++] = 1.; // exact pass-through allpass section
            result.count = first;
            return result;
        }
        static double allpass(double x, double coefficient, double& state) noexcept {
            const double y = coefficient * x + state;
            state = x - coefficient * y;
            if (std::abs(state) < 1e-25) state = 0;
            return y;
        }
        std::array<double, 2> process(double x) noexcept {
            double u = x, v = x;
            for (size_t i = 0; i < coefficients.count; ++i) {
                u = allpass(u, coefficients.first[i], firstState[i]);
                v = allpass(v, coefficients.second[i], secondState[i]);
            }
            return {u, v};
        }
    };
    struct AnalyticBand {
        Band filter;
        Quadrature quadrature;
        HalfBandResampler upFirst, upSecond;
        bool running = false;
        std::array<HarmonicsLinearHalfBand, 2> linearUpFirst{}, linearUpSecond{};
    };
    struct Lane {
        std::array<AnalyticBand, 4> bands{};
        HalfBandResampler downFirst, downSecond;
        HarmonicsLinearHalfBand linearDownFirst, linearDownSecond;
        HarmonicsMatchAnalyzer matchAnalyzer;
        std::vector<float> dryDelay;
        size_t dryWrite = 0;
        double dcInput = 0, dcOutput = 0;
    };
    double generate(double inPhase, double quadPhase, double side) const noexcept {
        const double magnitude = std::hypot(inPhase, quadPhase);
        if (magnitude < 1e-12) return 0.;
        const double denominator = std::max(.001, magnitude);
        const double real = inPhase / denominator, imag = quadPhase / denominator;
        double powerReal = real, powerImag = imag;
        double sum = 0.;
        const double driven = std::min(1., magnitude * smoothed[6]);
        double level = driven;
        for (size_t i = 1; i < 5; ++i) {
            const double nextReal = powerReal * real - powerImag * imag;
            const double nextImag = powerReal * imag + powerImag * real;
            const double dynamic = 1. + smoothed[5] * (level - 1.);
            const double direction = (i == 1 || i == 4) ? 1. : -1.;
            const double pan = 1. + side * direction * smoothed[7];
            sum += magnitude * nextReal * smoothed[i] * dynamic * pan;
            powerReal = nextReal; powerImag = nextImag; level *= driven;
        }
        return sum;
    }
    template<class Resampler>
    void accumulate(std::array<Resampler, 2>& upFirst, std::array<Resampler, 2>& upSecond,
                    double real, double imaginary, double side, std::array<double, 4>& generated) noexcept {
        const auto first = upFirst[0].up(real);
        const auto second = upFirst[1].up(imaginary);
        for (size_t phase = 0; phase < 2; ++phase) {
            const auto inPhase = upSecond[0].up(first[phase]);
            const auto quadPhase = upSecond[1].up(second[phase]);
            for (size_t fine = 0; fine < 2; ++fine)
                generated[phase * 2 + fine] += generate(inPhase[fine], quadPhase[fine], side);
        }
    }
    template<class Resampler>
    static double decimate(Resampler& downFirst, Resampler& downSecond, const std::array<double, 4>& generated) noexcept {
        std::array<double, 2> middle{};
        for (size_t phase = 0; phase < 2; ++phase)
            middle[phase] = downSecond.down({generated[phase * 2], generated[phase * 2 + 1]});
        return downFirst.down(middle);
    }
    float processLane(Lane& lane, double input, double side) noexcept {
        if (!std::isfinite(input)) input = 0;
        std::array<double, 4> generated{};
        double dry = input, sum = 0;
        if (phaseMatch) {
            HarmonicsMatchAnalyzer::ActiveBands active{};
            for (size_t band = 0; band < active.size(); ++band) active[band] = smoothed[12 + 4 * band] != 0.;
            const auto analysis = lane.matchAnalyzer.process(float(input), edges, active);
            for (size_t band = 0; band < lane.bands.size(); ++band) {
                auto& state = lane.bands[band];
                const double gain = smoothed[12 + 4 * band];
                if (!active[band]) {
                    if (state.running) {
                        state.linearUpFirst = {}; state.linearUpSecond = {};
                        state.running = false;
                    }
                    continue;
                }
                state.running = true;
                accumulate(state.linearUpFirst, state.linearUpSecond, gain * analysis[band].real(),
                    gain * analysis[band].imag(), side, generated);
            }
            sum = decimate(lane.linearDownFirst, lane.linearDownSecond, generated);
            dry = lane.dryDelay[lane.dryWrite];
            lane.dryDelay[lane.dryWrite] = float(input);
            lane.dryWrite = (lane.dryWrite + 1) % lane.dryDelay.size();
        } else {
            for (size_t band = 0; band < lane.bands.size(); ++band) {
                auto& state = lane.bands[band];
                const double gain = smoothed[12 + 4 * band];
                const double filtered = state.filter.process(input);
                if (gain == 0.) {
                    if (state.running) {
                        state.quadrature.reset();
                        state.upFirst = {}; state.upSecond = {};
                        state.running = false;
                    }
                    continue;
                }
                state.running = true;
                const auto first = state.upFirst.up(gain * filtered);
                for (size_t phase = 0; phase < 2; ++phase) {
                    const auto fine = state.upSecond.up(first[phase]);
                    for (size_t sample = 0; sample < 2; ++sample) {
                        const auto z = state.quadrature.process(fine[sample]);
                        generated[phase * 2 + sample] += generate(z[0], z[1], side);
                    }
                }
            }
            sum = decimate(lane.downFirst, lane.downSecond, generated);
        }
        const double dcRemoved = sum - lane.dcInput + dcPole * lane.dcOutput;
        lane.dcInput = sum; lane.dcOutput = std::abs(dcRemoved) < 1e-25 ? 0 : dcRemoved;
        return float(smoothed[0] * dry + smoothed[8] * dcRemoved);
    }
    double rate = 48000, controlStep = .001, dcPole = .999;
    std::array<Lane, 2> lanes{};
    std::array<double, harmonicsParameterCount> target{}, smoothed{};
    bool initialized = false, phaseMatch = false;
    HarmonicsMatchAnalyzer::Edges edges{};
    unsigned tick = 0;
};

} // namespace vocalstack
