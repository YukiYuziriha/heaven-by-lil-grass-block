#include <juce_gui_basics/juce_gui_basics.h>
#include "FluidBackground.h"
#include "SpatialEqView.h"
#include "SpatialEqPreviewAudio.h"
#include "SpatialEqResponse.h"

// The standalone target does not depend on the plugin's generated font assets.
#if __has_include(<BinaryData.h>)
 #include "VisualTheme.h"
 #define SPATIAL_PREVIEW_SHARED_THEME 1
#else
 #define SPATIAL_PREVIEW_SHARED_THEME 0
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace {
constexpr double lowHz = 20.0;
constexpr double highHz = 20000.0;
constexpr double fallbackSampleRate = 48000.0;
constexpr int spectrumRefreshHz = 60;
constexpr double defaultSliceSpacingPercent = 4.0;
constexpr double gainLimit = 30.0;
constexpr double minimumQ = 0.1;
constexpr double maximumQ = 30.0;
constexpr double defaultQ = vocalstack::SpatialEqBandSettings{}.q;
constexpr double defaultDepthPercent = 0.0;
constexpr std::size_t maxBands = vocalstack::SpatialEqSettings::bandCount;
using Shape = vocalstack::SpatialEqShape;
using Filter = vocalstack::SpatialEqBandSettings;

using Samples = SpatialEqView::Samples;
using CameraView = SpatialEqView::CameraView;
using vocalstack::FluidBackground;

#if SPATIAL_PREVIEW_SHARED_THEME
using PreviewLookAndFeel = vocalstack::PixelLookAndFeel;
using ActionButton = vocalstack::ActionTextButton;
const auto [background, panel, inset, border, ink, muted, accent, secondary] =
    vocalstack::themePalette(vocalstack::Theme::neon);

juce::Font neonFont(float height, int style = juce::Font::plain) {
    return vocalstack::themeFont(vocalstack::Theme::neon, height, style);
}
#else
using PreviewLookAndFeel = juce::LookAndFeel_V4;
using ActionButton = juce::TextButton;
// Match VisualTheme's Neon tokens in the asset-free standalone target.
const auto [background, panel, inset, border, ink, muted, accent, secondary] =
    std::array{juce::Colour(0xff090d17), juce::Colour(0xff111827), juce::Colour(0xff0c1220),
               juce::Colour(0xff2b3a53), juce::Colour(0xfff1f5ff), juce::Colour(0xff9eafc8),
               juce::Colour(0xffff4ca0), juce::Colour(0xff64f5e3)};

juce::Font neonFont(float height, int style = juce::Font::plain) {
    static const auto family = juce::Font::findAllTypefaceStyles("Oxanium").isEmpty()
        ? juce::Font::getSystemUIFontName() : juce::String("Oxanium");
    return juce::Font(juce::FontOptions(family, height + 2.0f, style));
}
#endif

void drawLabel(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area,
               juce::Colour colour, float height, int style = juce::Font::plain,
               juce::Justification alignment = juce::Justification::centredLeft) {
    g.setColour(colour);
    const auto font = neonFont(height, style);
    const auto width = juce::GlyphArrangement::getStringWidth(font, text);
    const auto scale = juce::jmin(1.0f, float(area.getHeight()) / font.getHeight(),
                                  float(area.getWidth()) / juce::jmax(1.0f, width));
    if (scale > 0.0f) {
        g.setFont(font.withHeight(font.getHeight() * scale));
        g.drawText(text, area, alignment, false);
    }
}

class PreviewStyle final : public PreviewLookAndFeel {
public:
    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float value,
                          float start, float end, juce::Slider& slider) override {
        const auto centre = juce::Rectangle<int>(x, y, w, h).toFloat().getCentre();
        const auto radius = 0.5f * static_cast<float>(juce::jmin(w, h)) - 4.0f;
        if (radius <= 4.0f)
            return;
        const auto width = juce::jmin(8.0f, radius * 0.38f);
        const auto ring = radius - width * 0.5f;
        const auto tint = slider.findColour(juce::Slider::trackColourId);
        const auto angle = start + value * (end - start);
        const bool bipolar = slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0;
        const auto origin = bipolar ? start + static_cast<float>(slider.valueToProportionOfLength(0.0))
                                             * (end - start) : start;
        const auto stroke = juce::PathStrokeType(width, juce::PathStrokeType::curved, juce::PathStrokeType::butt);
        juce::Path track;
        track.addCentredArc(centre.x, centre.y, ring, ring, 0.0f, start, end, true);
        g.setColour(border);
        g.strokePath(track, stroke);
        if (std::abs(angle - origin) > 0.001f) {
            juce::Path progress, mask;
            progress.addCentredArc(centre.x, centre.y, ring, ring, 0.0f,
                                   juce::jmin(angle, origin), juce::jmax(angle, origin), true);
            stroke.createStrokedPath(mask, progress);
            const juce::Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(mask);
            dialMaterial.paint(g, juce::Rectangle<float>(radius * 2, radius * 2).withCentre(centre)
                                      .getSmallestIntegerContainer(), tint, accent, 0.0, 0.45f, 24);
        }
        const auto faceRadius = juce::jmax(1.0f, radius - width - 2.0f);
        const auto face = juce::Rectangle<float>(faceRadius * 2, faceRadius * 2).withCentre(centre);
        g.setGradientFill(juce::ColourGradient(border, face.getTopLeft(), inset, face.getBottomLeft(), false));
        g.fillEllipse(face);
        g.setColour(inset);
        g.drawEllipse(face, 1.0f);
        g.setColour(ink);
        g.drawLine({centre.getPointOnCircumference(faceRadius * 0.4f, angle),
                    centre.getPointOnCircumference(faceRadius * 0.85f, angle)}, 2.0f);
        if (bipolar)
            g.drawLine({centre.getPointOnCircumference(radius + 1.0f, origin),
                        centre.getPointOnCircumference(radius + 3.0f, origin)}, 1.0f);
    }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float value,
                          float minimum, float maximum, juce::Slider::SliderStyle sliderStyle,
                          juce::Slider& slider) override {
        if (sliderStyle != juce::Slider::LinearHorizontal) {
            juce::LookAndFeel_V4::drawLinearSlider(g, x, y, w, h, value, minimum, maximum, sliderStyle, slider);
            return;
        }
        if (w <= 0 || h <= 0)
            return;

        const auto tint = slider.findColour(juce::Slider::trackColourId);
        const auto track = juce::Rectangle<int>(x, y, w, h).toFloat().withSizeKeepingCentre(
            static_cast<float>(w), 4.0f);
        const auto position = juce::jlimit(track.getX(), track.getRight(), value);
        g.setColour(border);
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(tint);
        g.fillRoundedRectangle(track.withRight(position), 2.0f);
        const auto thumb = juce::Rectangle<float>(10.0f, 14.0f).withCentre({position, track.getCentreY()});
        g.setColour(inset);
        g.fillRoundedRectangle(thumb, 2.0f);
        g.setColour(slider.isMouseOverOrDragging() || slider.hasKeyboardFocus(true) ? ink : tint);
        g.drawRoundedRectangle(thumb, 2.0f, 1.0f);
    }

    juce::Label* createSliderTextBox(juce::Slider& slider) override {
        auto* label = juce::LookAndFeel_V4::createSliderTextBox(slider);
        label->setFont(neonFont(12.5f));
        label->setBorderSize(juce::BorderSize<int>(0, 2, 0, 2));
        label->setColour(juce::TextEditor::focusedOutlineColourId, slider.findColour(juce::Slider::trackColourId));
        return label;
    }

