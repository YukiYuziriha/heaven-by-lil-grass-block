#pragma once

#include "AudioFFT.h"
#include <array>
#include <cmath>
#include <complex>
#include <vector>

namespace vocalstack {

// Squared second-order Butterworth prototype, transformed to the specified
// passband. The unbounded edge pair denotes a full-range band.
inline double harmonicsBandMagnitude(double frequency, double low, double high,
                                    double center, double sampleRate) noexcept {
    if (low <= 0 && high >= sampleRate * .5) return 1.;
    const auto response = [low, high](double f) {
        if (low > 0 && f <= 0) return 0.;
        const double s = low <= 0 ? f / high : (f - low * high / f) / (high - low);
        const double s2 = s * s;
        return 1. / (1. + s2 * s2);
    };
    return response(frequency) / (low > 0 ? std::max(1e-12, response(center)) : 1.);
}

// Four complex linear-phase band kernels, evaluated by overlap-save. The
// positive-frequency analytic response combines an even cosine kernel with
// an odd sine kernel. Block latency plus the centered kernel radius and the
// linear-phase resampler's delay add up to the advertised Match delay.
class HarmonicsMatchAnalyzer {
    using Complex = std::complex<float>;
    static constexpr double pi = 3.14159265358979323846;
public:
    using Edges = std::array<std::array<double, 3>, 4>;
    using Bands = std::array<Complex, 4>;
    using ActiveBands = std::array<bool, 4>;
    void prepare(double rate, int latency, int resamplerDelay) {
        block = 1;
        while (block * 2 <= size_t(latency / 3)) block *= 2;
        radius = size_t(latency - int(block) - resamplerDelay);
        width = 1;
        while (width < 2 * radius + block + 1) width *= 2;
        sampleRate = rate;
        fft.prepare(width);
        ring.resize(width); input.resize(width); scratch.resize(width);
        kernel.resize(width);
        for (auto& band : outputs) band.resize(block);
        for (auto& spectrum : spectra) spectrum.resize(width);
        reset();
    }
    void reset() noexcept {
        std::fill(ring.begin(), ring.end(), 0.f);
        for (auto& output : outputs) std::fill(output.begin(), output.end(), Complex{});
        savedEdges = {};
        write = fill = 0;
        initialized = {};
    }
    Bands process(float sample, const Edges& edges, const ActiveBands& active) noexcept {
        Bands result{};
        for (size_t band = 0; band < result.size(); ++band) result[band] = outputs[band][fill];
        ring[write] = sample;
        write = (write + 1) % width;
        if (++fill == block) {
            fill = 0;
            render(edges, active);
        }
        return result;
    }
private:
    void design(size_t band, double low, double high, double center) noexcept {
        auto& spectrum = spectra[band];
        std::fill(spectrum.begin(), spectrum.end(), Complex{});
        spectrum[0] = Complex(float(harmonicsBandMagnitude(0, low, high, center, sampleRate)), 0);
        spectrum[width / 2] = Complex(float(harmonicsBandMagnitude(sampleRate * .5, low, high, center, sampleRate)), 0);
        for (size_t k = 1; k < width / 2; ++k)
            spectrum[k] = Complex(float(2 * harmonicsBandMagnitude(k * sampleRate / width, low, high, center, sampleRate)), 0);
        fft.run(spectrum.data(), true);
        // Center the complex impulse response and truncate it with the same
        // Blackman window as the analytic kernel.
        std::fill(kernel.begin(), kernel.end(), Complex{});
        for (size_t k = 0; k <= 2 * radius; ++k) {
            const auto offset = int(k) - int(radius);
            const double angle = pi * double(offset) / double(radius + 1);
            const double window = .42 + .5 * std::cos(angle) + .08 * std::cos(2 * angle);
            kernel[k] = spectrum[(width + offset) % width] * float(window);
        }
        std::copy(kernel.begin(), kernel.end(), spectrum.begin());
        fft.run(spectrum.data());
    }
    void convolve(size_t band) noexcept {
        for (size_t k = 0; k < width; ++k) scratch[k] = input[k] * spectra[band][k];
        fft.run(scratch.data(), true);
    }
    void render(const Edges& edges, const ActiveBands& active) noexcept {
        if (std::any_of(active.begin(), active.end(), [](bool enabled) { return enabled; })) {
            for (size_t k = 0; k < width; ++k) input[k] = ring[(write + k) % width];
            fft.run(input.data());
        }
        for (size_t band = 0; band < outputs.size(); ++band) {
            if (!active[band]) {
                if (initialized[band]) std::fill(outputs[band].begin(), outputs[band].end(), Complex{});
                initialized[band] = false;
                continue;
            }
            // Crossfade two FIR responses over the block if a band moves.
            const bool changed = !initialized[band] || edges[band] != savedEdges[band];
            if (initialized[band] && changed) {
                convolve(band);
                std::copy(scratch.end() - block, scratch.end(), outputs[band].begin());
            }
            if (changed) design(band, edges[band][0], edges[band][1], edges[band][2]);
            convolve(band);
            for (size_t k = 0; k < block; ++k) {
                const Complex value = scratch[width - block + k];
                const float amount = float(k + 1) / float(block);
                auto& output = outputs[band][k];
                output = initialized[band] && changed ? output + amount * (value - output) : value;
            }
            initialized[band] = true;
        }
        savedEdges = edges;
    }
    AudioFFT fft;
    double sampleRate = 48000;
    size_t block = 0, radius = 0, width = 0, write = 0, fill = 0;
    std::vector<float> ring;
    std::vector<Complex> input, scratch, kernel;
    std::array<std::vector<Complex>, 4> outputs, spectra;
    Edges savedEdges{};
    ActiveBands initialized{};
};

// Windowed-sinc halfband, with an even delay of 32 samples at the doubled
// sample rate. The two-stage up/down cascade has 48 base-rate samples delay.
class HarmonicsLinearHalfBand {
    static constexpr int radius = 32;
    static constexpr int length = 2 * radius + 1;
public:
    static constexpr int cascadeLatency = 48;
    static const std::array<double, radius>& coefficients() noexcept {
        static const auto result = [] {
            std::array<double, radius> taps{};
            double sum = .5;
            constexpr double pi = 3.14159265358979323846;
            for (int k = 1; k < radius; k += 2) {
                const double angle = pi * k / (radius + 1);
                taps[k] = (.42 + .5 * std::cos(angle) + .08 * std::cos(2 * angle)) * std::sin(pi * k / 2) / (pi * k);
                sum += 2 * taps[k];
            }
            for (int k = 1; k < radius; k += 2) taps[k] *= .5 / (sum - .5);
            return taps;
        }();
        return result;
    }
    std::array<double, 2> up(double value) noexcept { return {2 * filter(value), 2 * filter(0)}; }
    double down(const std::array<double, 2>& values) noexcept {
        const double result = filter(values[0]);
        filter(values[1]);
        return result;
    }
private:
    double filter(double value) noexcept {
        history[write] = value;
        const size_t center = (write + length - radius) % length;
        double sum = .5 * history[center];
        const auto& taps = coefficients();
        for (int k = 1; k < radius; k += 2)
            sum += taps[k] * (history[(center + length - k) % length] + history[(center + k) % length]);
        write = (write + 1) % length;
        return sum;
    }
    std::array<double, length> history{};
    size_t write = 0;
};

} // namespace vocalstack
