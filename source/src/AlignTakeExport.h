#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include "AlignSession.h"

namespace vocalstack {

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