#if !SPATIAL_PREVIEW_SHARED_THEME
    juce::Font getComboBoxFont(juce::ComboBox&) override { return neonFont(12.5f); }
    juce::Font getPopupMenuFont() override { return neonFont(12.5f); }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& base,
                              bool hover, bool down) override {
        const auto area = button.getLocalBounds();
        auto fill = down ? base.darker(0.12f) : hover ? base.brighter(0.12f) : base;
        fill = inset.interpolatedWith(fill.withAlpha(1.0f), fill.getFloatAlpha());
        if (!button.isEnabled())
            fill = fill.interpolatedWith(inset, 0.65f);
        buttonMaterial.paint(g, button, area, fill, accent);
        g.setColour(button.findColour(juce::ComboBox::outlineColourId));
        g.drawRect(area);
    }

    juce::Font getTextButtonFont(juce::TextButton&, int) override {
        return neonFont(12.5f, juce::Font::bold);
    }

    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool hover, bool down) override {
        const auto area = button.getLocalBounds();
        buttonMaterial.paint(g, button, area, down ? panel : inset, accent);
        g.setColour(hover || button.hasKeyboardFocus(false) ? accent : border);
        g.drawRect(area);
        auto label = area.reduced(8, 0);
        const auto check = label.removeFromLeft(12).withSizeKeepingCentre(12, 12);
        g.setColour(muted);
        g.drawRect(check);
        if (button.getToggleState()) {
            g.setColour(accent);
            g.fillRect(check.reduced(3));
        }
        ::drawLabel(g, button.getButtonText(), label.withTrimmedLeft(7), ink, 12.5f);
    }
#endif

private:
    FluidBackground dialMaterial{FluidBackground::Material::control};
#if !SPATIAL_PREVIEW_SHARED_THEME
    vocalstack::ButtonFluidBackground buttonMaterial;
#endif
};

double frequencyAt(double position) {
    return lowHz * std::pow(highHz / lowHz, std::clamp(position, 0.0, 1.0));
}

float positionAt(double frequency) {
    return static_cast<float>(std::log(frequency / lowHz) / std::log(highHz / lowHz));
}

juce::Colour bandColour(std::size_t slot) {
    return accent.interpolatedWith(secondary, float(slot) / float(maxBands - 1));
}

constexpr std::array shapes{
    Shape::Bell, Shape::LowShelf, Shape::HighShelf, Shape::LowCut, Shape::HighCut, Shape::Notch, Shape::BandPass};
constexpr std::array<const char*, shapes.size()> shapeLabels{
    "Bell", "Low shelf", "High shelf", "Low cut", "High cut", "Notch", "Band pass"};
constexpr std::array cutSlopes{6, 12, 18, 24, 36, 48, 72, 96};

bool hasGain(Shape shape) { return shape == Shape::Bell || shape == Shape::LowShelf || shape == Shape::HighShelf; }
bool isCut(Shape shape) { return shape == Shape::LowCut || shape == Shape::HighCut; }
bool hasQ(const Filter& filter) { return !isCut(filter.shape) || filter.slopeDbPerOctave != 6; }
double qMinimum(const Filter& filter) {
    return filter.shape == Shape::Bell && filter.gainDb > 0.0f ? 0.5 : minimumQ;
}

struct BandState {
    std::size_t slot;
    Filter filter;
    double depthPercent;
    SpatialEqView::Band plot;
    SpatialEqResponse::Revision responseRevision = 0;

