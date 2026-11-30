#include <juce_gui_basics/juce_gui_basics.h>
#include "FluidBackground.h"
#include "SpatialEqView.h"
#include "SpatialEqPreviewAudio.h"

#include <array>
#include <cmath>
#include <complex>
#include <functional>
#include <memory>
#include <vector>

namespace {
constexpr double lowHz = 20.0;
constexpr double highHz = 20000.0;
constexpr double previewSampleRate = 48000.0;
constexpr int spectrumRefreshHz = 60;
constexpr double defaultSliceSpacingPercent = 4.0;
// HEAVEN's Device palette, without the plugin-only embedded font resources.
const juce::Colour background{0xff292b2a};
const juce::Colour panel{0xff252826};
const juce::Colour inset{0xff171b18};
const juce::Colour border{0xff50564f};
const juce::Colour ink{0xffe4e4df};
const juce::Colour muted{0xffaeb1a9};
const juce::Colour accent{0xfff5a24b};
const juce::Colour active{0xff9ac37d};

using Samples = SpatialEqView::Samples;
using vocalstack::FluidBackground;

juce::Font deviceFont(float height, int style = juce::Font::plain) {
    static const auto family = juce::Font::findAllTypefaceStyles("Bahnschrift").isEmpty()
        ? juce::Font::getSystemUIFontName() : juce::String("Bahnschrift");
    return juce::Font(juce::FontOptions(family, height, style));
}

void drawLabel(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area,
               juce::Colour colour, float height, int style = juce::Font::plain,
               juce::Justification alignment = juce::Justification::centredLeft) {
    g.setColour(colour);
    g.setFont(deviceFont(height, style));
    g.drawFittedText(text, area, alignment, 1);
}

class PreviewStyle final : public juce::LookAndFeel_V4 {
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
        label->setFont(deviceFont(12.5f));
        label->setBorderSize(juce::BorderSize<int>(0, 2, 0, 2));
        label->setColour(juce::TextEditor::focusedOutlineColourId, slider.findColour(juce::Slider::trackColourId));
        return label;
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& base,
                              bool hover, bool down) override {
        const auto area = button.getLocalBounds();
        auto fill = down ? base.darker(0.12f) : hover ? base.brighter(0.12f) : base;
        if (!button.isEnabled())
            fill = inset;
        buttonMaterial.paint(g, area, fill, accent, 0.0, 0.5f, 24);
        g.setColour(button.hasKeyboardFocus(false) || button.getToggleState() ? accent : border);
        g.drawRect(area);
    }

    juce::Font getTextButtonFont(juce::TextButton&, int) override {
        return deviceFont(13.0f, juce::Font::bold);
    }

    void drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool hover, bool down) override {
        const auto area = button.getLocalBounds();
        buttonMaterial.paint(g, area, down ? panel : inset, accent, 0.0, 0.5f, 24);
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
        g.setColour(ink);
        g.setFont(deviceFont(13.0f));
        g.drawFittedText(button.getButtonText(), label.withTrimmedLeft(7), juce::Justification::centredLeft, 1);
    }

private:
    FluidBackground dialMaterial{FluidBackground::Material::control};
    FluidBackground buttonMaterial{FluidBackground::Material::control};
};

const auto& responseGrid() {
    // One logarithmic frequency grid for both the plotted response and band positions.
    static const auto grid = [] {
        std::array<std::complex<double>, SpatialEqView::responseSize> bins{};
        for (std::size_t i = 0; i < bins.size(); ++i) {
            const auto x = static_cast<double>(i) / static_cast<double>(bins.size() - 1);
            const auto hz = lowHz * std::pow(highHz / lowHz, x);
            bins[i] = std::polar(1.0, -juce::MathConstants<double>::twoPi * hz / previewSampleRate);
        }
        return bins;
    }();
    return grid;
}

