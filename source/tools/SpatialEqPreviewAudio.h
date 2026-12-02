#pragma once

#include "SpatialEqView.h"

#include <vector>

namespace juce {
template <typename Type> class AudioBuffer;
}

class SpatialEqPreviewAudio {
public:
    SpatialEqPreviewAudio() = default;

    // Optionally takes a single file path; otherwise searches the user's Music folder.
    bool load(const juce::String& commandLine);
    bool isLoaded() const;
    double getSampleRate() const { return sampleRate; } // Zero when no file was decoded.
    void sample(double elapsedSeconds, SpatialEqView::Samples& level) const;

private:
    void analyze(const juce::AudioBuffer<float>& audio, double rate, double duration);
    std::vector<SpatialEqView::Samples> frames;
    double sampleRate = 0.0;
    double loopSeconds = 0.0;
};