    BandState(std::size_t bandSlot, float frequency, float gainDb, double depth)
        : slot(bandSlot), depthPercent(depth) {
        filter.active = true;
        filter.frequency = frequency;
        filter.gainDb = gainDb;
        plot.position = positionAt(frequency);
        plot.colour = bandColour(slot);
        updateDepth();
    }

    void updateDepth() { plot.depth = static_cast<float>(depthPercent / 100.0); }
};

void styleButton(juce::TextButton& button) {
    button.setMouseClickGrabsKeyboardFocus(false);
    button.setColour(juce::ComboBox::outlineColourId, border);
    button.setColour(juce::TextButton::buttonColourId, inset);
    button.setColour(juce::TextButton::buttonOnColourId, accent.withAlpha(0.25f));
    button.setColour(juce::TextButton::textColourOffId, ink);
    button.setColour(juce::TextButton::textColourOnId, ink);
}

class BandControls final : public juce::Component {
public:
    enum Field { frequencyField, gainField, qField, depthField, shapeField, slopeField };
    std::function<void(Field, double)> onEdit;
    std::function<void()> onRemove;

    BandControls() {
        configureSlider(frequency, frequencyField, "Frequency", lowHz, highHz, 1.0, 1000.0, {}, 632.0);
        frequency.textFromValueFunction = [](double hz) {
            return hz >= 1000.0 ? juce::String(hz / 1000.0, hz < 10000.0 ? 2 : 1) + " kHz"
                                : juce::String(hz, 0) + " Hz";
        };
        frequency.valueFromTextFunction = [](const juce::String& text) {
            return text.getDoubleValue() * (text.containsIgnoreCase("k") ? 1000.0 : 1.0);
        };
        configureSlider(gain, gainField, "Gain", -gainLimit, gainLimit, 0.1, 0.0, " dB");
        configureSlider(q, qField, "Q", minimumQ, maximumQ, 0.001, defaultQ, {}, 1.2);
        configureSlider(depth, depthField, "Depth", 0.0, 100.0, 1.0, defaultDepthPercent, " %");

        configureChoice(shape, "Band shape", shapeField);
        for (std::size_t i = 0; i < shapeLabels.size(); ++i)
            shape.addItem(shapeLabels[i], static_cast<int>(i + 1));
        configureChoice(slope, "Cut slope", slopeField);
        for (std::size_t i = 0; i < cutSlopes.size(); ++i)
            slope.addItem(juce::String(cutSlopes[i]) + " dB/oct", static_cast<int>(i + 1));

        styleButton(remove);
        remove.setTooltip("Remove the selected band");
        remove.onClick = [this] { if (onRemove) onRemove(); };
        addAndMakeVisible(remove);
    }

    void setFrequencyLimit(double maximum) {
        frequency.setRange(lowHz, maximum, 1.0);
        frequency.setSkewFactorFromMidPoint(std::sqrt(lowHz * maximum));
        frequency.setDoubleClickReturnValue(true, std::min(1000.0, maximum));
    }

    void cancelEntry() {
        for (auto* slider : sliders)
            slider->hideTextBox(true);
    }

    void showBand(const BandState* band) {
        const bool active = band != nullptr;
        for (auto* slider : sliders)
            slider->setVisible(active);
        shape.setVisible(active);
        slope.setVisible(active && isCut(band->filter.shape));
        remove.setVisible(active);
        if (active) {
            title = "BAND " + juce::String(static_cast<int>(band->slot + 1));
            colour = band->plot.colour;
            for (auto* slider : sliders) {
                slider->setColour(juce::Slider::trackColourId, colour);
                slider->setColour(juce::Slider::textBoxHighlightColourId, colour.withAlpha(0.35f));
            }
            frequency.setValue(band->filter.frequency, juce::dontSendNotification);
            gain.setValue(band->filter.gainDb, juce::dontSendNotification);
            const auto minQ = qMinimum(band->filter);
            if (q.getMinimum() != minQ) {
                q.setRange(minQ, maximumQ, 0.001);
                q.setSkewFactorFromMidPoint(1.2);
            }
            q.setValue(band->filter.q, juce::dontSendNotification);
            depth.setValue(band->depthPercent, juce::dontSendNotification);
            shape.setSelectedId(static_cast<int>(std::find(shapes.begin(), shapes.end(), band->filter.shape)
                                                 - shapes.begin()) + 1, juce::dontSendNotification);
            slope.setSelectedId(static_cast<int>(std::find(cutSlopes.begin(), cutSlopes.end(), band->filter.slopeDbPerOctave)
                                                 - cutSlopes.begin()) + 1, juce::dontSendNotification);
            gain.setEnabled(hasGain(band->filter.shape));
            q.setEnabled(hasQ(band->filter));
        } else {
            title = "NO BAND SELECTED";
            colour = muted;
        }
        repaint();
    }

    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds();
        material.paint(g, area, panel, colour, 0.0, 0.55f, 48);
        g.setColour(border);
        g.drawRect(area);
        g.setColour(colour);
        g.fillRect(area.withWidth(2));
        const auto header = area.reduced(padding, 0).withTrimmedTop(8);
        drawLabel(g, title, header.withHeight(20), colour, 13.0f, juce::Font::bold);
        if (!shape.isVisible()) {
            drawLabel(g, "Click the graph, an empty slot, or Add band to begin.",
                      header.withTrimmedTop(24).withHeight(22), muted, 12.0f);
            return;
        }
        for (const auto* slider : sliders)
            drawLabel(g, slider->getTitle(), slider->getBounds().translated(0, -captionHeight)
                          .withHeight(captionHeight), slider->isEnabled() ? ink : muted.withAlpha(0.5f),
                      12.0f, juce::Font::plain, juce::Justification::centred);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(padding, 8);
        auto actions = area.removeFromLeft(198).withTrimmedTop(24).withTrimmedRight(8);
        shape.setBounds(actions.removeFromTop(26));
        actions.removeFromTop(5);
        auto secondRow = actions.removeFromTop(26);
        remove.setBounds(secondRow.removeFromLeft(86));
        slope.setBounds(secondRow.withTrimmedLeft(6));
        const auto cellWidth = juce::jmin(82, area.getWidth() / static_cast<int>(sliders.size()));
        area = area.withSizeKeepingCentre(cellWidth * static_cast<int>(sliders.size()), area.getHeight());
        for (auto* slider : sliders)
            slider->setBounds(area.removeFromLeft(cellWidth).reduced(1, 0).withTrimmedTop(captionHeight));
    }

