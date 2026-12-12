#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include "AlignSession.h"

namespace vocalstack {

inline bool writeAlignedStereoWav(const std::vector<float>& left, const std::vector<float>& right,
                                  unsigned rate, const juce::File& destination) {
    if (left.empty() || left.size() != right.size() || rate == 0 || left.size() > size_t(std::numeric_limits<int>::max())) return false;
    juce::TemporaryFile temporary(destination);
    std::unique_ptr<juce::OutputStream> stream = temporary.getFile().createOutputStream();
    if (!stream) return false;
    using Options = juce::AudioFormatWriterOptions;
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor(stream, Options{}.withSampleRate(rate)
        .withNumChannels(2).withBitsPerSample(32).withSampleFormat(Options::SampleFormat::floatingPoint));
    if (!writer) return false;
    const float* samples[] = {left.data(), right.data()};
    if (!writer->writeFromFloatArrays(samples, 2, static_cast<int>(left.size())) || !writer->flush()) return false;
    writer.reset();
    return temporary.overwriteTargetFileWithTemporary();
}

inline bool writeAlignedWav(const heaven::align::Session::Take& take, const juce::File& destination) {
    if (take.aligned.empty() || take.sampleRate == 0) return false;

    juce::TemporaryFile temporary(destination);
    std::unique_ptr<juce::OutputStream> stream = temporary.getFile().createOutputStream();
    if (!stream) return false;

    using Options = juce::AudioFormatWriterOptions;
    juce::WavAudioFormat format;
    auto writer = format.createWriterFor(stream, Options{}.withSampleRate(take.sampleRate)
        .withNumChannels(1).withBitsPerSample(32).withSampleFormat(Options::SampleFormat::floatingPoint));
    if (!writer) return false;

    const float* samples[] = {take.aligned.data()};
    if (!writer->writeFromFloatArrays(samples, 1, static_cast<int>(take.aligned.size()))
        || !writer->flush()) return false;

    writer.reset();
    return temporary.overwriteTargetFileWithTemporary();
}

} // namespace vocalstack
