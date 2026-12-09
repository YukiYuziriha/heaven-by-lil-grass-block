#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class SpatialEqView : public juce::Component
{
public:
    enum class CameraView { threeD, top, front };

    // Message thread only. Starts in threeD; notifies only on actual mode changes,
    // whether requested here or triggered by middle-mouse orbit.
    void setCameraView(CameraView view);
    std::function<void(CameraView)> onCameraViewChanged;

    static constexpr int responseSize = 192;
    using Samples = std::array<float, responseSize>;

    struct Band
    {
        Samples responseDb{};
        float position = 0.5f;
        float depth = 0.0f;
        juce::Colour colour;
        int slot = -1; // Optional stable automation identity; -1 uses display order.
        std::optional<float> measuredPosition{}; // Translate cached samples during a frequency edit.
        struct Motion {
            Samples responseDb{};
            float position = 0.5f;
            int validSamples = responseSize; // Do not extend the trace past Nyquist.
            bool operator==(const Motion&) const = default;
        };
        std::optional<Motion> motion{}; // Measured separately; never used for editing or spectrum.
    };

    SpatialEqView();
    ~SpatialEqView() override;

    // Message thread only. All samples run from low to high at regular log-frequency intervals.
    // Band order is the slot identity for depth smoothing; depth runs from front (0) to back (1).
    // Position, spectrum level and spread are normalized; colour alpha is ignored.
    void setBands(const std::vector<Band>& bands);
    void setSpectrum(const Samples& level, const Samples& spread);

    struct BandEditCallbacks
    {
        std::function<void(float position, float gainDb)> add;
        std::function<void(std::size_t)> select, remove;
        std::function<void(std::size_t, float position, float gainDb)> move;
        std::function<void(std::size_t, float delta)> adjustQ;
        std::function<void(std::size_t, float position)> moveFrequency{};
        std::function<void(float position, float gainDb, float depth)> addAtDepth{};
        std::function<void()> endMove{};
        std::function<void(std::size_t, float position, float gainDeltaDb)> moveByGainDelta{};
    };

    // Message thread only. All callbacks are optional; add requests a bell at depth 0.
    // addAtDepth handles response-trace clicks at the source band's configured depth [0, 1].
    // Position is normalized on the log axis; gain is in dB; Q delta is the signed wheel delta.
    // In Top, add starts at 0 dB and drags use moveFrequency only (no gain or depth edits).
    // If moveFrequency is unset, Top still allows selection, removal, addition and Q edits.
    // Indices refer to setBands order. The caller applies edits and supplies updated snapshots.
    void setBandEditCallbacks(BandEditCallbacks callbacks);
    void setSelectedBand(int index); // -1 clears the highlight; does not call select.

    // Message thread only. Interior spectrum profiles are spaced by a fraction of the full depth.
    // Defaults to 0.04 and clamps to [0.025, 0.25].
    void setSpectrumSliceSpacing(float spacing);


    void setPalette(juce::Colour background, juce::Colour grid, juce::Colour spectrum);

    // Message thread only. Overrides Band::colour using the same smoothed depth as the geometry.
    void setBandDepthColours(juce::Colour front, juce::Colour back);

    // Front framing becomes height-limited beyond this aspect ratio.
    static constexpr float preferredPlotAspectRatio() noexcept { return 4.0f / 2.28f; }

    // Message thread only. Enables the EQ relief; off by default.
    void setReferenceStyle(bool enabled);

    void setDeltaColours(juce::Colour boost, juce::Colour cut);
    void cancelBandEdit();
   #if JUCE_WINDOWS
    // Message thread only. On release the preview remains under the native surface during reattach.
    void setRoutingDragPreview(bool enabled);
   #endif

    // Allows redraws at the display cadence instead of capping them at 100 Hz.
    // This only changes view scheduling; it does not change the display mode or enable VRR.
    void setAllowHighRefreshRate(bool allow);

private:
    void paint(juce::Graphics&) override;
   #if JUCE_WINDOWS
    void resized() override;
   #endif
    void visibilityChanged() override;
    void parentHierarchyChanged() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    void notifyCameraViewChanged();

    BandEditCallbacks bandEdits;
    struct TraceAdd
    {
        float position, gainDb, depth;
    };

    struct EditGesture
    {
        int firstClickBand = -1, doubleClickBand = -1, dragBand = -1;
        bool pendingAdd = false, dragging = false;
        std::optional<TraceAdd> traceAdd;
        float planeZ = 0.0f;
        juce::Point<float> gainStart;
        juce::Point<float> grabOffset;
    } edit;

    class Renderer;
    std::unique_ptr<Renderer> renderer;
   #if JUCE_WINDOWS
    juce::Image routingDragPreview;
    bool routingDragActive = false;
   #endif
};