private:
    void configureChoice(juce::ComboBox& choice, const juce::String& name, Field field) {
        choice.setName(name);
        choice.setMouseClickGrabsKeyboardFocus(false);
        choice.setColour(juce::ComboBox::backgroundColourId, inset);
        choice.setColour(juce::ComboBox::outlineColourId, border);
        choice.setColour(juce::ComboBox::textColourId, ink);
        choice.setColour(juce::ComboBox::arrowColourId, secondary);
        choice.onChange = [this, &choice, field] {
            if (onEdit && choice.getSelectedId() > 0)
                onEdit(field, choice.getSelectedId() - 1);
        };
        addAndMakeVisible(choice);
    }

    void configureSlider(juce::Slider& slider, Field field, const juce::String& titleText, double minimum,
                         double maximum, double step, double defaultValue, const juce::String& suffix,
                         double skewCentre = 0.0) {
        slider.setTitle(titleText);
        slider.setName(titleText);
        slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                                   juce::MathConstants<float>::pi * 2.75f, true);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 68, 21);
        slider.setMouseClickGrabsKeyboardFocus(false);
        slider.setTextValueSuffix(suffix);
        slider.setRange(minimum, maximum, step);
        slider.setDoubleClickReturnValue(true, defaultValue);
        if (skewCentre > 0.0)
            slider.setSkewFactorFromMidPoint(skewCentre);
        slider.setColour(juce::Slider::textBoxTextColourId, ink);
        slider.setColour(juce::Slider::textBoxBackgroundColourId, inset);
        slider.setColour(juce::Slider::textBoxOutlineColourId, border);
        slider.onValueChange = [this, &slider, field] { if (onEdit) onEdit(field, slider.getValue()); };
        addAndMakeVisible(slider);
    }

    static constexpr int padding = 10;
    static constexpr int captionHeight = 18;
    FluidBackground material;
    juce::String title;
    juce::Colour colour = muted;
    juce::ComboBox shape, slope;
    ActionButton remove{"Remove"};
    juce::Slider frequency, gain, q, depth;
    const std::array<juce::Slider*, 4> sliders{{&frequency, &gain, &q, &depth}};
};