Samples peakingResponse(double hz, double db, double q) {
    // Plot the RBJ bell response only; the mock controls never process the input loop.
    const auto omega = juce::MathConstants<double>::twoPi * hz / previewSampleRate;
    const auto a = std::pow(10.0, db / 40.0);
    const auto alpha = std::sin(omega) / (2.0 * q);
    const auto middle = -2.0 * std::cos(omega);
    const auto& grid = responseGrid();
    Samples result{};
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto z = grid[i];
        const auto z2 = z * z;
        const auto numerator = (1.0 + alpha * a) + middle * z + (1.0 - alpha * a) * z2;
        const auto denominator = (1.0 + alpha / a) + middle * z + (1.0 - alpha / a) * z2;
        result[i] = static_cast<float>(10.0 * std::log10(std::norm(numerator) / std::norm(denominator)));
    }
    return result;
}

struct BandDefaults {
    const char* name;
    juce::uint32 colour;
    double hz, db, q, depthPercent;
};

constexpr std::array<BandDefaults, 3> startingBands{{
    {"01  /  AMBER", 0xffffb86b, 340.0, 8.0, 0.85, 68.0},
    {"02  /  MINT",  0xff65e4ce, 560.0, 6.0, 1.00, 55.0},
    {"03  /  LILAC", 0xffbca6ff, 1120.0, 5.0, 0.78, 80.0},
}};

class BandControls final : public juce::Component {
public:
    void configure(const BandDefaults& settings) {
        name = settings.name;
        colour = juce::Colour(settings.colour);
        configureSlider(frequency, "Freq", lowHz, highHz, 1.0, settings.hz, {}, 632.0);
        frequency.textFromValueFunction = [](double hz) {
            return hz >= 1000.0 ? juce::String(hz / 1000.0, hz < 10000.0 ? 2 : 1) + " kHz"
                                : juce::String(hz, 0) + " Hz";
        };
        frequency.valueFromTextFunction = [](const juce::String& text) {
            return text.getDoubleValue() * (text.containsIgnoreCase("k") ? 1000.0 : 1.0);
        };
        frequency.updateText();
        frequency.setDoubleClickReturnValue(true, settings.hz);
        configureSlider(gain,      "Gain",       -18.0,   18.0, 0.1, settings.db, " dB");
        configureSlider(q,         "Q",           0.1,   30.0, 0.01, settings.q, {}, 1.2);
        configureSlider(depth,     "Depth",        0.0,  100.0, 1.0, settings.depthPercent, " %");
        gain.setDoubleClickReturnValue(true, 0.0);
        q.setDoubleClickReturnValue(true, 1.0);
        depth.setDoubleClickReturnValue(true, 0.0);
    }

    SpatialEqView::Band readBand() const {
        const auto hz = frequency.getValue();
        SpatialEqView::Band band;
        band.responseDb = peakingResponse(hz, gain.getValue(), q.getValue());
        band.position = static_cast<float>(std::log(hz / lowHz) / std::log(highHz / lowHz));
        band.depth = static_cast<float>(depth.getValue() / 100.0);
        band.colour = colour;
        return band;
    }

    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds();
        material.paint(g, area, panel, colour, 0.0, 0.8f, 36);
        auto heading = area.withHeight(headingHeight);
        g.setColour(inset);
        g.fillRect(heading);
        g.setColour(border);
        g.drawRect(area);
        g.fillRect(heading.removeFromBottom(1));
        g.setColour(colour);
        g.fillRect(0, 0, area.getWidth(), 2);
        heading = heading.reduced(padding, 0);
        drawLabel(g, "BELL", heading.removeFromRight(44), muted, 12.0f, juce::Font::plain,
                  juce::Justification::centredRight);
        drawLabel(g, name, heading, colour, 13.0f, juce::Font::bold);

        for (const auto* slider : sliders)
            drawLabel(g, slider->getTitle(), slider->getBounds().translated(0, -captionHeight)
                          .withHeight(captionHeight), muted, 12.0f, juce::Font::plain,
                      juce::Justification::centred);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(padding, 0).withTrimmedTop(headingHeight + 8).withTrimmedBottom(10);
        const auto cellWidth = juce::jmax(0, juce::jmin(68, area.getWidth() / static_cast<int>(sliders.size())));
        area = area.withSizeKeepingCentre(cellWidth * static_cast<int>(sliders.size()), area.getHeight());
        for (auto* slider : sliders)
            slider->setBounds(area.removeFromLeft(cellWidth).reduced(1, 0).withTrimmedTop(captionHeight));
    }

    std::function<void()> onChange;

