#include "SpatialEqResponse.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <utility>
#include <vector>

namespace {
using Complex = std::complex<double>;
constexpr int partitionSize = 4096;
constexpr int fftOrder = 14; // 4x zero padding per partition
constexpr int fftSize = 1 << fftOrder;
constexpr int taps = 12;
constexpr double tailLimit = 1.0e-10;
constexpr double maximumSeconds = 24.0;

class Measurement {
public:
    Measurement(double rate, double lowHz, double highHz) : sampleRate(rate) {
        eq.prepare(rate);
        for (std::size_t i = 0; i < probes.size(); ++i) {
            auto& probe = probes[i];
            const auto hz = lowHz * std::pow(highHz / lowHz, double(i) / (probes.size() - 1));
            if (hz > rate * 0.5)
                continue; // No digital response to display here; leave the delta neutral.
            probe.available = true;
            const auto bin = hz * fftSize / rate;
            const auto first = static_cast<int>(bin) - (taps / 2 - 1);
            for (int j = 0; j < taps; ++j) {
                probe.indices[j] = (first + j + fftSize) % fftSize;
                auto& weight = probe.weights[j];
                weight = 1.0;
                for (int k = 0; k < taps; ++k)
                    if (k != j)
                        weight *= (bin - (first + k)) / (j - k);
            }
            const auto angle = -juce::MathConstants<double>::twoPi * hz / rate;
            probe.initialPhase = std::polar(1.0, angle * (partitionSize / 2));
            probe.phaseStep = std::polar(1.0, angle * partitionSize);
        }
    }

    template <typename Cancelled>
    bool measure(vocalstack::SpatialEqBandSettings band, SpatialEqView::Samples& response, Cancelled cancelled) {

        vocalstack::SpatialEqSettings settings;
        band.depth = 0.0f;
        band.dynamicMode = vocalstack::SpatialEqDynamicMode::Off;
        settings.bands.front() = band;
        eq.setSettings(settings);
        eq.reset();

        for (auto& probe : probes) {
            probe.sum = {};
            probe.phase = probe.initialPhase;
        }

        // The impulse is finite: stop after two quiet partitions, once at least
        // eight centre-frequency periods have elapsed, or at the hard time cap.
        const auto minFrames = 8.0 * sampleRate / band.frequency;
        const auto maxFrames = static_cast<int>(maximumSeconds * sampleRate);
        int quietPartitions = 0;
        for (int offset = 0; offset < maxFrames; offset += partitionSize) {
            if (cancelled())
                return false;
            left.fill(0.0f);
            right.fill(0.0f);
            if (offset == 0)
                left[0] = right[0] = 1.0f;
            const auto frames = std::min(partitionSize, maxFrames - offset);
            eq.process(left.data(), right.data(), frames);

            std::fill(input.begin(), input.end(), juce::dsp::Complex<float>{});
            double tail = 0.0;
            for (int i = 0; i < frames; ++i) {
                const auto index = (i - partitionSize / 2 + fftSize) % fftSize;
                input[index] = left[i];
                tail += std::abs(left[i]);
            }
            if (tail > 0.0) {
                fft.perform(input.data(), output.data(), false);
                for (auto& probe : probes) {
                    if (!probe.available)
                        continue;
                    // Interpolate complex FFT bins on the exact log grid, not
                    // magnitudes. Centering bounds phase variation between bins;
                    // summing phase-aligned partitions retains long, narrow tails.
                    Complex value{};
                    for (int j = 0; j < taps; ++j)
                        value += probe.weights[j] * Complex(output[probe.indices[j]]);
                    probe.sum += probe.phase * value;
                }
            }
            for (auto& probe : probes)
                probe.phase *= probe.phaseStep;
            quietPartitions = tail < tailLimit ? quietPartitions + 1 : 0;
            if (quietPartitions >= 2 && offset + frames >= minFrames)
                break;
        }
        // Float FFTs and the magnitude floor limit very deep nulls. The shared
        // view draws 192 log-frequency samples, so extrema between columns are
        // not necessarily visible even when the underlying impulse has decayed.
        for (std::size_t i = 0; i < probes.size(); ++i)
            response[i] = probes[i].available
                ? static_cast<float>(20.0 * std::log10(std::max(1.0e-6, std::abs(probes[i].sum)))) : 0.0f;
        return true;
    }

private:
    struct Probe {
        bool available = false;
        std::array<int, taps> indices{};
        std::array<double, taps> weights{};
        Complex initialPhase{}, phaseStep{}, phase{}, sum{};
    };

    const double sampleRate;
    vocalstack::SpatialEq eq;
    juce::dsp::FFT fft{fftOrder};
    std::vector<juce::dsp::Complex<float>> input = std::vector<juce::dsp::Complex<float>>(fftSize);
    std::vector<juce::dsp::Complex<float>> output = std::vector<juce::dsp::Complex<float>>(fftSize);
    std::array<float, partitionSize> left{}, right{};
    std::array<Probe, SpatialEqView::responseSize> probes{};
};
} // namespace

SpatialEqResponse::SpatialEqResponse(double rate, double low, double high, Delivery delivery)
    : juce::Thread("Spatial EQ response"), sampleRate(rate), lowHz(low), highHz(high),
      deliver(std::move(delivery)) {
    startThread();
}

SpatialEqResponse::~SpatialEqResponse() {
    signalThreadShouldExit();
    notify();
    waitForThreadToExit(-1);
    cancelPendingUpdate();
}

SpatialEqResponse::Revision SpatialEqResponse::request(
    std::size_t slot, const vocalstack::SpatialEqBandSettings& band) {
    const auto revision = ++nextRevision;
    {
        const std::lock_guard lock(mutex);
        latest[slot] = revision;
        pending[slot] = Request{revision, band};
        ready[slot].reset();
    }
    notify();
    return revision;
}

void SpatialEqResponse::discard(std::size_t slot) {
    const std::lock_guard lock(mutex);
    latest[slot] = 0;
    pending[slot].reset();
    ready[slot].reset();
}

void SpatialEqResponse::run() {
    Measurement measurement(sampleRate, lowHz, highHz);
    while (!threadShouldExit()) {
        std::optional<Request> job;
        std::size_t slot = 0;
        {
            const std::lock_guard lock(mutex);
            for (std::size_t i = 0; i < pending.size(); ++i) {
                if (pending[i] && (!job || pending[i]->revision < job->revision)) {
                    slot = i;
                    job = pending[i];
                }
            }
            if (job)
                pending[slot].reset();
        }
        if (!job) {
            wait(-1);
            continue;
        }
        Result result{job->revision, {}};
        if (!measurement.measure(job->band, result.samples, [this, slot, revision = job->revision] {
                const std::lock_guard lock(mutex);
                return threadShouldExit() || latest[slot] != revision;
            }))
            continue;
        {
            const std::lock_guard lock(mutex);
            if (latest[slot] != result.revision)
                continue;
            ready[slot] = result;
        }
        triggerAsyncUpdate();
    }
}

void SpatialEqResponse::handleAsyncUpdate() {
    decltype(ready) results;
    {
        const std::lock_guard lock(mutex);
        results.swap(ready);
    }
    for (std::size_t i = 0; i < results.size(); ++i)
        if (results[i])
            deliver(i, results[i]->revision, results[i]->samples);
}