class PreviewContent final : public juce::Component, private juce::Timer {
public:
    explicit PreviewContent(const juce::String& commandLine) {
        setOpaque(true);
#if SPATIAL_PREVIEW_SHARED_THEME
        getProperties().set(vocalstack::vocalstackThemeProperty, int(vocalstack::Theme::neon));
#endif
        style.setColour(juce::PopupMenu::backgroundColourId, inset);
        style.setColour(juce::PopupMenu::textColourId, ink);
        style.setColour(juce::PopupMenu::highlightedBackgroundColourId, border);
        style.setColour(juce::PopupMenu::highlightedTextColourId, ink);
        setLookAndFeel(&style);
        view.setName("Spatial EQ response and input spectrum");
        view.setMouseClickGrabsKeyboardFocus(false);
        view.setPalette(inset, border.interpolatedWith(muted, 0.25f), secondary);
        // Use the blue Neon sidechain control accent, not the mint secondary accent.
        view.setBandDepthColours(accent, juce::Colour(0xff63dfff));
        addAndMakeVisible(view);
        for (auto& control : cameraButtons) {
            styleButton(control.button);
            control.button.setColour(juce::TextButton::textColourOnId, accent);
            control.button.onClick = [this, camera = control.camera] { view.setCameraView(camera); };
            addAndMakeVisible(control.button);
        }
        view.onCameraViewChanged = [this](CameraView camera) { updateCameraButtons(camera); };
        updateCameraButtons(CameraView::threeD);

        bands.reserve(maxBands);
        plotBands.reserve(maxBands);
        view.setBandEditCallbacks(SpatialEqView::BandEditCallbacks{
            [this](float position, float gainDb) { addBand(position, gainDb); },
            [this](std::size_t index) { selectBand(index); },
            [this](std::size_t index) { removeBand(index); },
            [this](std::size_t index, float position, float gainDb) { moveBand(index, position, gainDb); },
            [this](std::size_t index, float delta) { adjustQ(index, delta); },
            [this](std::size_t index, float position) { moveBand(index, position); },
            [this](float position, float gainDb, float depth) { addBand(position, gainDb, 100.0 * depth); }
        });
        bandControls.onEdit = [this](BandControls::Field field, double value) { editSelected(field, value); };
        bandControls.onRemove = [this] {
            if (selectedBand >= 0)
                removeBand(static_cast<std::size_t>(selectedBand));
        };
        addAndMakeVisible(bandControls);
        for (std::size_t slot = 0; slot < maxBands; ++slot) {
            auto& chip = chips[slot];
            styleButton(chip);
            chip.setButtonText(juce::String(static_cast<int>(slot + 1)));
            chip.onClick = [this, slot] {
                const auto index = indexForSlot(slot);
                if (index < bands.size())
                    selectBand(index);
                else
                    addBandAtSlot(slot, defaultBandPosition(), 0.0f);
            };
            addAndMakeVisible(chip);
        }
        styleButton(addButton);
        addButton.onClick = [this] { addBand(defaultBandPosition(), 0.0f); };
        addAndMakeVisible(addButton);
        audio.load(commandLine);
        const auto decodedRate = audio.getSampleRate();
        const auto responseRate = decodedRate >= 1000.0 && decodedRate <= 768000.0
            ? decodedRate : fallbackSampleRate; // Same fallback as SpatialEq::prepare.
        maximumFrequency = std::floor(std::min(highHz, 0.475 * responseRate));
        bandControls.setFrequencyLimit(maximumFrequency);
        response = std::make_unique<SpatialEqResponse>(responseRate, lowHz, highHz,
            [this](std::size_t slot, SpatialEqResponse::Revision revision, const Samples& samples) {
                const auto index = indexForSlot(slot);
                if (index < bands.size() && bands[index].responseRevision == revision) {
                    bands[index].plot.responseDb = samples;
                    publishBands();
                }
            });
        addBand(defaultBandPosition(), 0.0f);

        sliceSpacing.setTitle("Outline spacing");
        sliceSpacing.setMouseClickGrabsKeyboardFocus(false);
        sliceSpacing.setSliderStyle(juce::Slider::LinearHorizontal);
        sliceSpacing.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 21);
        sliceSpacing.setTextValueSuffix(" %");
        sliceSpacing.setRange(2.5, 25.0, 0.1);
        sliceSpacing.setValue(defaultSliceSpacingPercent, juce::dontSendNotification);
        sliceSpacing.setDoubleClickReturnValue(true, defaultSliceSpacingPercent);
        sliceSpacing.setColour(juce::Slider::trackColourId, accent);
        sliceSpacing.setColour(juce::Slider::textBoxTextColourId, ink);
        sliceSpacing.setColour(juce::Slider::textBoxBackgroundColourId, background);
        sliceSpacing.setColour(juce::Slider::textBoxOutlineColourId, border);
        sliceSpacing.setColour(juce::Slider::textBoxHighlightColourId, accent.withAlpha(0.35f));
        auto updateSliceSpacing = [this] {
            view.setSpectrumSliceSpacing(static_cast<float>(sliceSpacing.getValue() / 100.0));
        };
        sliceSpacing.onValueChange = updateSliceSpacing;
        updateSliceSpacing();
        addAndMakeVisible(sliceSpacing);

        pauseButton.setClickingTogglesState(true);
        styleButton(pauseButton);
        pauseButton.onClick = [this] {
            const auto paused = pauseButton.getToggleState();
            if (paused) {
                stopTimer();
                pauseButton.setButtonText("Resume");
            } else {
                startSpectrumClock();
                pauseButton.setButtonText("Pause");
            }
            repaint(inputStatus);
        };
        addAndMakeVisible(pauseButton);

        optionsButton.setClickingTogglesState(true);
        styleButton(optionsButton);
        optionsButton.onClick = [this] {
            const auto expanded = optionsButton.getToggleState();
            if (!expanded && (allowHighRefreshRate.hasKeyboardFocus(false) || referenceStyle.hasKeyboardFocus(false)))
                optionsButton.grabKeyboardFocus();
            allowHighRefreshRate.setVisible(expanded);
            referenceStyle.setVisible(expanded);
            repaint();
        };
        addAndMakeVisible(optionsButton);

        allowHighRefreshRate.setToggleState(false, juce::dontSendNotification);
        allowHighRefreshRate.setMouseClickGrabsKeyboardFocus(false);

        allowHighRefreshRate.onClick = [this] {
            view.setAllowHighRefreshRate(allowHighRefreshRate.getToggleState());
        };
        addChildComponent(allowHighRefreshRate);
        view.setAllowHighRefreshRate(false);

        referenceStyle.setToggleState(true, juce::dontSendNotification);
        referenceStyle.setMouseClickGrabsKeyboardFocus(false);
        referenceStyle.onClick = [this] {
            view.setReferenceStyle(referenceStyle.getToggleState());
        };
        addChildComponent(referenceStyle);
        view.setReferenceStyle(referenceStyle.getToggleState());

