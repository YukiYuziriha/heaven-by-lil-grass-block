#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace vocalstack {

// A source envelope can be shared by every voice fed from the same input.
// LPC runs at approximately 12 kHz and is refreshed every 5 ms. The regularized
// autocorrelation solution is used for magnitude correction only, so the
// formant control cannot alter the pitch read heads or destabilize an IIR.
// A normalized period estimate also lets voiced read heads overlap coherently.
class VocalEnvelope {
public:
    static constexpr int bins = 48;
    struct Frame {
        std::array<float, bins> logMagnitude{};
        float logAt(float hz) const noexcept {
            const float index = std::clamp(std::log2(std::max(hz, 100.0f) / 100.0f)
                * float(bins - 1) / std::log2(80.0f), 0.0f, float(bins - 1));
            const int lower = std::min(int(index), bins - 2);
            return logMagnitude[lower] + (logMagnitude[lower + 1] - logMagnitude[lower]) * (index - lower);
        }
    };
    void prepare(double rate) {
        decimation = std::max(1, int(std::lround(rate / 12000.0)));
        const double analysisRate = rate / decimation;
        history.resize(std::max(32, int(std::lround(0.025 * analysisRate))));
        window.resize(history.size());
        work.resize(history.size());
        chronological.resize(history.size());
        minimumLag = std::max(2, int(analysisRate / 600.0));
        maximumLag = std::max(minimumLag + 2, std::min(int(history.size() / 2), int(analysisRate / 60.0)));
        lagScores.resize(size_t(maximumLag + 1));
        stride = std::max(1, int(std::lround(0.005 * analysisRate)));
        lowpass = float(1 - std::exp(-2 * pi * std::min(5000.0, analysisRate * .40) / rate));
        for (size_t i = 0; i < window.size(); ++i)
            window[i] = 0.54f - 0.46f * float(std::cos(2 * pi * i / (window.size() - 1)));
        for (int b = 0; b < bins; ++b) {
            const double frequency = std::min(100.0 * std::pow(80.0, double(b) / (bins - 1)), analysisRate * .48);
            for (int k = 1; k <= order; ++k) {
                const double angle = 2 * pi * frequency * k / analysisRate;
                real[b][k - 1] = float(std::cos(angle));
                imag[b][k - 1] = float(std::sin(angle));
            }
        }
        reset();
    }
    void reset() noexcept {
        std::fill(history.begin(), history.end(), 0.0f);
        next = counter = elapsed = 0;
        low1 = low2 = 0;
        period = 0;
        frames = 0;
        frame = {};
        ++generation;
    }
    void process(float sample) noexcept {
        low1 += lowpass * (sample - low1);
        low2 += lowpass * (low1 - low2);
        if (++counter < decimation) return;
        counter = 0;
        history[next] = low2;
        if (++next == int(history.size())) next = 0;
        if (++elapsed == stride) { elapsed = 0; analyze(); }
    }
    const Frame& envelope() const noexcept { return frame; }
    unsigned revision() const noexcept { return generation; }
    float periodSamples() const noexcept { return period; }
private:
    static constexpr int order = 12;
    static constexpr double pi = 3.14159265358979323846;
    void estimatePeriod() noexcept {
        const int length = int(chronological.size());
        const int compare = length - maximumLag;
        for (int lag = minimumLag; lag <= maximumLag; ++lag) {
            float cross = 0, power = 0;
            for (int i = maximumLag; i < maximumLag + compare; ++i) {
                const float a = chronological[i], b = chronological[i - lag];
                cross += a * b;
                power += a * a + b * b;
            }
            lagScores[lag] = 2 * cross / std::max(1e-8f, power);
        }
        // A genuine period has a local peak. Select the first strong peak
        // to avoid integer-multiple octave errors on harmonic vocal material.
        float best = 0;
        for (int lag = minimumLag + 1; lag < maximumLag; ++lag)
            if (lagScores[lag] >= lagScores[lag - 1] && lagScores[lag] >= lagScores[lag + 1])
                best = std::max(best, lagScores[lag]);
        if (best < .76f) { period = 0; return; }
        for (int lag = minimumLag + 1; lag < maximumLag; ++lag) {
            const float a = lagScores[lag - 1], b = lagScores[lag], c = lagScores[lag + 1];
            if (b < best * .95f || b < a || b < c) continue;
            const float denominator = a - 2 * b + c;
            const float adjustment = std::abs(denominator) > 1e-8f
                ? std::clamp(.5f * (a - c) / denominator, -.5f, .5f) : 0.f;
            period = (lag + adjustment) * decimation;
            return;
        }
        period = 0;
    }
    void analyze() noexcept {
        const int length = int(history.size());
        for (int i = 0, j = next; i < length; ++i) {
            chronological[i] = history[j];
            work[i] = chronological[i] * window[i];
            if (++j == length) j = 0;
        }
        if (++frames % 2 == 0) estimatePeriod();
        std::array<double, order + 1> correlation{}, coefficients{}, updated{};
        for (int k = 0; k <= order; ++k)
            for (int i = k; i < length; ++i) correlation[k] += double(work[i]) * work[i - k];
        if (correlation[0] < 1e-8) {
            for (auto& magnitude : frame.logMagnitude) magnitude *= 0.5f;
            period = 0;
            ++generation;
            return;
        }
        double error = correlation[0] * 1.005;
        coefficients[0] = 1;
        for (int k = 1; k <= order; ++k) {
            double residual = correlation[k];
            for (int j = 1; j < k; ++j) residual += coefficients[j] * correlation[k - j];
            const double reflection = std::clamp(-residual / error, -0.96, 0.96);
            updated = coefficients;
            for (int j = 1; j < k; ++j) updated[j] += reflection * coefficients[k - j];
            updated[k] = reflection;
            coefficients = updated;
            error = std::max(error * (1 - reflection * reflection), correlation[0] * 1e-6);
        }
        // Bandwidth expansion reduces narrow harmonic-dependent peaks.
        float expansion = 1;
        for (int k = 1; k <= order; ++k) {
            expansion *= 0.97f;
            coefficients[k] *= expansion;
        }
        for (int b = 0; b < bins; ++b) {
            double r = 1, q = 0;
            for (int k = 1; k <= order; ++k) {
                r += coefficients[k] * real[b][k - 1];
                q += coefficients[k] * imag[b][k - 1];
            }
            const float value = float(-0.5 * std::log(std::max(1e-8, r * r + q * q)));
            frame.logMagnitude[b] += .35f * (value - frame.logMagnitude[b]);
        }
        ++generation;
    }
    std::vector<float> history, window, work, chronological, lagScores;
    std::array<std::array<float, order>, bins> real{}, imag{};
    Frame frame;
    int next = 0, counter = 0, elapsed = 0, stride = 1, decimation = 1;
    float lowpass = 0, low1 = 0, low2 = 0;
    unsigned generation = 0, frames = 0;
    int minimumLag = 2, maximumLag = 3;
    float period = 0;
};

