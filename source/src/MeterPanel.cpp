#include "MeterPanel.h"
#include "VolumeMatchControls.h"
#include <algorithm>
#include <cmath>

namespace vocalstack {
namespace {
using namespace juce;

Colour rgb(uint32_t hex) { return Colour(0xff000000u | hex); }

void text(Theme theme, Graphics& g, const String& value, Rectangle<float> area, Colour colour,
          float size, bool bold = false) {
    g.setFont(themeFont(theme, size, bold ? Font::bold : Font::plain));
    g.setColour(colour);
    g.drawText(value, area, Justification::centred, false);
}

constexpr float floorDb = -60.0f, ceilingDb = 6.0f;
constexpr std::array<int, 9> scaleDb{-60, -48, -36, -24, -18, -12, -6, 0, 6};
constexpr int panelWidth = 244, panelHeight = 246;
const Rectangle<int> gainMatchArea{8, 215, panelWidth - 16, VolumeMatchControls::rowHeight};

AffineTransform panelScale(const Component& panel) {
    return AffineTransform::scale(static_cast<float>(panel.getWidth()) / panelWidth,
                                 static_cast<float>(panel.getHeight()) / panelHeight);
}

float sampleDb(float gain) {
    return std::isfinite(gain) && gain > 0.0f
        ? std::max(-160.0f, 20.0f * std::log10(gain)) : -160.0f;
}

String signedDb(float db) {
    if (std::abs(db) < 0.05f)
        db = 0.0f;
    return (db >= 0.0f ? "+" : "") + String(db, 1);
}

String maximumText(float peak) {
    return "MAX " + (peak > 0.0f && std::isfinite(peak) ? signedDb(sampleDb(peak)) : String("-inf"));
}
}

MeterPanel::MeterPanel() {
    setName("Input and output sample meters");
    setTitle("Sample meters; click to clear peaks and clips");
    setTooltip("All meters are dBFS. RMS fill = signal energy; white PK = sample peak; "
               "amber HOLD = DSP-supplied 1.5 s sample-peak hold.\n"
               "MAX = highest sample peak in the active channels since reset. "
               "Red CLIP = latched sample overload. MONO uses one M lane, stereo uses L/R.\n"

               "Click the meters to request clearing "
               "held peaks, maximum peaks and clip latches. Live RMS/PK continue.");
    setOpaque(true);
    setMouseCursor(MouseCursor::PointingHandCursor);
    setWantsKeyboardFocus(false);
    setMouseClickGrabsKeyboardFocus(false);
}

void MeterPanel::setGainMatch(Component& controls) {
    if (auto* previous = gainMatch.getComponent(); previous != nullptr && previous != &controls
        && previous->getParentComponent() == this)
        removeChildComponent(previous);

    gainMatch = &controls;
    addAndMakeVisible(controls);
    resized();
}

void MeterPanel::resized() {
    if (auto* controls = gainMatch.getComponent(); controls != nullptr && controls->getParentComponent() == this)
        controls->setBounds(gainMatchArea.toFloat().transformedBy(panelScale(*this)).toNearestInt());
}

void MeterPanel::setMeters(const Meters& snapshot) {
    meters = snapshot;
    repaint();
}

void MeterPanel::setNeon(bool enabled) {
    if (neon != enabled) {
        neon = enabled;
        repaint();
    }
}

void MeterPanel::mouseDown(const MouseEvent& event) {
    if (event.mods.isLeftButtonDown() && onReset)
        onReset();
}


void MeterPanel::paint(Graphics& g) {
    const auto selectedTheme = componentTheme(*this, neon);
    const auto p = themePalette(*this, neon);
    const bool device = selectedTheme == Theme::device;
    g.fillAll(p.background);
    const auto background = p.panel;
    const auto border = p.border;
    const auto foreground = device ? rgb(0xf4f4ea) : p.text;
    const auto muted = device ? rgb(0xbabdb3) : p.muted;
    const auto good = p.secondary;
    // Amber/red retain their metering meanings in every skin.
    const auto holdColour = rgb(device ? 0xf5a24b : 0xf8de6b);
    const auto overload = rgb(0xff726e);
    const auto track = selectedTheme == Theme::neon ? p.background : p.inset;

    // Share the reference geometry between the painted meter and the child row.
    Graphics::ScopedSaveState state(g);
    g.addTransform(panelScale(*this));
    const Rectangle<float> frame{0.5f, 0.5f, panelWidth - 1.0f, panelHeight - 1.0f};
    frameMaterial.paint(g, frame.toNearestInt(), background, p.accent, fluidAnimationSeconds(*this), .35f);
    g.setColour(hasKeyboardFocus(false) ? good : border);
    g.drawRect(frame, hasKeyboardFocus(false) ? 2.0f : 1.0f);
    g.setColour(selectedTheme == Theme::spectral ? p.border : good);
    g.fillRect(6.0f, 1.0f, 232.0f, selectedTheme == Theme::spectral ? 1.0f : 2.0f);

    constexpr float top = 66.0f, bottom = 169.0f;
    constexpr float clipY = 177.0f, legendY = 194.0f;
    const auto yForDb = [](float db) {
        return bottom - (jlimit(floorDb, ceilingDb, db) - floorDb)
                        / (ceilingDb - floorDb) * (bottom - top);
    };
    text(selectedTheme, g, "SAMPLE", {100, 8, 44, 16}, muted, 8.5f, true);
    text(selectedTheme, g, "dBFS", {100, 25, 44, 17}, foreground, 11.0f, true);

    for (const int db : scaleDb) {
        const auto y = yForDb(static_cast<float>(db));
        g.setColour(db == 0 ? muted.withAlpha(0.65f) : border);
        for (const float x : {14.0f, 154.0f})
            g.drawHorizontalLine(roundToInt(y), x, x + 68.0f);
        text(selectedTheme, g, db > 0 ? "+" + String(db) : String(db), {102, y - 7.0f, 40, 14},
             db >= 0 ? holdColour : muted, 9.5f, db == 0);
    }

    const auto drawGroup = [&](const std::array<MeterReading, 2>& readings,
                               int channelCount, float x, const String& name) {
        const int channels = jlimit(0, 2, channelCount);
        float maximum = 0.0f;
        bool clipped = false;
        for (int i = 0; i < channels; ++i) {
            const auto& reading = readings[static_cast<size_t>(i)];
            if (std::isfinite(reading.maxPeak))
                maximum = std::max(maximum, reading.maxPeak);
            clipped = clipped || reading.clipped;
        }
        text(selectedTheme, g, name + (channels == 1 ? " / MONO" : channels == 2 ? " / STEREO" : " / OFF"),
             {x, 8, 96, 18}, foreground, 11.0f, true);
        text(selectedTheme, g, channels == 0 ? String("MAX --") : maximumText(maximum),
             {x, 27, 96, 18}, clipped ? overload : foreground, 11.0f, true);

        for (int i = 0; i < channels; ++i) {
            const auto& reading = readings[static_cast<size_t>(i)];
            const float laneX = x + (channels == 1 ? 35.0f : 18.0f + 34.0f * i);
            text(selectedTheme, g, channels == 1 ? "M" : i == 0 ? "L" : "R",
                 {laneX - 3, 45, 24, 17}, muted, 10.0f, true);
            const Rectangle<float> lane{laneX, top, 18.0f, bottom - top};
            g.setColour(track);
            g.fillRect(lane);

            const auto rmsDb = sampleDb(reading.rms);
            const auto rmsY = yForDb(rmsDb);
            g.setColour(good);
            g.fillRect(Rectangle<float>{laneX, rmsY, 18.0f, bottom - rmsY});
            if (rmsDb > -12.0f) {
                g.setColour(holdColour);
                g.fillRect(Rectangle<float>{laneX, rmsY, 18.0f, yForDb(-12.0f) - rmsY});
            }
            if (rmsDb > 0.0f) {
                g.setColour(overload);
                g.fillRect(Rectangle<float>{laneX, rmsY, 18.0f, yForDb(0.0f) - rmsY});
            }
            // Keep calibration visible over both the track and the RMS fill.
            for (const int db : scaleDb) {
                g.setColour(db == 0 ? foreground.withAlpha(0.6f) : background.withAlpha(0.65f));
                g.drawHorizontalLine(roundToInt(yForDb(static_cast<float>(db))), laneX, laneX + 18);
            }
            if (std::isfinite(reading.heldPeak) && reading.heldPeak > 0.0f) {
                g.setColour(holdColour);
                g.drawLine(laneX - 4, yForDb(sampleDb(reading.heldPeak)),
                           laneX + 22, yForDb(sampleDb(reading.heldPeak)), 2.0f);
            }
            if (std::isfinite(reading.peak) && reading.peak > 0.0f) {
                g.setColour(foreground);
                g.drawLine(laneX - 1, yForDb(sampleDb(reading.peak)),
                           laneX + 19, yForDb(sampleDb(reading.peak)), 1.4f);
            }
        }

        const Rectangle<float> clipBadge{x + 24, clipY, 48, 16};
        g.setColour(clipped ? overload : track);
        g.fillRect(clipBadge);
        text(selectedTheme, g, "CLIP", clipBadge, clipped ? rgb(0x17171c) : muted, 10.0f, true);
    };
    drawGroup(meters.input, meters.inputChannels, 4.0f, "IN");
    drawGroup(meters.output, meters.outputChannels, 144.0f, "OUT");
    text(selectedTheme, g, "CLEAR", {99, clipY, 46, 16}, muted, 9.5f, true);

    g.setColour(good);
    g.fillRect(13.0f, legendY + 4.0f, 8.0f, 8.0f);
    text(selectedTheme, g, "RMS", {24, legendY, 34, 16}, muted, 10.0f);
    g.setColour(foreground);
    g.drawLine(65.0f, legendY + 8.0f, 76.0f, legendY + 8.0f, 1.4f);
    text(selectedTheme, g, "PK", {80, legendY, 25, 16}, muted, 10.0f);
    g.setColour(holdColour);
    g.drawLine(114.0f, legendY + 8.0f, 130.0f, legendY + 8.0f, 2.0f);
    text(selectedTheme, g, "HOLD 1.5s", {133, legendY, 97, 16}, muted, 10.0f);

    g.setColour(border);
    g.drawHorizontalLine(gainMatchArea.getY() - 4, static_cast<float>(gainMatchArea.getX()),
                         static_cast<float>(gainMatchArea.getRight()));
}

} // namespace vocalstack