        pauseButton.setEnabled(audio.isLoaded());
        updateSpectrum();
        if (audio.isLoaded())
            startSpectrumClock();
    }

    ~PreviewContent() override {
        response.reset();
        stopTimer();
        view.onCameraViewChanged = {};
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(background);
        canvasMaterial.paint(g, getLocalBounds(), background, accent, 0.0, 0.75f);
        headerMaterial.paint(g, header, panel, accent, 0.0, 0.55f);
        g.setColour(border);
        g.drawRect(header);
        g.setColour(accent);
        g.fillRect(header.withWidth(4));
        const auto mark = header.withSizeKeepingCentre(32, 32).withX(header.getX() + 16);
        g.drawRect(mark);
        for (int i = 0; i < 3; ++i)
            g.drawLine(static_cast<float>(mark.getX() + 6 + i * 6), static_cast<float>(mark.getY() + 24),
                       static_cast<float>(mark.getX() + 14 + i * 6), static_cast<float>(mark.getY() + 8), 2.0f);
        drawLabel(g, "HEAVEN / TONE", {header.getX() + 60, header.getY() + 9, 180, 17}, accent, 12.0f, juce::Font::bold);
        drawLabel(g, "Spatial EQ", {header.getX() + 60, header.getY() + 26, 180, 29}, ink, 27.0f, juce::Font::bold);

        const auto loaded = audio.isLoaded();
        const auto paused = pauseButton.getToggleState();
        const auto statusColour = !loaded ? muted : paused ? accent : secondary;
        g.setColour(statusColour);
        g.fillRect(inputStatus.withSizeKeepingCentre(6, 6).withX(inputStatus.getX()));
        drawLabel(g, !loaded ? "NO ELIGIBLE AUDIO FILE" : paused ? "INPUT LOOP PAUSED" : "SILENT INPUT LOOP",
                  inputStatus.withTrimmedLeft(13), statusColour, 12.0f, juce::Font::bold);

        g.setColour(inset);
        g.fillRect(viewFrame);
        g.setColour(border);
        g.drawRect(viewFrame);
        auto plotBar = viewFrame.withHeight(30).reduced(10, 0);
        drawLabel(g, "SPATIAL RESPONSE / INPUT SPECTRUM", plotBar.removeFromLeft(264), ink, 13.0f, juce::Font::bold);
        plotBar.setRight(cameraButtons.front().button.getX() - 10);
        drawLabel(g, "Click: add  /  Drag: edit  /  Alt-wheel: Q  /  Middle-drag: orbit", plotBar, muted, 12.0f, juce::Font::plain,
                  juce::Justification::centredRight);

        g.setColour(panel);
        g.fillRect(temporalRow);
        g.setColour(border);
        g.drawRect(temporalRow);
        auto temporalLabels = temporalRow.reduced(10, 0);
        drawLabel(g, "TEMPORAL", temporalLabels.removeFromLeft(86), accent, 13.0f, juce::Font::bold);
        drawLabel(g, sliceSpacing.getTitle(), temporalLabels.removeFromLeft(108), muted, 12.0f);

        drawLabel(g, "BANDS", bandHeading.withWidth(62), accent, 13.0f, juce::Font::bold);
        drawLabel(g, "Double-click a handle to remove", bandHeading.withLeft(addButton.getRight() + 8),
                  muted, 12.0f, juce::Font::plain, juce::Justification::centredRight);
        auto footer = footerRow;
        drawLabel(g, "STANDALONE PREVIEW", footer.removeFromLeft(160), muted, 12.0f, juce::Font::bold);
        drawLabel(g, "Measured direct response (Depth 0, dynamics off)  /  No audio output", footer, muted, 12.0f, juce::Font::plain,
                  juce::Justification::centredRight);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(margin, 0).withTrimmedTop(12).withTrimmedBottom(4);
        header = area.removeFromTop(64);
        area.removeFromTop(10);
        footerRow = area.removeFromBottom(24);
        bandControls.setBounds(area.removeFromBottom(110));
        bandHeading = area.removeFromBottom(34);
        auto chipRow = bandHeading.reduced(0, 4).withTrimmedLeft(62);
        for (auto& chip : chips)
            chip.setBounds(chipRow.removeFromLeft(36).withTrimmedRight(4));
        chipRow.removeFromLeft(5);
        addButton.setBounds(chipRow.removeFromLeft(94));
        area.removeFromBottom(6);
        temporalRow = area.removeFromBottom(34);
        auto spacingArea = temporalRow.reduced(10, 4).withTrimmedLeft(194);
        sliceSpacing.setBounds(spacingArea.removeFromLeft(256));
        area.removeFromBottom(6);
        viewFrame = area;
        view.setBounds(viewFrame.reduced(4).withTrimmedTop(26));
        auto cameraRow = viewFrame.withHeight(30).reduced(10, 4);
        for (auto it = cameraButtons.rbegin(); it != cameraButtons.rend(); ++it) {
            it->button.setBounds(cameraRow.removeFromRight(cameraButtonWidth));
            cameraRow.removeFromRight(cameraButtonGap);
        }

        auto actions = header.reduced(10, 0).withTrimmedTop(8).withHeight(24);
        optionsButton.setBounds(actions.removeFromRight(76));
        actions.removeFromRight(6);
        pauseButton.setBounds(actions.removeFromRight(76));
        inputStatus = {pauseButton.getX(), header.getY() + 37, 158, 18};
        const auto optionRow = juce::Rectangle<int>{pauseButton.getX() - 172, actions.getY(), 166, actions.getHeight()};
        allowHighRefreshRate.setBounds(optionRow);
        referenceStyle.setBounds(optionRow.translated(0, optionRow.getHeight() + 2));

    }

