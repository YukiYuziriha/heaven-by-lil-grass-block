#include "SpatialEqPreviewAudio.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <memory>

namespace {
constexpr double minSeconds = 5.0;
constexpr double maxSeconds = 12.0;
constexpr double analysisHz = 30.0;
constexpr int fftOrder = 11;
constexpr int fftSize = 1 << fftOrder;
constexpr int fftBins = fftSize / 2 + 1;
constexpr float floorDb = -96.0f;
constexpr float releaseDbPerFrame = 2.0f;
constexpr int releaseFrames = static_cast<int>(-floorDb / releaseDbPerFrame);
} // namespace

void SpatialEqPreviewAudio::analyze(const juce::AudioBuffer<float>& audio, double rate, double duration) {
    const int sampleCount = audio.getNumSamples();
    const int channels = audio.getNumChannels();
    const int frameCount = static_cast<int>(std::lround(duration * analysisHz));
    frames.resize(static_cast<std::size_t>(frameCount));

    // Match HEAVEN Tone's Hann coherent gain and average channel powers, not samples.
    constexpr double windowSum = (fftSize - 1) * 0.5;
    std::array<float, fftSize> window{};
    juce::dsp::WindowingFunction<float>::fillWindowingTables(
        window.data(), window.size(), juce::dsp::WindowingFunction<float>::hann, false);
    juce::dsp::FFT fft(fftOrder);
    std::array<float, fftSize * 2> work{};
    std::array<std::complex<float>, fftBins> left{};
    std::array<float, fftBins> smoothedDb{};
    smoothedDb.fill(floorDb);
    const double floorPower = std::pow(10.0, floorDb / 10.0);

    std::array<double, SpatialEqView::responseSize> displayBins{};
    for (std::size_t i = 0; i < displayBins.size(); ++i) {
        const auto x = static_cast<double>(i) / static_cast<double>(displayBins.size() - 1);
        displayBins[i] = 20.0 * std::pow(1000.0, x) * fftSize / rate;
    }

    // Prime the peak release from the loop tail so frame zero has steady-state history.
    for (int frame = -releaseFrames; frame < frameCount; ++frame) {
        const int loopFrame = frame < 0 ? frame + frameCount : frame;
        const int centre = static_cast<int>(static_cast<double>(loopFrame) * sampleCount / frameCount);
        const int start = (centre + sampleCount - fftSize / 2) % sampleCount;
        std::array<double, fftBins> power{};
        std::array<double, fftBins> sidePower{};
        const bool measureSpread = channels == 2 && frame >= 0;
        for (int channel = 0; channel < channels; ++channel) {
            const auto* samples = audio.getReadPointer(channel);
            int cursor = start;
            for (int i = 0; i < fftSize; ++i) {
                const auto value = samples[cursor];
                work[i] = std::isfinite(value) ? value * window[i] : 0.0f;
                if (++cursor == sampleCount)
                    cursor = 0;
            }
            fft.performRealOnlyForwardTransform(work.data(), true);
            for (int bin = 0; bin < fftBins; ++bin) {
                const double scale = (bin == 0 || bin == fftSize / 2 ? 1.0 : 2.0) / windowSum;
                const std::complex<float> spectrum(work[2 * bin], work[2 * bin + 1]);
                const double magnitude = std::abs(spectrum) * scale;
                if (std::isfinite(magnitude))
                    power[bin] += magnitude * magnitude;

                if (measureSpread) {
                    if (channel == 0) {
                        left[bin] = spectrum;
                    } else {
                        const auto side = (std::complex<double>(left[bin]) - std::complex<double>(spectrum))
                                          * (0.5 * scale);
                        const double energy = std::norm(side);
                        if (std::isfinite(energy))
                            sidePower[bin] = energy;
                    }
                }
            }
        }
        for (int bin = 0; bin < fftBins; ++bin) {
            const auto db = static_cast<float>(10.0 * std::log10(std::max(1.0e-12, power[bin] / channels)));
            smoothedDb[bin] = std::max(std::clamp(db, floorDb, 0.0f), smoothedDb[bin] - releaseDbPerFrame);
        }

        if (frame < 0)
            continue;

        auto& output = frames[static_cast<std::size_t>(frame)];
        for (std::size_t i = 0; i < output.level.size(); ++i) {
            const auto bin = displayBins[i];
            if (bin > fftSize / 2)
                continue;

            const auto a = static_cast<std::size_t>(bin);
            const auto b = std::min<std::size_t>(a + 1, fftBins - 1);
            const auto fraction = bin - a;
            const auto db = std::lerp(smoothedDb[a], smoothedDb[b], static_cast<float>(fraction));
            output.level[i] = (db - floorDb) / -floorDb;

            if (measureSpread) {
                // Mid + side energy equals average L/R energy. Interpolate energy before taking the share.
                const double total = 0.5 * std::lerp(power[a], power[b], fraction);
                if (total > floorPower)
                    output.spread[i] = static_cast<float>(std::clamp(std::lerp(sidePower[a], sidePower[b], fraction)
                                                                     / total, 0.0, 1.0));
            }
        }
    }
}

