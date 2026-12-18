#pragma once

#include "HalfBandResampler.h"
#include "HarmonicsMatch.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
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
    band4On, band4Frequency, band4Bandwidth, band4Gain, pitchTracking, soloH1, soloH2, soloH3, soloH4, soloH5, pitchLow, pitchHigh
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
    HarmonicsParameterDescriptor{"SoloH5", "Solo H5", "", 0, 1, 0, true},
    HarmonicsParameterDescriptor{"PitchLow", "Pitch Low", "Hz", 50, 1200, 50, false},
    HarmonicsParameterDescriptor{"PitchHigh", "Pitch High", "Hz", 50, 1200, 1200, false}
};
inline constexpr size_t legacyHarmonicsParameterCount = size_t(HarmonicsParameter::pitchLow);
inline constexpr size_t harmonicsParameterCount = harmonicsParameters.size();
struct HarmonicsSettings {
    std::array<float, harmonicsParameterCount> values{};
    float trackedPitchHz = 0; // Transient detector result, never serialized.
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
    static constexpr int minimalLatency = 5;
    static constexpr int matchLatency(double sampleRate) noexcept { return int(.04 * sampleRate + .5); }
    void prepare(double sampleRate, bool match = false) {
        rate = sampleRate >= 8000 && sampleRate <= 768000 ? sampleRate : 48000;
        controlStep = -std::expm1(-1.0 / (.015 * rate));
        dcPole = std::exp(-2 * pi * 5 / rate);
        phaseMatch = match;
        if (!phaseMatch) {
            const auto coefficients = Quadrature::design(rate * 4);
            for (auto& lane : lanes)
                for (auto& band : lane.bands) band.quadrature.coefficients = coefficients;
        } else {
            (void) HarmonicsLinearHalfBand::coefficients();
            for (auto& lane : lanes) {
                lane.matchAnalyzer.prepare(rate, matchLatency(rate), HarmonicsLinearHalfBand::cascadeLatency);
            }
        }
        for (auto& lane : lanes)
            lane.dryDelay.resize(size_t(phaseMatch ? matchLatency(rate) : minimalLatency));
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
            lane.dcInput = {}; lane.dcOutput = {};
            lane.orderStates = {};
            if (phaseMatch) lane.matchAnalyzer.reset();
            std::fill(lane.dryDelay.begin(), lane.dryDelay.end(), 0.f);
            lane.dryWrite = 0;
        }
        initialized = false;
        monitoredOrders = {}; monitoring = false;
        tick = 0;
    }
    using OrderSamples = std::array<std::array<float, 2>, 4>;
    const OrderSamples& orderSamples() const noexcept { return monitoredOrders; }
    float band1CutoffHz() const noexcept { return float(edges[0][1]); }
    static double bandResponseMagnitude(double frequency, double center, double bandwidth, size_t bandIndex, bool pitchTracking, double sampleRate, bool phaseMatch) noexcept {
        center = std::clamp(center, 20., .499 * sampleRate);
        const double high = std::min(.5 * sampleRate, center * std::exp2(bandwidth / 2));
        const double lower = center * std::exp2(-bandwidth / 2);
        const double low = bandIndex == 0 && (lower <= 20. || pitchTracking) ? 0. : std::max(20., lower);
        if (phaseMatch || (low == 0 && high >= sampleRate * .5))
            return harmonicsBandMagnitude(frequency, low, high, center, sampleRate);
        Band band;
        band.coefficients(sampleRate * 4, low, high, center, sampleRate);
        const auto z = std::polar(1., -2 * pi * frequency / (sampleRate * 4));
        double magnitude = 1;
        const auto stageMagnitude = [z](const Filter& f) {
            return std::abs((f.b0 + f.b1 * z + f.b2 * z * z) / (1. + f.a1 * z + f.a2 * z * z));
        };
        if (low == 0) for (const auto& stage : band.lp) magnitude *= stageMagnitude(stage);
        else for (const auto& stage : band.bp) magnitude *= stageMagnitude(stage);
        return magnitude;
    }
    void process(float& left, float& right, const HarmonicsSettings& settings, bool monitor = false) noexcept {
        if (!monitor && monitoring) monitoredOrders = {};
        if (monitor && !monitoring) for (auto& lane : lanes) lane.orderStates = {};
        monitoring = monitor;
        if (tick == 0) {
            for (size_t i = 0; i < target.size(); ++i) target[i] = harmonicsBound(i, settings.values[i]);
            const size_t soloStart = size_t(HarmonicsParameter::soloH1);
            const bool anySolo = std::any_of(target.begin() + soloStart, target.begin() + soloStart + 5, [](double value) { return value >= .5; });
            for (size_t i = 0; i < 5; ++i) {
                const bool audible = !anySolo || target[soloStart + i] >= .5;
                target[i] = !audible || target[i] <= -96 ? 0 : dbGain(target[i]);
            }
            target[6] = std::log(dbGain(target[6]));
            target[8] = std::pow(target[8], 10. / (20. * std::log10(2.)));
            for (size_t i = 9; i < 25; i += 4) {
                target[i + 3] = dbGain(target[i + 3]) * target[i];
            }
            if (!initialized) { smoothed = target; initialized = true; }
            for (size_t i = 0; i < 4; ++i) {
                const size_t field = 9 + 4 * i;
                const double frequency = std::clamp(smoothed[field + 1], 20., .499 * rate);
                const double bw = smoothed[field + 2];
                // Band 1 becomes low-pass at the lower limit or during pitch
                // tracking. The remaining bands retain both logarithmic edges.
                const double high = std::min(.5 * rate, frequency * std::exp2(bw / 2));
                const double lower = frequency * std::exp2(-bw / 2);
                const bool lowPass = i == 0 && (lower <= 20. || target[size_t(HarmonicsParameter::pitchTracking)] >= .5);
                const double low = lowPass ? 0. : std::max(20., lower);
                edges[i] = {low, high, frequency};
                if (!phaseMatch)
                    for (auto& lane : lanes) lane.bands[i].filter.coefficients(rate * 4, low, high, frequency, rate);
            }
        }
        tick = (tick + 1) % 16;
        for (size_t i = 0; i < target.size(); ++i) {
            smoothed[i] += controlStep * (target[i] - smoothed[i]);
            if (std::abs(target[i] - smoothed[i]) < 1e-8) smoothed[i] = target[i];
        }
        left = processLane(lanes[0], left, -1., 0);
        right = processLane(lanes[1], right, 1., 1);
    }