private:
    void updateCameraButtons(CameraView camera) {
        for (auto& control : cameraButtons) {
            const auto selected = control.camera == camera;
            control.button.setToggleState(selected, juce::dontSendNotification);
            control.button.setColour(juce::ComboBox::outlineColourId, selected ? accent : border);
        }
    }

    std::size_t indexForSlot(std::size_t slot) const {
        const auto it = std::find_if(bands.begin(), bands.end(), [slot](const auto& band) { return band.slot == slot; });
        return static_cast<std::size_t>(it - bands.begin());
    }

    void publishBands() {
        plotBands.clear();
        for (const auto& band : bands)
            plotBands.push_back(band.plot);
        view.setBands(plotBands);
    }

    void updateSelection() {
        const auto* selected = selectedBand < 0 ? nullptr : &bands[static_cast<std::size_t>(selectedBand)];
        bandControls.showBand(selected);
        for (std::size_t slot = 0; slot < chips.size(); ++slot) {
            auto& chip = chips[slot];
            const auto active = indexForSlot(slot) < bands.size();
            const bool picked = selected != nullptr && selected->slot == slot;
            const auto colour = bandColour(slot);
            chip.setName(juce::String(active ? "Select band " : "Add band ") + chip.getButtonText());
            chip.setToggleState(picked, juce::dontSendNotification);
            chip.setColour(juce::TextButton::buttonColourId, colour.withAlpha(active ? 0.30f : 0.08f));
            chip.setColour(juce::TextButton::buttonOnColourId, colour.withAlpha(0.85f));
            chip.setColour(juce::TextButton::textColourOffId, active ? colour.brighter(0.25f) : muted);
            chip.setColour(juce::TextButton::textColourOnId, background);
            chip.setColour(juce::ComboBox::outlineColourId, picked ? colour : border);
        }
        addButton.setEnabled(bands.size() < maxBands);
        view.setSelectedBand(selectedBand);
    }

    void selectBand(std::size_t index) {
        if (index >= bands.size() || selectedBand == static_cast<int>(index))
            return;
        bandControls.cancelEntry();
        selectedBand = static_cast<int>(index);
        updateSelection();
    }

    float defaultBandPosition() const {
        if (bands.empty())
            return positionAt(std::min(1000.0, maximumFrequency));
        // Button-created bands start in the widest free log-frequency gap.
        std::array<float, maxBands + 2> positions{};
        positions[bands.size() + 1] = positionAt(maximumFrequency);
        for (std::size_t i = 0; i < bands.size(); ++i)
            positions[i + 1] = bands[i].plot.position;
        std::sort(positions.begin(), positions.begin() + static_cast<std::ptrdiff_t>(bands.size() + 2));
        float bestGap = 0.0f, centre = 0.5f;
        for (std::size_t i = 0; i <= bands.size(); ++i) {
            const auto gap = positions[i + 1] - positions[i];
            if (gap > bestGap) {
                bestGap = gap;
                centre = positions[i] + gap * 0.5f;
            }
        }
        return centre;
    }

    static float snappedGain(float gainDb) {
        return static_cast<float>(std::round(std::clamp(double(gainDb), -gainLimit, gainLimit) * 10.0) / 10.0);
    }

    float snappedFrequency(float position) const {
        return static_cast<float>(std::min(maximumFrequency, std::round(frequencyAt(position))));
    }

    void requestResponse(BandState& band) {
        band.responseRevision = response->request(band.slot, band.filter);
    }

    void addBand(float position, float gainDb, double depthPercent = defaultDepthPercent) {
        for (std::size_t slot = 0; slot < maxBands; ++slot) {
            if (indexForSlot(slot) == bands.size()) {
                addBandAtSlot(slot, position, gainDb, depthPercent);
                return;
            }
        }
    }

    void addBandAtSlot(std::size_t slot, float position, float gainDb, double depthPercent = defaultDepthPercent) {
        if (!std::isfinite(position) || !std::isfinite(gainDb) || !std::isfinite(depthPercent))
            return;
        bands.emplace_back(slot, snappedFrequency(position), snappedGain(gainDb), depthPercent);
        requestResponse(bands.back());
        bandControls.cancelEntry();
        selectedBand = static_cast<int>(bands.size() - 1);
        publishBands();
        updateSelection();
    }

    void removeBand(std::size_t index) {
        if (index >= bands.size())
            return;
        bandControls.cancelEntry();
        response->discard(bands[index].slot);
        bands.erase(bands.begin() + static_cast<std::ptrdiff_t>(index));
        if (selectedBand == static_cast<int>(index))
            selectedBand = bands.empty() ? -1 : static_cast<int>(std::min(index, bands.size() - 1));
        else if (selectedBand > static_cast<int>(index))
            --selectedBand;

        // The view's depth smoothing is indexed by plot order. Keep the unchanged
        // prefix and re-seed shifted bands at their own depth, not the removed band's.
        if (index < bands.size()) {
            plotBands.resize(index);
            view.setBands(plotBands);
        }
        publishBands();
        updateSelection();
    }

    void moveBand(std::size_t index, float position, std::optional<float> gainDb = {}) {
        if (index >= bands.size() || !std::isfinite(position) || (gainDb && !std::isfinite(*gainDb)))
            return;
        selectBand(index);
        auto& band = bands[index];
        auto filter = band.filter;
        filter.frequency = snappedFrequency(position);
        // Shelf handles represent centre gain (half the shelf gain in dB).
        if (gainDb && hasGain(filter.shape))
            filter.gainDb = snappedGain(filter.shape == Shape::Bell ? *gainDb : 2.0f * *gainDb);
        updateFilter(band, filter);
    }

    void adjustQ(std::size_t index, float delta) {
        if (index >= bands.size() || !std::isfinite(delta) || delta == 0.0f)
            return;
        selectBand(index);
        auto& band = bands[index];
        auto filter = band.filter;
        if (!hasQ(filter))
            return;
        const auto q = std::clamp(filter.q * std::exp(2.0 * double(delta)), qMinimum(filter), maximumQ);
        filter.q = static_cast<float>(std::round(q * 1000.0) / 1000.0);
        updateFilter(band, filter);
    }

    void editSelected(BandControls::Field field, double value) {
        if (selectedBand < 0 || !std::isfinite(value))
            return;
        auto& band = bands[static_cast<std::size_t>(selectedBand)];
        auto filter = band.filter;
        switch (field) {
            case BandControls::frequencyField: filter.frequency = static_cast<float>(value); break;
            case BandControls::gainField: filter.gainDb = static_cast<float>(value); break;
            case BandControls::qField: filter.q = static_cast<float>(value); break;
            case BandControls::shapeField: filter.shape = shapes[static_cast<std::size_t>(value)]; break;
            case BandControls::slopeField: filter.slopeDbPerOctave = cutSlopes[static_cast<std::size_t>(value)]; break;
            case BandControls::depthField:
                band.depthPercent = value;
                band.updateDepth();
                publishBands();
                return;
        }
        updateFilter(band, filter);
    }

    void updateFilter(BandState& band, Filter filter) {
        filter.q = std::max(filter.q, static_cast<float>(qMinimum(filter)));
        const bool positionChanged = filter.frequency != band.filter.frequency;
        if (!positionChanged && filter.gainDb == band.filter.gainDb && filter.q == band.filter.q
            && filter.shape == band.filter.shape && filter.slopeDbPerOctave == band.filter.slopeDbPerOctave)
            return;
        band.filter = filter;
        bandControls.showBand(&band);
        if (positionChanged) {
            band.plot.position = positionAt(filter.frequency);
            publishBands();
        }
        requestResponse(band);
    }

    void startSpectrumClock() {
        lastTick = juce::Time::getMillisecondCounterHiRes();
        startTimerHz(spectrumRefreshHz);
    }

    void timerCallback() override {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        elapsed += (now - lastTick) * 0.001;
        lastTick = now;
        updateSpectrum();
    }

    void updateSpectrum() {
        Samples level{};
        audio.sample(elapsed, level);
        view.setSpectrum(level, Samples{});
    }

    static constexpr int margin = 18;
    static constexpr int cameraButtonWidth = 52;
    static constexpr int cameraButtonGap = 4;
    PreviewStyle style;
    FluidBackground canvasMaterial, headerMaterial;
    SpatialEqPreviewAudio audio;
    double maximumFrequency = highHz;
    SpatialEqView view;
    struct CameraButton {
        CameraView camera;
        ActionButton button;
    };
    std::array<CameraButton, 3> cameraButtons{{
        {CameraView::threeD, ActionButton{"3D"}},
        {CameraView::top, ActionButton{"Top"}},
        {CameraView::front, ActionButton{"Front"}}
    }};
    BandControls bandControls;
    std::array<ActionButton, maxBands> chips;
    std::vector<BandState> bands;
    std::vector<SpatialEqView::Band> plotBands;
    int selectedBand = -1;
    juce::Slider sliceSpacing;
    ActionButton addButton{"+ Add band"};
    ActionButton pauseButton{"Pause"};
    ActionButton optionsButton{"Options"};
    juce::ToggleButton allowHighRefreshRate{"Allow above 100 Hz"};
    juce::ToggleButton referenceStyle{"Reference-style 3D"};
    juce::Rectangle<int> header, viewFrame, temporalRow, bandHeading, footerRow, inputStatus;
    double elapsed = 0.0, lastTick = 0.0;
    std::unique_ptr<SpatialEqResponse> response;
};

