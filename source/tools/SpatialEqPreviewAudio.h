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
    void sample(double elapsedSeconds, SpatialEqView::Samples& level);
    // Spread is the first stereo pair's side-energy share on the same log bins as level.
    void sample(double elapsedSeconds, SpatialEqView::Samples& level, SpatialEqView::Samples& spread);

private:
    struct Frame {
        SpatialEqView::Samples level{};
        SpatialEqView::Samples spread{};
    };

    void analyze(const juce::AudioBuffer<float>& audio, double rate, double duration);
    std::vector<Frame> frames;
    double loopSeconds = 0.0;
};