// Two overlapping fractional read heads advance continuously. Their delay
// range is centred on the unchanged host latency; at musical unity the exact
// aligned tap is used. A fixed stable bandpass bank applies only the LPC
// envelope difference between the requested formant and the shifted pitch.
class VariableDelayShifter {
public:
    void prepare(double sampleRate, int latencySamples) {
        rate = float(sampleRate);
        latency = latencySamples;
        maximumRange = float(std::max(8, 2 * (latency - 4)));
        ring.resize(size_t(2 * latency + 8));
        step = float(1 - std::exp(-1 / (0.008 * sampleRate)));
        for (size_t i = 0; i < bands.size(); ++i) {
            auto& band = bands[i];
            band.hz = std::min(centres[i], rate * .42f);
            const float w = 6.28318530718f * band.hz / rate;
            const float alpha = std::sin(w) / 1.8f;
            band.b = alpha / (1 + alpha);
            band.a1 = -2 * std::cos(w) / (1 + alpha);
            band.a2 = (1 - alpha) / (1 + alpha);
        }
        reset();
    }
    void reset() noexcept {
        std::fill(ring.begin(), ring.end(), 0.0f);
        next = 0;
        phase = 0.5;
        range = targetRange = maximumRange;
        ratio = pitchRatio = formantRatio = 1;
        low1 = low2 = shiftBlend = 0;
        initialized = false;
        envelopeRevision = ~0u;
        for (auto& band : bands) band.z1 = band.z2 = band.gain = band.target = 0;
    }
    void setSemitones(float pitch, float formant) noexcept {
        const float newPitch = std::exp2(std::clamp(std::isfinite(pitch) ? pitch : 0.f, -48.f, 48.f) / 12);
        const float newFormant = std::exp2(std::clamp(std::isfinite(formant) ? formant : 0.f, -48.f, 48.f) / 12);
        if (initialized && newPitch == pitchRatio && newFormant == formantRatio) return;
        pitchRatio = newPitch;
        formantRatio = newFormant;
        // Remove frequencies that would fold over on upward transposition.
        lowpass = 1 - std::exp(-2.8f / std::max(1.0f, pitchRatio));
        if (!initialized) { ratio = pitchRatio; initialized = true; }
        envelopeRevision = ~0u;
    }
    float process(float sample, const VocalEnvelope& source) noexcept {
        if (source.revision() != envelopeRevision) {
            envelopeRevision = source.revision();
            const float period = source.periodSamples();
            // Make the separation of the two read heads an integer number
            // of source cycles. The delay range keeps the same centre as
            // before and can shrink at most to one period per read head.
            if (period > 0 && 2 * period <= maximumRange)
                targetRange = std::max(1.f, std::floor(maximumRange / (2 * period))) * 2 * period;
            else targetRange = maximumRange;
            for (auto& band : bands) {
                const float correction = source.envelope().logAt(band.hz / formantRatio)
                    - source.envelope().logAt(band.hz / pitchRatio);
                band.target = std::exp(std::clamp(correction, -1.0f, 1.0f)) - 1;
            }
        }
        ratio += step * (pitchRatio - ratio);
        low1 += lowpass * (sample - low1);
        low2 += lowpass * (low1 - low2);
        const float filtering = std::clamp((ratio - 1) * 2, 0.0f, 1.0f);
        ring[next] = sample + filtering * (low2 - sample);
        range += double(step) * .15 * (targetRange - range);
        phase += (1 - ratio) / range;
        if (phase >= 1) phase -= 1;
        if (phase < 0) phase += 1;
        const float p = float(phase);
        const float other = p < .5f ? p + .5f : p - .5f;
        // Smooth parabolic windows, normalized for overlap-add.
        const float w = p * (1 - p), v = other * (1 - other);
        const float weight = w * w / (w * w + v * v);
        const float shifted = weight * read(float(latency + (p - .5) * range))
            + (1 - weight) * read(float(latency + (other - .5) * range));
        const float aligned = read(float(latency));
        shiftBlend += step * ((std::abs(pitchRatio - 1) > 0.00001f ? 1.f : 0.f) - shiftBlend);
        const float signal = aligned + shiftBlend * (shifted - aligned);
        if (++next == int(ring.size())) next = 0;
        float corrected = signal;
        for (auto& band : bands) {
            band.gain += step * (band.target - band.gain);
            const float bp = band.b * signal + band.z1;
            band.z1 = band.z2 - band.a1 * bp;
            band.z2 = -band.b * signal - band.a2 * bp;
            corrected += band.gain * bp;
        }
        return corrected;
    }
private:
    float read(float delay) const noexcept {
        float position = float(next) - delay;
        if (position < 0) position += float(ring.size());
        const int a = int(position);
        const int b = a + 1 == int(ring.size()) ? 0 : a + 1;
        return ring[a] + (position - a) * (ring[b] - ring[a]);
    }
    static constexpr std::array<float, 8> centres{180, 350, 650, 1100, 1800, 2900, 4600, 7200};
    struct Band { float hz = 0, b = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0, gain = 0, target = 0; };
    std::array<Band, centres.size()> bands{};
    std::vector<float> ring;
    int latency = 0, next = 0;
    float rate = 48000, maximumRange = 1, targetRange = 1, step = 0;
    double range = 1, phase = .5;
    float ratio = 1, pitchRatio = 1, formantRatio = 1, lowpass = 1, low1 = 0, low2 = 0, shiftBlend = 0;
    bool initialized = false;
    unsigned envelopeRevision = ~0u;
};

} // namespace vocalstack