private:
    void configureSlider(juce::Slider& slider, const juce::String& title, double minimum,
                         double maximum, double step, double value, const juce::String& suffix,
                         double skewCentre = 0.0) {
        slider.setTitle(title);
        slider.setName(name + " " + title);
        slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                                   juce::MathConstants<float>::pi * 2.75f, true);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 64, 21);
        slider.setMouseClickGrabsKeyboardFocus(false);
        slider.setTextValueSuffix(suffix);
        slider.setRange(minimum, maximum, step);
        if (skewCentre > 0.0)
            slider.setSkewFactorFromMidPoint(skewCentre);
        slider.setValue(value, juce::dontSendNotification);
        slider.setColour(juce::Slider::trackColourId, colour);
        slider.setColour(juce::Slider::textBoxTextColourId, ink);
        slider.setColour(juce::Slider::textBoxBackgroundColourId, background);
        slider.setColour(juce::Slider::textBoxOutlineColourId, border);
        slider.setColour(juce::Slider::textBoxHighlightColourId, colour.withAlpha(0.35f));
        slider.onValueChange = [this] { if (onChange) onChange(); };
        addAndMakeVisible(slider);
    }

    static constexpr int padding = 8;
    static constexpr int headingHeight = 28;
    static constexpr int captionHeight = 18;
    FluidBackground material;
    juce::String name;
    juce::Colour colour;
    juce::Slider frequency, gain, q, depth;
    const std::array<juce::Slider*, 4> sliders{{&frequency, &gain, &q, &depth}};
};

class PreviewContent final : public juce::Component, private juce::Timer {
public:
    explicit PreviewContent(const juce::String& commandLine) {
        setOpaque(true);
        setLookAndFeel(&style);
        addAndMakeVisible(view);
        bands.reserve(bandControls.size());
        for (std::size_t i = 0; i < bandControls.size(); ++i) {
            auto& controls = bandControls[i];
            controls.configure(startingBands[i]);
            bands.push_back(controls.readBand());
            controls.onChange = [this, i] {
                bands[i] = bandControls[i].readBand();
                view.setBands(bands);
            };
            addAndMakeVisible(controls);
        }
        view.setBands(bands);

        sliceSpacing.setTitle("Outline spacing");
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
            view.setSpectrumMotionEnabled(!paused);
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
        optionsButton.setMouseClickGrabsKeyboardFocus(false);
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

        audio.load(commandLine);
        pauseButton.setEnabled(audio.isLoaded());
        updateSpectrum();
        if (audio.isLoaded())
            startSpectrumClock();
    }

