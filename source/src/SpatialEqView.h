#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <vector>

class SpatialEqView : public juce::Component
{
public:
    static constexpr int responseSize = 192;
    using Samples = std::array<float, responseSize>;

    struct Band
    {
        Samples responseDb{};
        float position = 0.5f;
        float depth = 0.0f;
        juce::Colour colour;
    };

    SpatialEqView();
    ~SpatialEqView() override;

    // Message thread only. All samples run from low to high at regular log-frequency intervals.
    // Band order is the slot identity for depth smoothing; depth runs from front (0) to back (1).
    // Position, spectrum level and spread are normalized; colour alpha is ignored.
    void setBands(const std::vector<Band>& bands);
    void setSpectrum(const Samples& level, const Samples& spread);

    // Message thread only. Interior spectrum profiles are spaced by a fraction of the full depth.
    // Defaults to 0.04 and clamps to [0.025, 0.25].
    void setSpectrumSliceSpacing(float spacing);

    // Message thread only. Freeze or resume reference spectrum motion without resetting its phase.
    // Motion is enabled by default; call this when the spectrum source pauses or resumes.
    void setSpectrumMotionEnabled(bool enabled);

    void setPalette(juce::Colour background, juce::Colour grid, juce::Colour spectrum);

    // Message thread only. Enables the EQ relief and spread-aware spectrum; off by default.
    void setReferenceStyle(bool enabled);

    // Allows redraws at the display cadence instead of capping them at 100 Hz.
    // This only changes view scheduling; it does not change the display mode or enable VRR.
    void setAllowHighRefreshRate(bool allow);

private:
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

    class Renderer;
    std::unique_ptr<Renderer> renderer;
};