const juce::Displays::Display* preferredDisplay() {
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    for (const auto& display : displays.displays)
        if (!display.isMain && !display.userArea.isEmpty())
            return &display;
    return displays.getPrimaryDisplay();
}

class PreviewWindow final : public juce::DocumentWindow {
public:
    PreviewWindow(juce::Rectangle<int> workArea, const juce::String& commandLine)
        : juce::DocumentWindow("Spatial EQ Preview", background, allButtons, false) {
        setUsingNativeTitleBar(true);
        setContentOwned(new PreviewContent(commandLine), false);
        setResizable(true, false);
        // JUCE's usable area is already in logical desktop coordinates. Leave room for native chrome.
        const auto usable = workArea.reduced(24);
        setResizeLimits(juce::jmin(690, usable.getWidth()), juce::jmin(450, usable.getHeight()), 8192, 8192);
        setBounds(usable.withSizeKeepingCentre(juce::jmin(1080, usable.getWidth()),
                                              juce::jmin(720, usable.getHeight())));
        addToDesktop(getDesktopWindowStyleFlags());
        setVisible(true);
    }

    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
};

class SpatialEqPreviewApplication final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Spatial EQ Preview"; }
    const juce::String getApplicationVersion() override { return "1.0"; }

    void initialise(const juce::String& commandLine) override {
        if (const auto* display = preferredDisplay(); display != nullptr && !display->userArea.isEmpty()) {
            if (display->isMain)
                juce::Logger::writeToLog("Spatial EQ Preview: no secondary display available; using the primary display.");
            window = std::make_unique<PreviewWindow>(display->userArea, commandLine);
        } else {
            juce::Logger::writeToLog("Spatial EQ Preview: no usable desktop display found.");
            setApplicationReturnValue(1);
            quit();
        }
    }

    void shutdown() override { window.reset(); }

private:
    std::unique_ptr<PreviewWindow> window;
};
} // namespace

START_JUCE_APPLICATION(SpatialEqPreviewApplication)