    ~PreviewContent() override {
        stopTimer();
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
        const auto statusColour = !loaded ? muted : paused ? accent : active;
        g.setColour(statusColour);
        g.fillRect(inputStatus.withSizeKeepingCentre(6, 6).withX(inputStatus.getX()));
        drawLabel(g, !loaded ? "NO ELIGIBLE AUDIO FILE" : paused ? "INPUT LOOP PAUSED" : "SILENT INPUT LOOP",
                  inputStatus.withTrimmedLeft(13), statusColour, 12.0f, juce::Font::bold);

        g.setColour(inset);
        g.fillRect(viewFrame);
        g.setColour(border);
        g.drawRect(viewFrame);
        auto plotBar = viewFrame.withHeight(30).reduced(10, 0);
        drawLabel(g, "SPATIAL RESPONSE / INPUT SPECTRUM", plotBar.removeFromLeft(280), ink, 13.0f, juce::Font::bold);
        drawLabel(g, "Middle-drag to orbit", plotBar, muted, 12.0f, juce::Font::plain,
                  juce::Justification::centredRight);

        g.setColour(panel);
        g.fillRect(temporalRow);
        g.setColour(border);
        g.drawRect(temporalRow);
        auto temporalLabels = temporalRow.reduced(10, 0);
        drawLabel(g, "TEMPORAL", temporalLabels.removeFromLeft(86), accent, 13.0f, juce::Font::bold);
        drawLabel(g, sliceSpacing.getTitle(), temporalLabels.removeFromLeft(108), muted, 12.0f);

        auto deck = bandHeading;
        drawLabel(g, "BAND CONTROLS", deck.removeFromLeft(140), accent, 13.0f, juce::Font::bold);
        drawLabel(g, "Drag knobs or click values to edit", deck, muted, 12.0f, juce::Font::plain,
                  juce::Justification::centredRight);
        auto footer = footerRow;
        drawLabel(g, "STANDALONE PREVIEW", footer.removeFromLeft(160), muted, 12.0f, juce::Font::bold);
        drawLabel(g, "Response only  /  No audio output", footer, muted, 12.0f, juce::Font::plain,
                  juce::Justification::centredRight);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(margin, 0).withTrimmedTop(12).withTrimmedBottom(4);
        header = area.removeFromTop(64);
        area.removeFromTop(10);
        footerRow = area.removeFromBottom(24);
        auto cards = area.removeFromBottom(130);
        bandHeading = area.removeFromBottom(28);
        temporalRow = area.removeFromBottom(34);
        auto spacingArea = temporalRow.reduced(10, 4).withTrimmedLeft(194);
        sliceSpacing.setBounds(spacingArea.removeFromLeft(256));
        area.removeFromBottom(6);
        viewFrame = area;
        view.setBounds(viewFrame.reduced(4).withTrimmedTop(26));

        auto actions = header.reduced(10, 0).withTrimmedTop(8).withHeight(24);
        optionsButton.setBounds(actions.removeFromRight(76));
        actions.removeFromRight(6);
        pauseButton.setBounds(actions.removeFromRight(76));
        inputStatus = {pauseButton.getX(), header.getY() + 37, 158, 18};
        const auto optionRow = juce::Rectangle<int>{pauseButton.getX() - 172, actions.getY(), 166, actions.getHeight()};
        allowHighRefreshRate.setBounds(optionRow);
        referenceStyle.setBounds(optionRow.translated(0, optionRow.getHeight() + 2));

        constexpr int gap = 10;
        for (std::size_t i = 0; i < bandControls.size(); ++i) {
            const auto remaining = static_cast<int>(bandControls.size() - i);
            bandControls[i].setBounds(cards.removeFromLeft((cards.getWidth() - gap * (remaining - 1)) / remaining));
            if (remaining > 1)
                cards.removeFromLeft(gap);
        }
    }

private:
    static void styleButton(juce::TextButton& button) {
        button.setColour(juce::TextButton::buttonColourId, inset);
        button.setColour(juce::TextButton::buttonOnColourId, panel);
        button.setColour(juce::TextButton::textColourOffId, ink);
        button.setColour(juce::TextButton::textColourOnId, accent);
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
        Samples level{}, spread{};
        if (audio.isLoaded())
            audio.sample(elapsed, level, spread);
        view.setSpectrum(level, spread);
    }

    static constexpr int margin = 18;
    PreviewStyle style;
    FluidBackground canvasMaterial, headerMaterial;
    SpatialEqPreviewAudio audio;
    SpatialEqView view;
    std::array<BandControls, startingBands.size()> bandControls;
    std::vector<SpatialEqView::Band> bands;
    juce::Slider sliceSpacing;
    juce::TextButton pauseButton{"Pause"};
    juce::TextButton optionsButton{"Options"};
    juce::ToggleButton allowHighRefreshRate{"Allow above 100 Hz"};
    juce::ToggleButton referenceStyle{"Reference-style 3D"};
    juce::Rectangle<int> header, viewFrame, temporalRow, bandHeading, footerRow, inputStatus;
    double elapsed = 0.0, lastTick = 0.0;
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