bool SpatialEqPreviewAudio::load(const juce::String& commandLine) {
    frames.clear();
    loopSeconds = 0.0;

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto tryFile = [&](const juce::File& file) {
        if (!file.existsAsFile())
            return false;

        const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (!reader || reader->numChannels == 0)
            return false;

        const auto rate = reader->sampleRate;
        if (!std::isfinite(rate) || rate < 8000.0 || rate > 384000.0
            || static_cast<double>(reader->lengthInSamples) < rate * minSeconds)
            return false;

        const auto count = static_cast<int>(std::min(reader->lengthInSamples,
                                                    static_cast<juce::int64>(rate * maxSeconds)));
        const int channels = static_cast<int>(std::min(reader->numChannels, 2u));
        juce::AudioBuffer<float> audio(channels, count);
        if (!reader->read(audio.getArrayOfWritePointers(), channels, 0, count))
            return false;

        loopSeconds = count / rate;
        analyze(audio, rate, loopSeconds);
        return true;
    };

    const auto path = commandLine.trim().unquoted();
    if (path.isNotEmpty() && tryFile(juce::File::getCurrentWorkingDirectory().getChildFile(path)))
        return true;

    const auto music = juce::File::getSpecialLocation(juce::File::userMusicDirectory);
    if (music.isDirectory()) {
        for (const auto& entry : juce::RangedDirectoryIterator(music, true, formats.getWildcardForAllFormats(),
                                                               juce::File::findFiles | juce::File::ignoreHiddenFiles,
                                                               juce::File::FollowSymlinks::no)) {
            if (tryFile(entry.getFile()))
                return true;
        }
    }
    return false;
}

bool SpatialEqPreviewAudio::isLoaded() const {
    return !frames.empty();
}

void SpatialEqPreviewAudio::sample(double elapsedSeconds, SpatialEqView::Samples& level) {
    SpatialEqView::Samples spread;
    sample(elapsedSeconds, level, spread);
}

void SpatialEqPreviewAudio::sample(double elapsedSeconds, SpatialEqView::Samples& level,
                                   SpatialEqView::Samples& spread) {
    if (!isLoaded() || !std::isfinite(elapsedSeconds)) {
        level.fill(0.0f);
        spread.fill(0.0f);
        return;
    }

    const auto phase = std::fmod(std::max(0.0, elapsedSeconds), loopSeconds) / loopSeconds;
    const auto position = phase * static_cast<double>(frames.size());
    const auto index = static_cast<std::size_t>(position);
    const auto fraction = static_cast<float>(position - index);
    const auto& a = frames[index % frames.size()];
    const auto& b = frames[(index + 1) % frames.size()];
    for (std::size_t i = 0; i < level.size(); ++i) {
        level[i] = std::lerp(a.level[i], b.level[i], fraction);
        spread[i] = std::lerp(a.spread[i], b.spread[i], fraction);
    }
}