private:
    static constexpr double pi = 3.141592653589793238462643;
    static double dbGain(double db) noexcept { return std::pow(10., db / 20.); }
    struct Filter {
        double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void set(double rate, std::complex<double> pole, bool highPass, double reference) noexcept {
            const auto mapped = (2 * rate + pole) / (2 * rate - pole);
            a1 = -2 * mapped.real(); a2 = std::norm(mapped);
            const auto z = std::polar(1., -2 * pi * reference / rate);
            const double sign = highPass ? -1. : 1.;
            b0 = std::abs((1. + a1 * z + a2 * z * z) / ((1. + sign * z) * (1. + sign * z)));
            b1 = 2. * sign * b0; b2 = b0;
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
        std::array<Filter, 2> lp;
        std::array<Filter, 4> bp;
        double bandBlend = 0, targetBand = 0, bypassBlend = 0, targetBypass = 0, blendStep = 0;
        bool initialized = false;
        void coefficients(double rate, double low, double high, double center, double baseRate) noexcept {
            targetBand = low > 0 ? 1. : 0.;
            targetBypass = low == 0 && high >= baseRate * .5 ? 1. : 0.;
            if (!initialized) { bandBlend = targetBand; bypassBlend = targetBypass; initialized = true; }
            blendStep = -std::expm1(-1. / (.015 * rate));
            const auto prototype = std::complex<double>(-1, 1) / std::sqrt(2.);
            const auto top = 2 * rate * std::tan(pi * high / rate);
            for (auto& stage : lp) stage.set(rate, top * prototype, false, 0);
            const double lowerEdge = std::max(20., low);
            const auto bottom = 2 * rate * std::tan(pi * lowerEdge / rate);
            const auto bandwidth = std::max(1., top - bottom);
            const auto root = std::sqrt(bandwidth * bandwidth * prototype * prototype - 4 * top * bottom);
            const auto p1 = (bandwidth * prototype + root) * .5;
            const auto p2 = (bandwidth * prototype - root) * .5;
            // Normalize at the original analog center after accounting for
            // the warped bandwidth, including a clipped upper edge.
            const double centerOffset = (center - lowerEdge * high / center) / (high - lowerEdge);
            const double warpedOffset = centerOffset * bandwidth;
            const double discriminant = std::sqrt(warpedOffset * warpedOffset + 4 * top * bottom);
            const double warpedCenter = warpedOffset >= 0 ? .5 * (warpedOffset + discriminant)
                : 2 * top * bottom / (discriminant - warpedOffset);
            const double ref = rate / pi * std::atan(warpedCenter / (2 * rate));
            for (size_t i = 0; i < bp.size(); i += 2) {
                bp[i].set(rate, p1, std::abs(p1) < std::abs(p2), ref);
                bp[i + 1].set(rate, p2, std::abs(p2) < std::abs(p1), ref);
            }
        }
        double process(double x) noexcept {
            bandBlend += blendStep * (targetBand - bandBlend);
            bypassBlend += blendStep * (targetBypass - bypassBlend);
            double lowpass = x, bandpass = x;
            for (auto& stage : lp) lowpass = stage.process(lowpass);
            for (auto& stage : bp) bandpass = stage.process(bandpass);
            const double filtered = lowpass + bandBlend * (bandpass - lowpass);
            return filtered + bypassBlend * (x - filtered);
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
    struct OrderState {
        HalfBandResampler downFirst, downSecond;
        HarmonicsLinearHalfBand linearDownFirst, linearDownSecond;
        std::array<double, 2> dcInput{}, dcOutput{};
    };
    using GeneratedOrders = std::array<std::array<double, 4>, 4>;
    struct Lane {
        std::array<OrderState, 4> orderStates{};
        std::array<AnalyticBand, 4> bands{};
        HalfBandResampler downFirst, downSecond;
        HarmonicsLinearHalfBand linearDownFirst, linearDownSecond;
        HarmonicsMatchAnalyzer matchAnalyzer;
        std::vector<float> dryDelay;
        size_t dryWrite = 0;
        std::array<double, 2> dcInput{}, dcOutput{};
    };
    double generate(double inPhase, double quadPhase, double side, GeneratedOrders& orders, size_t sample) const noexcept {
        const double magnitude = std::hypot(inPhase, quadPhase);
        if (magnitude < 1e-12) return 0.;
        const double drive = std::exp(smoothed[5] * smoothed[6]);
        const double denominator = std::max(.001 / drive, magnitude);
        const double real = inPhase / denominator, imag = quadPhase / denominator;
        double powerReal = real, powerImag = imag;
        double sum = 0.;
        const double driven = std::pow(magnitude * drive, smoothed[5]);
        double level = driven;
        for (size_t i = 1; i < 5; ++i) {
            const double nextReal = powerReal * real - powerImag * imag;
            const double nextImag = powerReal * imag + powerImag * real;
            const double direction = (i == 1 || i == 4) ? 1. : -1.;
            const double p = side * direction * smoothed[7];
            const double pan = std::sqrt(p <= 0 ? 1 + p : 1 + std::sqrt(std::max(0., 1 - (1 - p) * (1 - p))));
            const double contribution = std::min(1., magnitude * level) * nextImag * smoothed[i] * pan;
            sum += contribution;
            if (monitoring) orders[i - 1][sample] += contribution;
            powerReal = nextReal; powerImag = nextImag; level *= driven;
        }
        return sum;
    }
    template<class Resampler>
    void accumulate(std::array<Resampler, 2>& upFirst, std::array<Resampler, 2>& upSecond,
                    double real, double imaginary, double side, std::array<double, 4>& generated, GeneratedOrders& orders) noexcept {
        const auto first = upFirst[0].up(real);
        const auto second = upFirst[1].up(imaginary);
        for (size_t phase = 0; phase < 2; ++phase) {
            const auto inPhase = upSecond[0].up(first[phase]);
            const auto quadPhase = upSecond[1].up(second[phase]);
            for (size_t fine = 0; fine < 2; ++fine)
                generated[phase * 2 + fine] += generate(inPhase[fine], quadPhase[fine], side, orders, phase * 2 + fine);
        }
    }
    template<class Resampler>
    static double decimate(Resampler& downFirst, Resampler& downSecond, const std::array<double, 4>& generated) noexcept {
        std::array<double, 2> middle{};
        for (size_t phase = 0; phase < 2; ++phase)
            middle[phase] = downSecond.down({generated[phase * 2], generated[phase * 2 + 1]});
        return downFirst.down(middle);
    }
    float processLane(Lane& lane, double input, double side, size_t channel) noexcept {
        if (!std::isfinite(input)) input = 0;
        std::array<double, 4> generated{};
        GeneratedOrders orders{};
        const double dry = lane.dryDelay[lane.dryWrite];
        lane.dryDelay[lane.dryWrite] = float(input);
        lane.dryWrite = (lane.dryWrite + 1) % lane.dryDelay.size();
        double sum = 0;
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
                accumulate(state.linearUpFirst, state.linearUpSecond, -gain * analysis[band].imag(),
                    gain * analysis[band].real(), side, generated, orders);
            }
            sum = decimate(lane.linearDownFirst, lane.linearDownSecond, generated);
        } else {
            for (size_t band = 0; band < lane.bands.size(); ++band) {
                auto& state = lane.bands[band];
                const double gain = smoothed[12 + 4 * band];
                if (gain == 0.) {
                    if (state.running) {
                        state.quadrature.reset();
                        state.upFirst = {}; state.upSecond = {};
                        state.running = false;
                    }
                    continue;
                }
                state.running = true;
                const auto first = state.upFirst.up(input);
                for (size_t phase = 0; phase < 2; ++phase) {
                    const auto fine = state.upSecond.up(first[phase]);
                    for (size_t sample = 0; sample < 2; ++sample) {
                        const auto z = state.quadrature.process(gain * state.filter.process(fine[sample]));
                        generated[phase * 2 + sample] += generate(-z[0], z[1], side, orders, phase * 2 + sample);
                    }
                }
            }
            sum = decimate(lane.downFirst, lane.downSecond, generated);
        }
        for (size_t i = 0; i < lane.dcInput.size(); ++i) {
            const double dcRemoved = .5 * (1 + dcPole) * (sum - lane.dcInput[i]) + dcPole * lane.dcOutput[i];
            lane.dcInput[i] = sum; lane.dcOutput[i] = std::abs(dcRemoved) < 1e-25 ? 0 : dcRemoved;
            sum = dcRemoved;
        }
        if (monitoring) {
            for (size_t order = 0; order < orders.size(); ++order) {
                auto& state = lane.orderStates[order];
                double value = phaseMatch ? decimate(state.linearDownFirst, state.linearDownSecond, orders[order])
                    : decimate(state.downFirst, state.downSecond, orders[order]);
                for (size_t i = 0; i < state.dcInput.size(); ++i) {
                    const double removed = .5 * (1 + dcPole) * (value - state.dcInput[i]) + dcPole * state.dcOutput[i];
                    state.dcInput[i] = value; state.dcOutput[i] = std::abs(removed) < 1e-25 ? 0 : removed;
                    value = removed;
                }
                monitoredOrders[order][channel] = float(smoothed[8] * value);
            }
        }
        return float(smoothed[0] * dry + smoothed[8] * sum);
    }
    double rate = 48000, controlStep = .001, dcPole = .999;
    std::array<Lane, 2> lanes{};
    std::array<double, harmonicsParameterCount> target{}, smoothed{};
    bool initialized = false, phaseMatch = false;
    HarmonicsMatchAnalyzer::Edges edges{};
    unsigned tick = 0;
    OrderSamples monitoredOrders{};
    bool monitoring = false;
};

} // namespace vocalstack
