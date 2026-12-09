#include "VisualTheme.h"
#pragma once

#include "DoublerPanel.h"
#include "ParameterKnob.h"
#include "ModulationUI.h"
#include "ToneEqGraph.h"
#include "SpatialEqResponse.h"
#include "Waveshaper.h"
#include <limits>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

namespace vocalstack {
namespace toneui {
// JUCE replaces a ComboBox's internal label on hierarchy/skin changes. Apply
// the host-focus policy when the replacement is made, not on a polling timer.
class PassiveComboBox final : public modulationui::ComboBox {
public:
    PassiveComboBox() { detail::passiveControl(*this); }
    void lookAndFeelChanged() override {
        modulationui::ComboBox::lookAndFeelChanged();
        detail::passiveControl(*this);
    }
};

class Control final : public juce::Component {
    ParameterKnob knob;
public:
    Control(Processor& owner, const juce::String& id, const juce::String& name, const char* unit)
        : knob(owner, id, name, unit), slider(knob.slider) {
        addAndMakeVisible(knob);
        if (juce::String(unit) == "Hz") {
            slider.textFromValueFunction = [](double v) {
                return v >= 1000 ? juce::String(v / 1000, 2) + " kHz" : juce::String(v, 1) + " Hz";
            };
            slider.valueFromTextFunction = [](const juce::String& text) {
                const double value = text.getDoubleValue(); return text.containsIgnoreCase("k") ? value * 1000 : value;
            };
        }
        slider.updateText();
    }
    void setLinear(bool linear) { knob.setLinear(linear); }
    void usePointerOnlyBar() { knob.usePointerOnlyBar(); }
    void resized() override { knob.setBounds(getLocalBounds()); }
    void setNeon(bool neon) { knob.setNeon(neon); }
    ModulationSlider& slider;
};

class CrossoverShift final : public juce::Component, public juce::SettableTooltipClient {
public:
    CrossoverShift(Processor& owner, size_t slot) {
        setName("Shift both crossovers");
        setComponentID("fx" + juce::String(int(slot)) + "CrossoverShift");
        setTooltip("Drag left or right to shift both cutoffs by the same musical interval. "
                   "The pointer recentres on release without resetting the cutoffs. Shift-drag for fine adjustment.");
        const std::array fields{"CrossoverLow", "CrossoverHigh"};
        for (size_t i = 0; i < targets.size(); ++i) {
            auto& target = targets[i];
            target.parameter = owner.parameters.getParameter(toneParameterId(slot, fields[i]));
            if (target.parameter)
                target.attachment = std::make_unique<juce::ParameterAttachment>(*target.parameter, [](float) {});
        }
        setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    }
    ~CrossoverShift() override { finishDrag(); }

    void paint(juce::Graphics& g) override {
        const auto palette = themePalette(*this);
        auto area = getLocalBounds();
        g.setColour(palette.text);
        g.setFont(themeFont(*this, fxui::controlFontSize));
        g.drawText(getName(), area.removeFromTop(22), juce::Justification::centred);
        const auto track = ParameterKnob::Style::texturedBarBounds(area.reduced(4, 0).toFloat()).toNearestInt();
        g.setColour(palette.inset); g.fillRect(track);
        g.setColour(palette.border); g.drawRect(track, 1);
        const auto thumb = float(track.getX()) + float(track.getWidth()) * (.5f + .5f * deflection);
        g.setColour(palette.text);
        g.fillRect(thumb - 1.5f, float(track.getY()), 3.f, float(track.getHeight()));
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (dragging || !e.mods.isLeftButtonDown() || e.mods.isPopupMenu()
            || !targets[0].attachment || !targets[1].attachment) return;
        minShift = -std::numeric_limits<double>::infinity();
        maxShift = std::numeric_limits<double>::infinity();
        for (auto& target : targets) {
            target.start = target.parameter->convertFrom0to1(target.parameter->getValue());
            const auto& range = target.parameter->getNormalisableRange();
            minShift = std::max(minShift, std::log2(double(range.start) / target.start));
            maxShift = std::min(maxShift, std::log2(double(range.end) / target.start));
        }
        dragging = true;
        lastX = e.position.x;
        octaves = 0;
        for (auto& target : targets) target.attachment->beginGesture();
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (!dragging) return;
        if (!unboundedSource && e.source.isMouse() && e.source.isDragging()) {
            unboundedSource = e.source;
            unboundedSource->enableUnboundedMouseMovement(true, false);
        }
        const auto dx = e.position.x - lastX;
        lastX = e.position.x;
        const double next = std::clamp(octaves + double(dx) * (e.mods.isShiftDown() ? .001 : .01), minShift, maxShift);
        if (next == octaves) return;
        octaves = next;
        const auto ratio = std::exp2(octaves);
        for (auto& target : targets) target.attachment->setValueAsPartOfGesture(float(target.start * ratio));
        deflection = std::clamp(float(octaves) * .5f, -.96f, .96f);
        repaint();
    }
    void mouseUp(const juce::MouseEvent&) override { finishDrag(); }
    void visibilityChanged() override { if (!isShowing()) finishDrag(); }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
        forwardPassiveWheel(*this, e, wheel);
    }

private:
    void finishDrag() {
        if (!dragging) return;
        dragging = false;
        if (unboundedSource) unboundedSource->enableUnboundedMouseMovement(false);
        unboundedSource.reset();
        for (auto& target : targets) target.attachment->endGesture();
        deflection = 0;
        repaint();
    }
    struct Target {
        juce::RangedAudioParameter* parameter = nullptr;
        std::unique_ptr<juce::ParameterAttachment> attachment;
        double start = 0;
    };
    std::array<Target, 2> targets;
    std::optional<juce::MouseInputSource> unboundedSource;
    bool dragging = false;
    float lastX = 0, deflection = 0;
    double minShift = 0, maxShift = 0, octaves = 0;
};
} // namespace toneui

// Native RoutingPanel inspector content. The parent supplies the machine's
// fxOn/bypass control. slot 1..15 is a stable automation identity, not a node ID.
class ToneEffectPanel final : public juce::Component, private juce::Timer {
public:
    ToneEffectPanel(Processor& processor, size_t fxSlot, NodeType nodeType, bool panelMix = false)
        : owner(processor), slot(fxSlot), type(nodeType) {
        setName(isWave() ? "Waveshaper inspector" : isEq() ? "EQ8 inspector"
                    : isSpatialEq() ? "3D EQ inspector" : "Band routing inspector");
                mode.setModulationOwner(owner); quality.setModulationOwner(owner);
                bandOn.setModulationOwner(owner); adaptive.setModulationOwner(owner); raw.setModulationOwner(owner); levelMatch.setModulationOwner(owner);
        heading.setText(isWave() ? "WAVESHAPER" : isEq() ? "EQ8" : isSpatialEq() ? "3D EQ" : "BAND ROUTING",
                    juce::dontSendNotification);
        heading.setFont(juce::Font(pixelFontOptions(14.0f, juce::Font::bold)));
        heading.setInterceptsMouseClicks(false, false);
        content.addAndMakeVisible(heading);
        hint.setFont(juce::Font(pixelFontOptions(11.0f)));
        hint.setJustificationType(juce::Justification::topLeft);
        hint.setInterceptsMouseClicks(false, false);
        content.addAndMakeVisible(hint);
        if (slot < 1 || slot > 15) {
            hint.setText("Select an effect in automation slots 1-15.", juce::dontSendNotification);
        } else if (isWave()) setupWave();
        else if (isEq()) setupEq();
        else if (isSpatialEq()) setupSpatialEq();
        else setupBands();
        if (slot >= 1 && slot <= 15 && (isWave() || (panelMix && isEq()))) {
            mix = std::make_unique<toneui::Control>(owner, fxParameterId(slot, "Mix"), "Mix", "%");
            mix->setLinear(true);
            mix->slider.setTooltip("True dry/wet blend for this FX slot: 0% dry, 100% wet.");
            content.addAndMakeVisible(*mix);
        }
        contentViewport.setViewedComponent(&content, false);
        contentViewport.setScrollBarsShown(true, false);
        juce::Component::addAndMakeVisible(contentViewport);
        setNeon(false);
        detail::passiveControl(*this);
        startTimerHz(30);
    }
   #if JUCE_WINDOWS
    void setRoutingDragPreview(bool enabled) {
        if (spatialView) spatialView->setRoutingDragPreview(enabled);
    }
   #endif
    ~ToneEffectPanel() override {
        stopTimer();
        if (spatialView) spatialView->setBandEditCallbacks({});
        finishSpatialGesture();
        spatialResponse.reset();
        setLookAndFeel(nullptr);
        contentViewport.setViewedComponent(nullptr, false);
        expanded.reset();
        // Attachments must be detached before their controls are destroyed.
        modeAttachment.reset();
        spatialShapeAttachment.reset();
        spatialSlopeAttachment.reset();
        crossoverSlopeAttachment.reset();
        spatialDynamicModeAttachment.reset();
        qualityAttachment.reset();
        enabledAttachment.reset();
        adaptiveAttachment.reset();
        levelMatchAttachment.reset();
    }
    static constexpr int preferredWidth = 400;
    static constexpr int preferredHeight = 650;
    // Outer card viewports can size us to this height (including their Mix strip
    // separately) to keep a single vertical scroll owner. Width excludes their bar.
    void setInspectorLayout(bool enabled) { inspectorLayout = enabled;
        if (isSpatialEq()) expand.setVisible(enabled && !expandedView);
        resized(); }
    void useRackBandCount(std::function<void(int)> edit) {
        modeAttachment.reset();
        rackBandCount = std::move(edit);
        mode.onChange = [this] {
            if (rackBandCount && mode.getSelectedId() > 0) rackBandCount(mode.getSelectedId() + 1);
            updateBands();
        };
        updateBands();
    }
    void setRackBandCountEditable(bool editable) { mode.setEnabled(editable); updateBands(); }
    int preferredContentHeight(int width) const {
        const auto [knobWidth, knobHeight] = knobCell();
        const int mixSpace = mix ? fxui::mixHeight + 6 : 0;
        if (isSpatialEq()) {
            const int inner = juce::jmax(1, width - 16);
            const int columns = juce::jmax(1, (inner + knobGap) / (knobWidth + knobGap));
            const int rowHeight = ((4 + columns - 1) / columns) * (knobHeight + knobGap);
            const auto layout = spatialLayout(inner);
            return layout.plotRowHeight() + (width < compactWidth ? 277 : 253)
                - (layout.choicesAtRight ? 2 * spatialChoiceRow : 0)
                + (layout.knobsAtRight ? 0 : rowHeight) + (spatialDynamicsVisible ? rowHeight : 0);
        }
        if (type == NodeType::crossover)
            return (width >= 620 ? (rackBandCount ? 292 : 365) : preferredHeight)
                - (crossoverStatus.isVisible() ? 0 : 16);
        if (width >= 620) {
            // Reserve the scrollbar before measuring so the breakpoint cannot oscillate.
            const int inner = juce::jmax(1, width - contentViewport.getScrollBarThickness() - 16);
            const int controlWidth = inner - inner * 44 / 100 - 6;
            const int columns = juce::jmax(1, (controlWidth + knobGap) / (knobWidth + knobGap));
            const int count = isEq() ? 5 : 3;
            const int gridHeight = ((count + columns - 1) / columns) * (knobHeight + knobGap);
            return juce::jmax(280, (isEq() ? 158 : 148) + gridHeight) + mixSpace;
        }
        const int inner = juce::jmax(1, width - 16);
        const int columns = juce::jmax(1, (inner + knobGap) / (knobWidth + knobGap));
        const int count = isEq() ? 5 : 3;
        const int gridHeight = ((count + columns - 1) / columns) * (knobHeight + knobGap);
        // Match the fixed rows in layoutContent; short inspectors scroll without shrinking plots.
        const bool compact = width < compactWidth;
        const int fixedHeight = isEq() ? (compact ? 445 : 485) : (compact ? 404 : 464);
        return juce::jmax(preferredHeight, fixedHeight + gridHeight + mixSpace);
    }
    struct RackPageColumns { int splitX = 0, keytrackTop = 0; };
    void useRackPages(juce::Component& pages, std::function<int(int, RackPageColumns, bool)> height) {
        jassert(isEq() || isSpatialEq());
        rackPages = &pages;
        rackPagesHeight = std::move(height);
        content.addAndMakeVisible(pages);
        content.addAndMakeVisible(rackParameters);
        if (isSpatialEq())
            for (size_t i = 0; i < bandButtons.size(); ++i)
                bandButtons[i].setComponentID("spatialRackBand" + juce::String(int(i + 1)));
        const auto children = content.getChildren();
        for (auto* child : children) {
            // Never reparent the plot, spectrum monitor or camera controls.
            if (child == &pages || child == &rackParameters || child == &heading || child == &hint
                || child == graph.get() || child == spatialView.get() || child == spatialMonitor.get()
                || child == &expand || (isSpatialEq() && std::any_of(bandButtons.begin(), bandButtons.end(),
                    [child](auto& button) { return child == &button; }))
                || std::any_of(cameraButtons.begin(), cameraButtons.end(),
                    [child](auto& button) { return child == &button; })) continue;
            rackParameters.addChildComponent(child);
        }
        rackParameters.setInterceptsMouseClicks(false, true);
        detail::passiveControl(rackParameters);
    }
    void onRackSpatialBandSelected(std::function<void(size_t)> callback) {
        jassert(isSpatialEq());
        rackSpatialBandSelected = std::move(callback);
        rackSpatialBandSelected(selectedBand);
    }
    void setRackMotionPageVisible(bool motion) {
        if (spatialView) {
            spatialView->cancelBandEdit();
            hint.setVisible(!motion);
        }
        rackParameters.setVisible(!motion);
        resized();
    }
    int preferredRackHeightForWidth(int width) {
        return layoutRackContent(width, false);
    }
    void setNeon(bool enabled) {
        neon = enabled;
        const auto selectedTheme = componentTheme(*this, neon);
        const auto p = themePalette(*this, neon);
        const bool device = selectedTheme == Theme::device;
        panelStyle.setPalette(p);
        setLookAndFeel(device ? nullptr : &panelStyle);
        const auto accent = device ? p.accent : p.secondary;
        heading.setColour(juce::Label::textColourId, accent);
        heading.setFont(juce::Font(pixelFontOptions(14.0f,
            selectedTheme == Theme::spectral ? juce::Font::plain : juce::Font::bold)));
        const auto hintColour = device ? juce::Colour(0xffaebbc2) : p.muted;
        hint.setColour(juce::Label::textColourId, hintColour);
        crossoverStatus.setColour(juce::Label::textColourId, hintColour);
        if (mix) mix->setNeon(neon);
        for (auto& c : controls) c->setNeon(neon);
        for (auto& c : bandControls) c->setNeon(neon);
        for (auto& c : dynamicControls) c->setNeon(neon);
        for (auto* b : std::initializer_list<juce::TextButton*>{&expand, &bandOn, &remove, &adaptive, &raw, &levelMatch, &linearPhase,
                &cameraButtons[0], &cameraButtons[1], &cameraButtons[2]}) {
            b->setColour(juce::TextButton::buttonColourId, device ? juce::Colour(0xff303932) : p.inset);
            b->setColour(juce::TextButton::buttonOnColourId, device ? accent : p.accent);
            b->setColour(juce::TextButton::textColourOffId, device ? juce::Colour(0xffe4e9ee) : p.text);
            b->setColour(juce::TextButton::textColourOnId, juce::Colour(0xff151b20));
        }
        for (auto* combo : {&mode, &quality, &slope, &dynamicsMode}) {
            modulationui::styleCombo(*combo, p);
            if (device) {
                combo->setColour(juce::ComboBox::backgroundColourId, juce::Colour(0xff303932));
                combo->setColour(juce::ComboBox::textColourId, juce::Colour(0xffe4e9ee));
                combo->setColour(juce::ComboBox::outlineColourId, juce::Colour(0xff526071));
            }
        }
        qualityLabel.setColour(juce::Label::textColourId, device ? juce::Colour(0xffb8c4ca) : p.muted);
        dynamicsLabel.setColour(juce::Label::textColourId, device ? juce::Colour(0xffb8c4ca) : p.muted);
        modulationui::styleViewport(contentViewport, p);
        if (graph) graph->setNeon(neon);
        if (visual) visual->setNeon(neon);
        if (spatialView) {
            const auto back = spatialBackColour(selectedTheme, p);
            const auto cut = back.withRotatedHue(.5f).withMultipliedSaturation(.65f).interpolatedWith(p.text, .24f);
            spatialView->setPalette(p.inset, p.border.interpolatedWith(p.muted, .25f), p.secondary);
            spatialView->setBandDepthColours(p.accent, back);
            spatialView->setDeltaColours(back, selectedTheme == Theme::neon ? juce::Colour(0xffff9a77) : cut);
        }
        if (expanded) expanded->setTheme(selectedTheme);
        updateBandButtons();
        repaint();
    }
    void revealParameter(const juce::String& id) {
        if (isEq()) for (size_t band = 0; band < 8; ++band)
            if (id.startsWith("fx" + juce::String(int(slot)) + "EqBand" + juce::String(int(band + 1)))) { selectBand(band); break; }
    }
    void paint(juce::Graphics& g) override {
        const auto palette = themePalette(*this, neon);
        background.paint(g, {0, -contentViewport.getViewPositionY(), content.getWidth(), content.getHeight()}, palette.panel, palette.accent, fluidAnimationSeconds(*this));
    }
    void resized() override {
        const auto position = contentViewport.getViewPosition();
        contentViewport.setBounds(getLocalBounds());
        if (rackPages) {
            // A stable gutter keeps plot geometry independent of which page overflows.
            content.setSize(rackContentWidth(getWidth()), juce::jmax(preferredRackHeightForWidth(getWidth()), getHeight()));
            rackParameters.setBounds(content.getLocalBounds());
            layoutRackContent(getWidth(), true);
            contentViewport.setViewPosition(position);
            return;
        }
        int height = juce::jmax(preferredContentHeight(getWidth()), getHeight());
        const int scrollbar = height > getHeight() ? contentViewport.getScrollBarThickness() : 0;
        const int width = juce::jmax(1, getWidth() - scrollbar);
        height = juce::jmax(preferredContentHeight(getWidth() >= 620 ? getWidth() : width), getHeight());
        content.setSize(width, height);
        layoutContent();
        contentViewport.setViewPosition(position);
    }
private:
    static constexpr int compactWidth = 320;
    static constexpr int knobGap = fxui::gap;
    fxui::KnobCell knobCell() const noexcept {
        return fxui::knobCell(inspectorLayout && !isSpatialEq() ? fxui::Density::routing : fxui::Density::stack,
            isWave() || isEq() || (isSpatialEq() && rackPages) ? fxui::KnobSize::large : fxui::KnobSize::small);
    }
    static juce::Colour spatialBackColour(Theme theme, const ThemePalette& p) {
        return theme == Theme::neon ? juce::Colour(0xff63dfff) : p.secondary;
    }
    static constexpr int spatialCameraWidth = 52, spatialChoiceRow = 31;
    static constexpr auto spatialSideKnob = fxui::knobCell(fxui::Density::stack, fxui::KnobSize::large);
    struct SpatialLayout {
        juce::Point<int> plot;
        bool knobsAtRight, choicesAtRight;
        int plotRowHeight() const noexcept {
            return knobsAtRight ? std::max(plot.y, 2 * spatialSideKnob.height + knobGap) : plot.y;
        }
    };
    SpatialLayout spatialLayout(int inner) const noexcept {
        constexpr auto aspect = SpatialEqView::preferredPlotAspectRatio();
        constexpr int separation = 3 * knobGap;
        constexpr int sideWidth = 2 * spatialSideKnob.width + knobGap + separation;
        const bool right = !inspectorLayout && inner >= sideWidth + juce::roundToInt(140 * aspect);
        const int maxHeight = expandedView ? 420 : 300;
        const int width = std::min(inner - (right ? sideWidth : 0), juce::roundToInt(maxHeight * aspect));
        constexpr auto minChoiceWidth = fxui::knobCell(fxui::Density::stack, fxui::KnobSize::medium).width;
        const bool choicesAtRight = right && inner - width - sideWidth >= minChoiceWidth + separation;
        return {{width, std::max(1, juce::roundToInt(width / aspect))}, right, choicesAtRight};
    }
    bool inspectorLayout = false;
    std::unique_ptr<toneui::Control> mix;
    int rackContentWidth(int width) const noexcept {
        return juce::jmax(1, width - contentViewport.getScrollBarThickness());
    }
    juce::Component& parameterContent() noexcept { return rackPages ? rackParameters : content; }
    int layoutRackContent(int panelWidth, bool place) {
        const int width = rackContentWidth(panelWidth);
        const int inner = juce::jmax(1, width - 16);
        const bool compact = width < compactWidth;
        // Use the same row layout for measurement and placement, without resizing the GPU view to measure it.
        auto area = juce::Rectangle<int>(8, 8, inner, std::numeric_limits<int>::max() / 2);
        const auto bounds = [place](juce::Component& child, juce::Rectangle<int> r) {
            if (place) child.setBounds(r);
        };
        bounds(heading, area.removeFromTop(23));
        area.removeFromTop(5);
        juce::Rectangle<int> side;
        if (spatialView) {
            constexpr auto aspect = SpatialEqView::preferredPlotAspectRatio();
            constexpr int separation = 3 * knobGap;
            // Budget for both tabs before allocating the plot; the same split serves both pages.
            constexpr int minSideWidth = 270;
            const bool atRight = inner >= juce::roundToInt(140 * aspect) + separation + minSideWidth;
            const int maxPlotHeight = 300 + juce::jlimit(0, 100, juce::roundToInt((panelWidth - 904) * .45f));
            const int plotWidth = juce::jmin(juce::roundToInt(maxPlotHeight * aspect),
                inner - (atRight ? separation + minSideWidth : 0));
            if (atRight) {
                side = area;
                side.removeFromLeft(plotWidth + separation);
                area = area.withWidth(plotWidth);
            }
            auto cameraRow = area.removeFromTop(24).withWidth(plotWidth);
            for (auto it = cameraButtons.rbegin(); it != cameraButtons.rend(); ++it) {
                bounds(*it, cameraRow.removeFromRight(spatialCameraWidth));
                cameraRow.removeFromRight(fxui::gap);
            }
            const auto plot = area.removeFromTop(juce::jmax(1, juce::roundToInt(plotWidth / aspect))).withWidth(plotWidth);
            bounds(*spatialView, plot);
            bounds(*spatialMonitor, plot);
        } else if (graph) {
            const bool wide = panelWidth >= 620;
            const int originalInner = juce::jmax(1, panelWidth - 16);
            const int mixSpace = mix ? fxui::mixHeight + 6 : 0;
            const auto [knobWidth, knobHeight] = knobCell();
            const int columns = juce::jmax(1, (originalInner + knobGap) / (knobWidth + knobGap));
            const int gridHeight = ((int(bandControls.size() + controls.size()) + columns - 1) / columns)
                * (knobHeight + knobGap);
            // Use the untabbed inspector's graph height, not the current page height.
            const int originalHeight = preferredContentHeight(panelWidth) - mixSpace;
            const int plotHeight = wide ? juce::jlimit(200, 480, originalHeight - 80)
                : panelWidth < compactWidth ? 200 : juce::jlimit(260, 480, originalHeight - gridHeight - 209);
            bounds(*graph, area.removeFromTop(plotHeight));
        }
        const bool atRight = !side.isEmpty();
        auto& page = atRight ? side : area;
        page.removeFromTop(5);
        if (isSpatialEq() && !rackParameters.isVisible()) {
            if (atRight) area.removeFromTop(5);
            layoutBandChips(area, false, place);
            if (!atRight) area.removeFromTop(5);
            auto motion = page.withX(area.getX()).withWidth(inner);
            const RackPageColumns columns = atRight
                ? RackPageColumns{side.getX() - area.getX(), area.getY() - motion.getY()} : RackPageColumns{};
            bounds(*rackPages, motion.removeFromTop(rackPagesHeight(inner, columns, place)));
            return motion.getY() + 8;
        }
        bounds(*rackPages, page.removeFromTop(rackPagesHeight(page.getWidth(), {}, place)));
        if (rackParameters.isVisible()) {
            if (mix) {
                bounds(*mix, page.removeFromTop(fxui::mixHeight));
                page.removeFromTop(6);
            }
            if (atRight) {
                auto bandGrid = side.withWidth(2 * knobCell().width + knobGap);
                layoutKnobGrid(bandGrid, false, place);
                // Match the untabbed layout: selectors and band actions span the row below the plot.
                area = area.withWidth(inner);
                area.removeFromTop(juce::jmax(0, bandGrid.getY() - area.getY()) + 5);
                layoutBandChips(area, compact, place);
                layoutBandActions(area, place);
                layoutSpatialChoices(area, place);
                layoutSpatialDynamics(area, place);
            } else {
                layoutBandChips(page, compact, place);
                layoutBandActions(page, place);
                if (isSpatialEq()) {
                    layoutKnobGrid(page, false, place);
                    layoutSpatialChoices(page, place);
                    layoutSpatialDynamics(page, place);
                } else {
                    layoutEqControls(page, place);
                }
            }
        }
        area.removeFromTop(6);
        bounds(hint, area.removeFromTop(34));
        return juce::jmax(area.getY(), page.getY()) + 8;
    }
    void layoutContent() {
        const bool wide = !isSpatialEq() && getWidth() >= 620;
        const bool compact = !wide && content.getWidth() < compactWidth;
        auto area = content.getLocalBounds().reduced(8);
        auto top = area.removeFromTop(23);
        if (expand.isVisible()) expand.setBounds(top.removeFromRight(91));
        if (crossoverSlopeAttachment) {
            linearPhase.setBounds(top.removeFromRight(100));
            top.removeFromRight(fxui::gap);
        }
        heading.setBounds(top);
        area.removeFromTop(5);
        if (mix) {
            mix->setBounds(area.removeFromTop(fxui::mixHeight));
            area.removeFromTop(6);
        }
        juce::Rectangle<int> plotArea;
        if (wide) {
            plotArea = area.removeFromLeft(area.getWidth() * 44 / 100);
            area.removeFromLeft(6);
        }
        if (isSpatialEq()) {
            const auto layout = spatialLayout(juce::jmax(1, area.getWidth()));
            auto cameraRow = area.removeFromTop(24).withWidth(layout.plot.x);
            for (auto it = cameraButtons.rbegin(); it != cameraButtons.rend(); ++it) {
                it->setBounds(cameraRow.removeFromRight(spatialCameraWidth));
                cameraRow.removeFromRight(fxui::gap);
            }
            auto row = area.removeFromTop(layout.plotRowHeight());
            const auto plot = row.removeFromLeft(layout.plot.x).withHeight(layout.plot.y);
            if (spatialView) spatialView->setBounds(plot);
            if (spatialMonitor) spatialMonitor->setBounds(plot);
            if (layout.knobsAtRight) {
                row.removeFromLeft(3 * knobGap);
                for (size_t i = 0; i < bandControls.size(); ++i)
                    bandControls[i]->setBounds(row.getX() + int(i % 2) * (spatialSideKnob.width + knobGap),
                        row.getY() + int(i / 2) * (spatialSideKnob.height + knobGap),
                        spatialSideKnob.width, spatialSideKnob.height);
                if (layout.choicesAtRight) {
                    row.removeFromLeft(2 * spatialSideKnob.width + 4 * knobGap);
                    mode.setBounds(row.removeFromTop(spatialChoiceRow).withTrimmedBottom(2));
                    slope.setBounds(row.removeFromTop(spatialChoiceRow).withTrimmedBottom(2));
                }
            }
            area.removeFromTop(5);
            layoutBandChips(area, compact);
            layoutBandActions(area);
            if (!layout.knobsAtRight) layoutKnobGrid(area);
            if (!layout.choicesAtRight) layoutSpatialChoices(area, true);
            layoutSpatialDynamics(area, true);
        } else if (graph) {
            const auto [knobWidth, knobHeight] = knobCell();
            const int columns = juce::jmax(1, (area.getWidth() + knobGap) / (knobWidth + knobGap));
            const int gridHeight = ((int(bandControls.size() + controls.size()) + columns - 1) / columns)
                                   * (knobHeight + knobGap);
            const int graphHeight = wide ? juce::jlimit(200, 480, plotArea.getHeight() - 36)
                : compact ? 200 : juce::jlimit(260, 480, content.getHeight() - gridHeight - 209 - (mix ? fxui::mixHeight + 6 : 0));
            if (wide) {
                graph->setBounds(plotArea.removeFromTop(graphHeight));
                plotArea.removeFromTop(6);
            } else {
                graph->setBounds(area.removeFromTop(graphHeight));
                area.removeFromTop(5);
            }
            layoutBandChips(area, compact);
            layoutBandActions(area);
            layoutEqControls(area);
        } else {
            if (mode.getNumItems() > 0) {
                auto& lane = wide ? plotArea : area;
                auto choices = lane.removeFromTop(29);
                if (crossoverSlopeAttachment) {
                    slope.setBounds(choices.removeFromRight(juce::jmax(106, choices.getWidth() * 2 / 5)));
                    choices.removeFromRight(4);
                }
                mode.setBounds(choices);
                lane.removeFromTop(wide ? 4 : 6);
                if (crossoverSlopeAttachment && crossoverStatus.isVisible()) crossoverStatus.setBounds(lane.removeFromTop(16));
            }
            if (visual) {
                if (wide) {
                    const int footer = crossoverSlopeAttachment ? 42 : 36;
                    visual->setBounds(plotArea.removeFromTop(juce::jlimit(160, 480, plotArea.getHeight() - footer)));
                    plotArea.removeFromTop(6);
                } else {
                    const int plotHeight = crossoverSlopeAttachment ? (compact ? 230 : 260) : (compact ? 180 : 240);
                    visual->setBounds(area.removeFromTop(plotHeight));
                    area.removeFromTop(6);
                }
            }
            if (isWave()) {
                auto toggles = area.removeFromTop(25);
                raw.setButtonText("Raw");
                raw.setBounds(toggles.removeFromLeft(56));
                toggles.removeFromLeft(2);
                levelMatch.setButtonText("Match");
                levelMatch.setBounds(toggles.removeFromLeft(64));
                area.removeFromTop(2);
                qualityLabel.setBounds(area.removeFromTop(20));
                quality.setBounds(area.removeFromTop(29));
                area.removeFromTop(2);
            }
            if (crossoverSlopeAttachment) {
                constexpr int cutoffRowHeight = 58, cutoffRowGap = 4;
                for (auto& control : controls) {
                    control->setBounds(area.removeFromTop(cutoffRowHeight));
                    area.removeFromTop(cutoffRowGap);
                }
                if (crossoverShift) crossoverShift->setBounds(area.removeFromTop(cutoffRowHeight));
            } else layoutKnobGrid(area);

        }
        area.removeFromTop(6);
        hint.setBounds(wide ? plotArea : area);
    }
private:
    class ExpandedWindow final : public juce::DocumentWindow {
    public:
        ExpandedWindow(Processor& owner, size_t slot, NodeType type, Theme selectedTheme, juce::Component& anchor)
            : juce::DocumentWindow(type == NodeType::spatialEq ? "3D EQ | expanded editor" : "EQ8 | expanded editor", themePalette(selectedTheme).background, juce::DocumentWindow::closeButton) {
            // Desktop windows do not inherit the plugin editor's component tree.
            getProperties().set(vocalstackThemeProperty, int(selectedTheme));
            setUsingNativeTitleBar(true);
            panel = new ToneEffectPanel(owner, slot, type, true);
            panel->expand.setVisible(false);
            panel->expandedView = true;
            setContentOwned(panel, false);
            setResizable(true, false);
            setResizeLimits(400, 650, 1400, 1000);
            setWantsKeyboardFocus(false);
            setMouseClickGrabsKeyboardFocus(false);
            centreAroundComponent(&anchor, 780, 700);
            panel->setNeon(selectedTheme == Theme::neon);
        }
        void closeButtonPressed() override { setVisible(false); }
        void setTheme(Theme selectedTheme) {
            getProperties().set(vocalstackThemeProperty, int(selectedTheme));
            setBackgroundColour(themePalette(selectedTheme).background);
            panel->setNeon(selectedTheme == Theme::neon);
            repaint();
        }
    private:
        ToneEffectPanel* panel = nullptr; // owned by DocumentWindow
    };
    bool isWave() const { return type == NodeType::waveshaper; }
    bool isEq() const { return type == NodeType::equalizer; }
    bool isSpatialEq() const { return type == NodeType::spatialEq; }
    void layoutKnobGrid(juce::Rectangle<int>& area, bool dynamicsOnly = false, bool place = true) {
        const auto [knobWidth, knobHeight] = knobCell();
        const int columns = juce::jmax(1, (area.getWidth() + knobGap) / (knobWidth + knobGap));
        int index = 0;
        const auto layout = [&](auto& knobs) {
            for (auto& control : knobs) {
                if (control->slider.getSliderStyle() == juce::Slider::LinearHorizontal) continue;
                if (place) control->setBounds(area.getX() + (index % columns) * (knobWidth + knobGap),
                    area.getY() + (index / columns) * (knobHeight + knobGap),
                    juce::jmin(knobWidth, area.getWidth()), knobHeight);
                ++index;
            }
        };
        if (dynamicsOnly) layout(dynamicControls);
        else { layout(bandControls); layout(controls); }
        area.removeFromTop(((index + columns - 1) / columns) * (knobHeight + knobGap));
    }
    void layoutBandActions(juce::Rectangle<int>& area, bool place = true) {
        auto actions = area.removeFromTop(24);
        if (place) {
            bandOn.setBounds(actions.removeFromLeft(56));
            actions.removeFromLeft(2);
            remove.setBounds(actions.removeFromLeft(64));
        }
        area.removeFromTop(2);
    }
    void layoutEqControls(juce::Rectangle<int>& area, bool place = true) {
        const auto choice = area.removeFromTop(29);
        if (place) mode.setBounds(choice);
        area.removeFromTop(2);
        layoutKnobGrid(area, false, place);
        const auto adapt = area.removeFromTop(25).withWidth(64);
        if (place) {
            adaptive.setButtonText("Adapt Q");
            adaptive.setBounds(adapt);
        }
    }
    void layoutSpatialChoices(juce::Rectangle<int>& area, bool place) {
        const auto shape = area.removeFromTop(spatialChoiceRow).withTrimmedBottom(2);
        const auto cutSlope = area.removeFromTop(spatialChoiceRow).withTrimmedBottom(2);
        if (place) { mode.setBounds(shape); slope.setBounds(cutSlope); }
    }
    void layoutSpatialDynamics(juce::Rectangle<int>& area, bool place) {
        auto dynamicsRow = area.removeFromTop(29);
        if (place) {
            dynamicsLabel.setBounds(dynamicsRow.removeFromLeft(juce::jmin(128, dynamicsRow.getWidth() / 2)));
            dynamicsMode.setBounds(dynamicsRow);
        }
        area.removeFromTop(4);
        if (spatialDynamicsVisible) layoutKnobGrid(area, true, place);
    }
    void layoutBandChips(juce::Rectangle<int>& area, bool compact, bool place = true) {
        const int columns = compact ? 4 : 8;
        for (int row = 0; row < 8 / columns; ++row) {
            auto chips = area.removeFromTop(24);
            if (place) for (int col = 0; col < columns; ++col)
                bandButtons[size_t(row * columns + col)].setBounds(
                    chips.removeFromLeft(chips.getWidth() / (columns - col)).reduced(1));
        }
        area.removeFromTop(4);
    }
    void addControl(const char* field, const char* title, const char* unit) {
        auto c = std::make_unique<toneui::Control>(owner, toneParameterId(slot, field), title, unit);
        content.addAndMakeVisible(*c);
        controls.push_back(std::move(c));
    }
    void attachMode(const juce::String& id) {
        modeAttachment.reset();
        mode.setComponentID(id);
        mode.setWantsKeyboardFocus(false);
        mode.setMouseClickGrabsKeyboardFocus(false);
        parameterContent().addAndMakeVisible(mode);
        if (owner.parameters.getParameter(id)) {
            mode.setEnabled(true);
            modeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(owner.parameters, id, mode);
        } else mode.setEnabled(false);
    }
    void setupWave() {
        visual = std::make_unique<toneui::WaveshaperVisual>(owner, slot);
        content.addAndMakeVisible(*visual);
        mode.addItem("Follow legacy Shape automation", 1);
        for (size_t i = 0; i < Waveshaper::shapeNames.size(); ++i) {
            if (i == 0) mode.addSectionHeading("Classic");
            else if (i == 3) mode.addSectionHeading("Saturation");
            else if (i == 6) mode.addSectionHeading("Clipping");
            else if (i == 8) mode.addSectionHeading("Folding");
            else if (i == 12) mode.addSectionHeading("Rectification");
            else if (i == 14) mode.addSectionHeading("Destruction");
            else if (i == 17) mode.addSectionHeading("Curve shaping");
            juce::Image icon(juce::Image::ARGB, 32, 22, true);
            juce::Graphics glyph(icon);
            juce::Path curve;
            for (int step = 0; step <= 31; ++step) {
                const double x = -2.0 + 4.0 * step / 31;
                const float y = 11.0f - 8.0f * float(juce::jlimit(-1.0, 1.0, Waveshaper::transfer(x, int(i))));
                if (step == 0) curve.startNewSubPath(0, y); else curve.lineTo(float(step), y);
            }
            glyph.setColour(juce::Colour(0xffc4d6ce));
            glyph.strokePath(curve, juce::PathStrokeType(1.5f));
            mode.getRootMenu()->addItem(int(i + 2), Waveshaper::shapeNames[i], true, false, icon);
        }
        mode.setName("Waveshaper shape");
        mode.setTooltip("Original transfer curves grouped by family; the first three preserve legacy identities");
        attachMode(toneParameterId(slot, "WaveAlgorithm"));
        qualityLabel.setText("Quality", juce::dontSendNotification);
        qualityLabel.setFont(juce::Font(pixelFontOptions(fxui::controlFontSize)));
        for (auto* combo : { &mode, &quality })
            combo->getProperties().set("vocalstackControlFontSize", fxui::controlFontSize);
        qualityLabel.setInterceptsMouseClicks(false, false); content.addAndMakeVisible(qualityLabel);
        quality.setName("Waveshaper quality");
        quality.addItem("Off / project-rate ADAA", 1); quality.addItem("2x IIR", 2); quality.addItem("4x IIR", 3);
        quality.setComponentID(toneParameterId(slot, "WaveQuality"));
        quality.setTooltip("2x / 4x IIR oversampling reduces aliasing but is not phase-neutral. IIR filters have frequency-dependent phase; parallel paths may comb. Raw always runs at project rate; the quality value is retained while Raw is on.");
        content.addAndMakeVisible(quality);
        if (owner.parameters.getParameter(quality.getComponentID()))
            qualityAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(owner.parameters, quality.getComponentID(), quality);
        addControl("WaveDrive", "Drive", "dB");
        addControl("WaveOutput", "Output trim", "dB");
                addControl("WaveShapeAmount", "Shape", "%");
                raw.setButtonText("Raw / project-rate nonlinearity"); raw.setClickingTogglesState(true);
                raw.setComponentID(toneParameterId(slot, "WaveRaw"));
                raw.setTooltip("Bypass alias reduction at project sample rate. This also changes ADAA attenuation and phase; not a fixed grit amount.");
                content.addAndMakeVisible(raw);
        raw.onStateChange = [this] { updateWaveQuality(); };
        rawAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, toneParameterId(slot, "WaveRaw"), raw);
        updateWaveQuality();
        levelMatch.setButtonText("Level match");
        levelMatch.setClickingTogglesState(true);
        levelMatch.setComponentID(toneParameterId(slot, "WaveLevelMatch"));
        levelMatch.setTooltip("Bounded stereo RMS matching for audition; settles over time, not a limiter or LUFS match. Manual Output trim remains active.");
        content.addAndMakeVisible(levelMatch);
        levelMatchAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, levelMatch.getComponentID(), levelMatch);
        if (controls.size() > 2) controls[2]->setEnabled(Waveshaper::hasShapeAmount(toneui::effectiveWaveShape(owner, slot)));
        hint.setText("Raw adds aliasing; Quality reduces it.\nLevel match aids RMS comparison, not peak limiting.", juce::dontSendNotification);
    }
    void setupEq() {
        graph = std::make_unique<toneui::EqGraph>(owner, slot);
        graph->onSelect = [this](size_t band) { selectBand(band); };
        content.addAndMakeVisible(*graph);
        expand.setButtonText("Expand EQ");
        expand.setTooltip("Open a larger, resizable EQ editor. Both views follow host automation.");
        expand.onClick = [this] {
            const auto selectedTheme = componentTheme(*this, neon);
            if (!expanded) expanded = std::make_unique<ExpandedWindow>(owner, slot, type, selectedTheme, *this);
            expanded->setTheme(selectedTheme);
            expanded->setVisible(true);
            expanded->toFront(false);
        };
        content.addAndMakeVisible(expand);
        setupBandChips();
        for (size_t m = 0; m < toneui::modeLabels.size(); ++m) mode.addItem(toneui::modeLabels[m], int(m + 1));
        mode.setName("Band filter mode");
        remove.setButtonText("Remove");
        remove.setTooltip("Disable the selected band; its stable automation slot and values are retained");
        remove.onClick = [this] {
            toneui::edit(owner, eqBandParameterId(slot, selectedBand, "On"), 0);
            if (graph) graph->refresh();
            updateBandButtons();
        };
        content.addAndMakeVisible(remove);
        addControl("EqShift", "Frequency shift", "st");
        controls.back()->slider.setTooltip("Shift all band frequencies in semitones; graph handles show shifted frequency");
        addControl("EqGain", "Global output", "dB");
        adaptive.setButtonText("Adaptive Q");
        adaptive.setClickingTogglesState(true);
        adaptive.setTooltip("Narrow bell bandwidth with increasing absolute band gain");
        content.addAndMakeVisible(adaptive);
        const auto id = toneParameterId(slot, "EqAdaptiveQ");
                adaptive.setComponentID(id);
        if (owner.parameters.getParameter(id))
            adaptiveAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, id, adaptive);
        else adaptive.setEnabled(false);
        hint.setText("Click: bell | drag ends: shelf / sides: cut\nBottom: notch | Alt-wheel: Q | FFT: right dBFS scale", juce::dontSendNotification);
        selectBand(0);
    }
    void setupBandChips() {
        for (size_t b = 0; b < bandButtons.size(); ++b) {
            auto& button = bandButtons[b];
            button.setButtonText(juce::String(int(b + 1)));
            button.setName("Select EQ band " + juce::String(int(b + 1)));
            button.setTooltip("Select band " + juce::String(int(b + 1)) + "; selection does not alter audio");
            button.onClick = [this, b] { selectBand(b); };
            content.addAndMakeVisible(button);
        }
        bandOn.setButtonText("On");
        bandOn.setClickingTogglesState(true);
        bandOn.setTooltip("Enable this band without resetting its controls");
        content.addAndMakeVisible(bandOn);
    }
    using CameraView = SpatialEqView::CameraView;
    static constexpr double spatialLow = 20.0, spatialHigh = 20000.0;
    static double spatialFrequencyAt(double position) {
        return spatialLow * std::pow(spatialHigh / spatialLow, std::clamp(position, 0.0, 1.0));
    }
    float spatialFrequencyForEdit(float position) const {
        return float(std::min(spatialFrequencyAt(position), .475 * toneui::visualSampleRate(owner.getSampleRate())));
    }
    void finishSpatialGesture() {
        if (spatialFrequencyGesture) spatialFrequencyGesture->endGesture();
        if (spatialGainGesture) spatialGainGesture->endGesture();
        spatialFrequencyGesture.reset();
        spatialGainGesture.reset();
    }
    void moveSpatialBand(size_t index, float position, std::optional<float> gainDelta) {
        using namespace processorRouting;
        if (index >= spatialSlots.size()) return;
        const auto band = spatialSlots[index];
        const auto id = [&](size_t field) { return spatialEqBandParameterId(slot, band, field); };
        if (toneui::value(owner, id(spatialOn)) < .5f) return;
        const auto makeGesture = [&](size_t field) -> std::unique_ptr<juce::ParameterAttachment> {
            if (auto* p = owner.parameters.getParameter(id(field))) {
                auto attachment = std::make_unique<juce::ParameterAttachment>(*p, nullptr);
                attachment->beginGesture();
                return attachment;
            }
            return {};
        };
        if (!spatialFrequencyGesture) spatialFrequencyGesture = makeGesture(spatialFrequency);
        if (spatialFrequencyGesture) spatialFrequencyGesture->setValueAsPartOfGesture(spatialFrequencyForEdit(position));
        if (gainDelta && (spatialGainGesture || *gainDelta != 0.0f)
            && toneui::value(owner, id(spatialShape)) <= int(SpatialEqShape::HighShelf)) {
            if (!spatialGainGesture) {
                spatialDragStartGain = toneui::value(owner, id(spatialGain));
                spatialGainGesture = makeGesture(spatialGain);
            }
            if (spatialGainGesture) spatialGainGesture->setValueAsPartOfGesture(spatialDragStartGain + *gainDelta);
        }
        refreshSpatialView();
    }
    void addSpatialBand(float position, float gain, float depth) {
        using namespace processorRouting;
        for (size_t b = 0; b < bandButtons.size(); ++b) {
            const auto id = [&](size_t field) { return spatialEqBandParameterId(slot, b, field); };
            if (toneui::value(owner, id(spatialOn)) >= .5f) continue;
            toneui::edit(owner, id(spatialShape), 0);
            toneui::edit(owner, id(spatialFrequency), spatialFrequencyForEdit(position));
            toneui::edit(owner, id(spatialGain), gain);
            toneui::edit(owner, id(spatialQ), 1);
            toneui::edit(owner, id(spatialDepth), depth * 100);
            toneui::edit(owner, spatialEqSlopeParameterId(slot, b), float(spatialEqDefaultSlopeIndex));
            toneui::edit(owner, spatialEqDynamicParameterId(slot, b, dynamicMode), 0);
            toneui::edit(owner, id(spatialOn), 1);
            selectBand(b);
            refreshSpatialView();
            return;
        }
    }
    void removeSpatialBand(size_t band) {
        toneui::edit(owner, spatialEqBandParameterId(slot, band, processorRouting::spatialOn), 0);
        refreshSpatialView();
        updateBandButtons();
    }
    void refreshSpatialView() {
        if (!spatialView || !spatialView->isShowing()) return;
        using namespace processorRouting;
        const auto rate = toneui::visualSampleRate(owner.getSampleRate());
        if (!spatialResponse || spatialResponseRate != rate) {
            spatialResponse.reset();
            spatialCurves = {};
            spatialMotionCurves = {};
            spatialResponseRate = rate;
            spatialResponse = std::make_unique<SpatialEqResponse>(rate, spatialLow, spatialHigh,
                [this](size_t band, SpatialEqResponse::Revision revision, const SpatialEqView::Samples& samples) {
                    const bool motion = band >= SpatialEqResponse::motionSlotStart;
                    auto& curve = motion ? spatialMotionCurves[band - SpatialEqResponse::motionSlotStart] : spatialCurves[band];
                    if (curve.revision != revision) return;
                    curve.samples = samples;
                    curve.measuredPosition = curve.requestedPosition;
                    if (motion) curve.revision = 0;
                    spatialCurvesDirty = true;
                });
        }
        const auto parameter = [&](const juce::String& id, float fallback) {
            return toneui::visualParameter(owner, id, fallback, &spatialModulation);
        };
        const auto offsets = owner.getFilterMotionOffsets(slot);
        const bool effectEnabled = parameter(fxParameterId(slot, "On"), 1.f) >= .5f;
        int validSamples = SpatialEqView::responseSize;
        while (validSamples > 1 && spatialFrequencyAt(double(validSamples - 1) / (SpatialEqView::responseSize - 1)) > rate * .5)
            --validSamples;
        std::vector<size_t> slots;
        std::vector<SpatialEqView::Band> bands;
        int selected = -1;
        bool bandsChanged = std::exchange(spatialCurvesDirty, false);
        for (size_t b = 0; b < spatialCurves.size(); ++b) {
            SpatialEqValues values{};
            for (size_t field = 0; field < values.size(); ++field)
                values[field] = parameter(spatialEqBandParameterId(slot, b, field), spatialEqFields[field].initial);
            auto band = spatialEqBandFromValues(values);
            auto& curve = spatialCurves[b];
            if (!band.enabled) {
                if (curve.revision) spatialResponse->discard(b);
                curve = {};
                discardSpatialMotion(b);
                continue;
            }
            band.slopeDbPerOctave = spatialEqSlopeFromIndex(parameter(spatialEqSlopeParameterId(slot, b), float(spatialEqDefaultSlopeIndex)));
            const auto hz = std::min(double(band.frequency), rate * .475);
            const float position = float(std::log(hz / spatialLow) / std::log(spatialHigh / spatialLow));
            const bool cut = band.shape == SpatialEqShape::LowCut || band.shape == SpatialEqShape::HighCut;
            const auto key = std::tuple{band.shape, hz, band.shape <= SpatialEqShape::HighShelf ? band.gainDb : 0.f,
                cut && band.slopeDbPerOctave == 6 ? 0.f : band.q, cut ? band.slopeDbPerOctave : 0};
            if (!curve.revision || curve.key != key) {
                if (std::get<0>(curve.key) != band.shape) {
                    curve.samples = {};
                    curve.measuredPosition.reset();
                }
                curve.key = key;
                curve.requestedPosition = position;
                curve.revision = spatialResponse->request(b, band);
                bandsChanged = true;
            }
            if (curve.depth != band.depth) bandsChanged = true;
            curve.depth = band.depth;
            if (b == selectedBand) selected = int(bands.size());
            auto& viewBand = bands.emplace_back(SpatialEqView::Band{curve.samples, position, band.depth, {}, int(b), curve.measuredPosition});
            auto& motion = spatialMotionCurves[b];
            const float shift = offsets[b];
            const auto upper = std::min(spatialHigh, rate * .475);
            const auto shifted = effectEnabled && std::isfinite(shift) && shift != 0.f
                ? float(std::clamp(double(band.frequency) * std::exp2(double(shift) / 12.), spatialLow, upper))
                : float(hz);
            if (shifted == float(hz)) {
                bandsChanged |= discardSpatialMotion(b);
            } else {
                auto motionKey = key;
                std::get<1>(motionKey) = std::get<1>(motion.key);
                if ((motion.revision || motion.measuredPosition) && motionKey != motion.key)
                    bandsChanged |= discardSpatialMotion(b);
                auto shiftedKey = key;
                std::get<1>(shiftedKey) = shifted;
                // Finish one measurement before starting the latest cutoff so fast envelopes
                // cannot keep cancelling every in-flight response. Draw the last real sample.
                if (!motion.revision && (!motion.measuredPosition || motion.key != shiftedKey)) {
                    band.frequency = shifted;
                    motion.key = shiftedKey;
                    motion.requestedPosition = float(std::log(shifted / spatialLow) / std::log(spatialHigh / spatialLow));
                    motion.revision = spatialResponse->request(b + SpatialEqResponse::motionSlotStart, band);
                }
                if (motion.measuredPosition && *motion.measuredPosition != position)
                    viewBand.motion = SpatialEqView::Band::Motion{motion.samples, *motion.measuredPosition, validSamples};
            }
            slots.push_back(b);
        }
        if (bandsChanged || slots != spatialSlots) spatialView->setBands(bands);
        spatialSlots = std::move(slots);
        spatialView->setSelectedBand(selected);
    }
    bool discardSpatialMotion(size_t b) {
        auto& motion = spatialMotionCurves[b];
        if (motion.revision || motion.measuredPosition)
            spatialResponse->discard(b + SpatialEqResponse::motionSlotStart);
        const bool wasVisible = motion.measuredPosition.has_value();
        motion = {};
        return wasVisible;
    }
    void refreshSpatialSpectrum() {
        SpatialEqView::Samples levels{};
        if (spatialMonitor->hasLiveFrame()) {
            const auto rate = spatialMonitor->monitorFrame().sampleRate;
            for (size_t i = 0; i < levels.size(); ++i) {
                const auto hz = spatialFrequencyAt(float(i) / float(levels.size() - 1));
                const auto db = spatialMonitor->inputSpectrum().levelDbAt(hz, rate);
                levels[i] = std::clamp((db + 96.f) / 96.f, 0.f, 1.f);
            }
        }
        spatialView->setSpectrum(levels, {});
    }
    void setupSpatialEq() {
        setupBandChips();
        spatialMonitor = std::make_unique<toneui::FxMonitorView>(owner, slot, true);
        spatialMonitor->setInterceptsMouseClicks(false, false);
        content.addAndMakeVisible(*spatialMonitor);
        spatialView = std::make_unique<SpatialEqView>();
        spatialView->setName("3D EQ response and input spectrum");
        spatialView->setReferenceStyle(true);
        content.addAndMakeVisible(*spatialView);
        spatialView->setBandEditCallbacks({
            [this](float position, float gain) { addSpatialBand(position, gain, 0); },
            [this](size_t index) { if (index < spatialSlots.size()) selectBand(spatialSlots[index]); },
            [this](size_t index) { if (index < spatialSlots.size()) removeSpatialBand(spatialSlots[index]); },
            {},
            [this](size_t index, float delta) {
                if (index >= spatialSlots.size()) return;
                const auto id = spatialEqBandParameterId(slot, spatialSlots[index], processorRouting::spatialQ);
                toneui::edit(owner, id, std::clamp(toneui::value(owner, id, 1.f) * std::pow(2.f, delta), .1f, 30.f));
                refreshSpatialView();
            },
            [this](size_t index, float position) { moveSpatialBand(index, position, std::nullopt); },
            [this](float position, float gain, float depth) { addSpatialBand(position, gain, depth); },
            [this] { finishSpatialGesture(); },
            [this](size_t index, float position, float delta) { moveSpatialBand(index, position, delta); }});
        for (size_t i = 0; i < cameraButtons.size(); ++i) {
            auto& button = cameraButtons[i];
            button.setButtonText(std::array{"3D", "Top", "Front"}[i]);
            button.onClick = [this, i] { spatialView->setCameraView(static_cast<CameraView>(i)); };
            content.addAndMakeVisible(button);
        }
        spatialView->onCameraViewChanged = [this](CameraView view) {
            for (size_t i = 0; i < cameraButtons.size(); ++i)
                cameraButtons[i].setToggleState(i == size_t(view), juce::dontSendNotification);
        };
        spatialView->onCameraViewChanged(CameraView::threeD);
        expand.setButtonText("Expand");
        expand.onClick = [this] {
            const auto selectedTheme = componentTheme(*this, neon);
            if (!expanded) expanded = std::make_unique<ExpandedWindow>(owner, slot, type, selectedTheme, *this);
            expanded->setVisible(true);
            expanded->toFront(false);
        };
        content.addChildComponent(expand);
        remove.setButtonText("Remove");
        remove.onClick = [this] { removeSpatialBand(selectedBand); };
        content.addAndMakeVisible(remove);
        mode.addItemList(processorRouting::spatialEqShapeNames, 1);
        mode.setName("3D EQ band shape");
        slope.addItemList(processorRouting::spatialEqSlopeNames, 1);
        slope.setName("3D EQ cut slope");
        slope.setTooltip("Slope applies only to Low Cut and High Cut. A 6 dB/oct cut ignores Q.");
        dynamicsLabel.setText("Internal dynamics", juce::dontSendNotification);
        dynamicsLabel.setFont(hint.getFont());
        dynamicsLabel.setInterceptsMouseClicks(false, false);
        content.addAndMakeVisible(dynamicsLabel);
        dynamicsMode.addItemList(processorRouting::spatialEqDynamicModeNames, 1);
        dynamicsMode.setName("3D EQ internal dynamics");
        dynamicsMode.setTooltip("Bell and shelves only. Downward cuts and Upward boosts above threshold using the internal detector.");
        hint.setText("Depth is per band. At 0%, only the direct EQ is heard.", juce::dontSendNotification);
        selectBand(0);
    }
    void setupBands() {
        visual = std::make_unique<toneui::CrossoverVisual>(owner, slot);
        content.addAndMakeVisible(*visual);
        mode.addItem("2 bands", 1);
        mode.addItem("3 bands", 2);
        mode.setName("Number of crossover bands");
        mode.setTooltip("Select two or three audio branches; inactive Mid wiring/settings are retained");
        attachMode(toneParameterId(slot, "BandCount"));
        linearPhase.setButtonText("Linear Phase");
        linearPhase.setClickingTogglesState(true);

        linearPhase.onClick = [this] {
            juce::String error;
            const auto safe = juce::Component::SafePointer<ToneEffectPanel>(this);
            const bool success = owner.setMultibandLinearPhase(slot, linearPhase.getToggleState(), error);
            if (safe == nullptr) return;
            crossoverModeError = success ? juce::String{} : (error.isNotEmpty() ? error : juce::String("Could not change crossover mode."));
            updateBands();
        };
        content.addAndMakeVisible(linearPhase);
        crossoverStatus.setFont(hint.getFont());
        crossoverStatus.setComponentID("multibandLatency");
        crossoverStatus.setInterceptsMouseClicks(false, false);
        content.addAndMakeVisible(crossoverStatus);
        for (size_t i = 0; i < toneui::crossoverSlopeNames.size(); ++i)
            slope.addItem(toneui::crossoverSlopeNames[i], int(i) + 1);
        slope.setName("Crossover slope or transition width");
        slope.setTooltip("Select the legacy slope in dB per octave or the linear-phase FIR transition width. "
                         "Wide blends bands over a broader frequency range; Narrow separates them more sharply.");
        slope.setComponentID(crossoverSlopeParameterId(slot));
        content.addAndMakeVisible(slope);
        crossoverSlopeAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            owner.parameters, crossoverSlopeParameterId(slot), slope);
        addControl("CrossoverLow", "Low crossover", "Hz");
        addControl("CrossoverHigh", "High crossover", "Hz");
        for (auto& control : controls) control->usePointerOnlyBar();
        crossoverShift = std::make_unique<toneui::CrossoverShift>(owner, slot);
        content.addAndMakeVisible(*crossoverShift);
        controls[0]->slider.setTooltip("Low / High transition with two bands; Low / Mid transition with three bands.");
        controls[1]->slider.setTooltip("Mid / High transition with three bands. Keep above the low crossover.");
        updateBands();
    }
    void bindSpatialChoice(toneui::PassiveComboBox& combo, const juce::String& id,
                           std::unique_ptr<juce::ParameterAttachment>& attachment) {
        combo.onChange = nullptr;
        attachment.reset();
        combo.setComponentID(id);
        parameterContent().addAndMakeVisible(combo);
        if (auto* parameter = owner.parameters.getParameter(id)) {
            attachment = std::make_unique<juce::ParameterAttachment>(*parameter, [this, &combo](float raw) {
                combo.setSelectedId(int(std::lround(raw)) + 1, juce::dontSendNotification);
                updateSpatialBandControls();
            });
            combo.onChange = [&combo, &attachment] {
                if (attachment && combo.getSelectedId() > 0)
                    attachment->setValueAsCompleteGesture(float(combo.getSelectedId() - 1));
            };
            attachment->sendInitialUpdate();
        }
    }
    void updateSpatialBandControls() {
        const int shape = mode.getSelectedId() - 1;
        const bool cut = shape == int(SpatialEqShape::LowCut) || shape == int(SpatialEqShape::HighCut);
        const bool tonal = shape >= int(SpatialEqShape::Bell) && shape <= int(SpatialEqShape::HighShelf);
        slope.setEnabled(cut);
        dynamicsMode.setEnabled(tonal);
        const bool showDynamics = tonal && dynamicsMode.getSelectedId() > 1;
        for (auto& control : dynamicControls) control->setVisible(showDynamics);
        if (bandControls.size() == 4) {
            bandControls[1]->setEnabled(tonal);
            bandControls[2]->setEnabled(!cut || processorRouting::spatialEqSlopeFromIndex(float(slope.getSelectedId() - 1)) != 6);
        }
        if (spatialDynamicsVisible != showDynamics) {
            spatialDynamicsVisible = showDynamics;
            if (!dynamicControls.empty()) resized();
        }
    }
    void selectBand(size_t band) {
        if (band > 7) return;
        // Re-selecting the current chip must not interrupt a live text/slider edit.
        if (selectedBand == band && !bandControls.empty()) return;
        selectedBand = band;
        modeAttachment.reset();
        enabledAttachment.reset();
        bandControls.clear();
        dynamicControls.clear();
        if (isSpatialEq()) {
            bindSpatialChoice(mode, spatialEqBandParameterId(slot, band, processorRouting::spatialShape), spatialShapeAttachment);
            bindSpatialChoice(slope, spatialEqSlopeParameterId(slot, band), spatialSlopeAttachment);
            bindSpatialChoice(dynamicsMode, spatialEqDynamicParameterId(slot, band, processorRouting::dynamicMode), spatialDynamicModeAttachment);
        } else attachMode(eqBandParameterId(slot, band, "Mode"));
        const auto onId = isSpatialEq() ? spatialEqBandParameterId(slot, band, processorRouting::spatialOn)
                                       : eqBandParameterId(slot, band, "On");
        bandOn.setComponentID(onId);
        if (owner.parameters.getParameter(onId)) {
            bandOn.setEnabled(true);
            enabledAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, onId, bandOn);
        } else bandOn.setEnabled(false);
        const std::array<const char*, 3> fields{"Frequency", "Gain", "Q"};
        const std::array<const char*, 3> titles{"Frequency", "Gain", "Q"};
        const std::array<const char*, 3> units{"Hz", "dB", "Q"};
        const auto add = [&](const juce::String& id, const char* title, const char* unit) {
            auto c = std::make_unique<toneui::Control>(owner, id, title, unit);
            parameterContent().addAndMakeVisible(*c);
            c->setNeon(neon);
            bandControls.push_back(std::move(c));
        };
        if (isSpatialEq()) {
            for (size_t p = processorRouting::spatialFrequency; p <= processorRouting::spatialDepth; ++p) {
                const auto& d = processorRouting::spatialEqFields[p];
                add(spatialEqBandParameterId(slot, band, p), d.label, d.unit);
            }
            constexpr std::array<const char*, 4> tips{"Detector level above which the band engages.",
                "Maximum dynamic cut or boost, in dB.", "How quickly the band engages.", "How quickly the band returns to its static gain."};
            for (size_t field = processorRouting::dynamicThreshold; field < spatialEqDynamicFieldsPerBand; ++field) {
                const auto& d = processorRouting::spatialEqDynamicFields[field];
                auto c = std::make_unique<toneui::Control>(owner, spatialEqDynamicParameterId(slot, band, field), d.label, d.unit);
                c->slider.setTooltip(tips[field - processorRouting::dynamicThreshold]);
                parameterContent().addChildComponent(*c);
                c->setNeon(neon);
                dynamicControls.push_back(std::move(c));
            }
            updateSpatialBandControls();
        } else {
            for (size_t i = 0; i < fields.size(); ++i) add(eqBandParameterId(slot, band, fields[i]), titles[i], units[i]);
            graph->select(band);
        }
        if (spatialView) refreshSpatialView();
        updateBandButtons();
        detail::passiveControl(*this);
        if (rackSpatialBandSelected) rackSpatialBandSelected(band);
        resized();
    }
    void updateBandButtons() {
        if (!isEq() && !isSpatialEq()) return;
        for (size_t b = 0; b < bandButtons.size(); ++b) {
            auto& button = bandButtons[b];
            const auto id = isSpatialEq() ? spatialEqBandParameterId(slot, b, processorRouting::spatialOn)
                                          : eqBandParameterId(slot, b, "On");
            const bool enabled = toneui::value(owner, id) >= 0.5f;
            const auto p = themePalette(*this, neon);
            const auto back = spatialBackColour(componentTheme(*this, neon), p);
            const auto colour = isSpatialEq() ? p.accent.interpolatedWith(back, .01f * toneui::value(owner,
                spatialEqBandParameterId(slot, b, processorRouting::spatialDepth))) : toneui::bandColour(b, *this, neon);
            button.setToggleState(b == selectedBand, juce::dontSendNotification);
            button.setColour(juce::TextButton::buttonColourId, colour.withAlpha(enabled ? 0.30f : 0.08f));
            button.setColour(juce::TextButton::buttonOnColourId, colour.withAlpha(enabled ? 0.85f : 0.4f));
            const bool device = componentTheme(*this, neon) == Theme::device;
            button.setColour(juce::TextButton::textColourOffId, enabled ? colour.brighter(0.25f)
                : device ? juce::Colour(0xff89959d) : p.muted);
            button.setColour(juce::TextButton::textColourOnId, device ? juce::Colour(0xffeef2ee)
                : enabled ? p.background : p.text);
        }
        if (isSpatialEq()) remove.setEnabled(bandOn.getToggleState());
        if (isEq() && bandControls.size() == 3) {
            const auto bandMode = int(std::lround(toneui::value(owner, eqBandParameterId(slot, selectedBand, "Mode"))));
            bandControls[1]->setEnabled(bandMode <= 4);
            bandControls[2]->setEnabled(bandMode != 5 && bandMode != 9);
        }
    }
    void updateBands() {
        const bool requested = owner.multibandLinearPhase(slot);
        const bool active = owner.multibandLinearPhase(slot, true);
        linearPhase.setToggleState(requested, juce::dontSendNotification);
        const auto& names = requested ? toneui::crossoverTransitionNames : toneui::crossoverSlopeNames;
        if (slope.getItemText(0) != names[0]) {
            const int selectedId = slope.getSelectedId();
            for (size_t i = 0; i < names.size(); ++i) slope.changeItemText(int(i) + 1, names[i]);
            slope.setSelectedId(selectedId, juce::dontSendNotification);
        }
        const auto latency = owner.getLatencyReadout();
        const int activeSamples = latency.nodeSamples(uint32_t(99 + slot), NodeType::crossover);
        const int requestedSamples = requested ? Multiband::latencySamples : 0;
        linearPhase.setTooltip(juce::String("Request the linear-phase FIR crossover")
            + (latency.showNodeReadouts ? " (" + latency.milliseconds(Multiband::latencySamples) + " latency)" : "")
            + ". Off uses the zero-latency legacy IIR crossover.");
        auto status = activeSamples < 0 ? juce::String("Not active") : "Active: " + latency.milliseconds(activeSamples);
        if (latency.pending && requestedSamples != activeSamples)
            status += " | " + latency.milliseconds(requestedSamples) + " pending";
        crossoverStatus.setText(status, juce::dontSendNotification);
        if (crossoverStatus.isVisible() != latency.showNodeReadouts) {
            crossoverStatus.setVisible(latency.showNodeReadouts);
            resized();
        }
        if (active != crossoverActiveLinearPhase) {
            crossoverActiveLinearPhase = active;
            visual->repaint();
        }
        const auto* count = owner.parameters.getParameter(toneParameterId(slot, "BandCount"));
        const bool three = count != nullptr && count->getValue() >= 0.5f;
        if (rackBandCount) mode.setSelectedId(three ? 2 : 1, juce::dontSendNotification);
        if (controls.size() >= 2) controls[1]->setEnabled(three);
        const auto low = toneui::value(owner, toneParameterId(slot, "CrossoverLow"), 250);
        const auto high = toneui::value(owner, toneParameterId(slot, "CrossoverHigh"), 4000);
        const bool bypassed = toneui::value(owner, fxParameterId(slot, "On"), 1) < 0.5f;
        hint.setText(crossoverModeError.isNotEmpty() ? crossoverModeError
            : bypassed ? "Bypassed: one full-band output. Branch wiring and settings are retained."
            : !three ? "Mid wiring and the high crossover are retained."
            : active && low >= high ? "Separate the cutoffs to restore the Mid band."
            : "Route Low / Mid / High to FX, then recombine.", juce::dontSendNotification);
    }
    void updateWaveQuality() {
        const bool rawActive = raw.getToggleState();
        quality.setEnabled(qualityAttachment != nullptr && !rawActive);
        qualityLabel.setAlpha(rawActive ? .45f : 1.0f);
    }
    void timerCallback() override {
        if (!isShowing()) return;
        if (graph) { graph->refresh(); updateBandButtons(); }
        else if (spatialView) {
            auto snapshot = owner.getModulationSnapshot();
            if (snapshot.consistent) spatialModulation = std::move(snapshot);
            refreshSpatialView();
            refreshSpatialSpectrum();
            updateBandButtons();
        }
        else if (!isWave() && slot >= 1 && slot <= 15) updateBands();
        if (isWave()) {
            updateWaveQuality();
            const int shape = toneui::effectiveWaveShape(owner, slot);
            mode.changeItemText(1, "Legacy: " + juce::String(Waveshaper::shapeNames[size_t(std::clamp(int(toneui::value(owner, toneParameterId(slot, "WaveShape"))), 0, 2))]));
            if (controls.size() > 2) controls[2]->setEnabled(Waveshaper::hasShapeAmount(shape));
        }
        modulationui::refreshWithSelection(*this, owner, owner.getModulationSnapshot(), owner.getModulationState(), owner.modulationAssignmentId());
        mode.repaint(); quality.repaint(); bandOn.repaint(); adaptive.repaint(); raw.repaint(); levelMatch.repaint();
                if (expandedView) expand.setVisible(false);
    }
    modulationui::PanelStyle panelStyle;
    Processor& owner;
    size_t slot, selectedBand = 0;
    NodeType type;
    bool neon = false, expandedView = false, spatialDynamicsVisible = false;
    FluidBackground background;
    juce::Component content, rackParameters;
    juce::Component* rackPages = nullptr;
    std::function<int(int, RackPageColumns, bool)> rackPagesHeight;
    std::function<void(size_t)> rackSpatialBandSelected;
    PassiveViewport contentViewport;
    juce::Label heading, hint, qualityLabel, dynamicsLabel, crossoverStatus;
    toneui::PassiveComboBox mode, quality, slope, dynamicsMode;
    juce::TextButton expand, remove, linearPhase;
    bool crossoverActiveLinearPhase = false;
    juce::String crossoverModeError;
    std::function<void(int)> rackBandCount;
        modulationui::Button bandOn, adaptive, raw, levelMatch;
    std::array<juce::TextButton, 8> bandButtons;
    std::vector<std::unique_ptr<toneui::Control>> controls, bandControls, dynamicControls;
    std::unique_ptr<toneui::CrossoverShift> crossoverShift;
    struct SpatialCurve {
        SpatialEqResponse::Revision revision = 0;
        std::tuple<SpatialEqShape, double, float, float, int> key{};
        SpatialEqView::Samples samples{};
        float depth = 0, requestedPosition = 0;
        std::optional<float> measuredPosition;
    };
    std::array<SpatialCurve, SpatialEqSettings::bandCount> spatialCurves{}, spatialMotionCurves{};
    std::vector<size_t> spatialSlots;
    ModulationSnapshot spatialModulation;
    double spatialResponseRate = 0;
    bool spatialCurvesDirty = false;
    float spatialDragStartGain = 0;
    std::unique_ptr<juce::ParameterAttachment> spatialFrequencyGesture, spatialGainGesture;
    std::array<juce::TextButton, 3> cameraButtons;
    std::unique_ptr<toneui::FxMonitorView> spatialMonitor;
    std::unique_ptr<SpatialEqView> spatialView;
    std::unique_ptr<SpatialEqResponse> spatialResponse;
    std::unique_ptr<toneui::EqGraph> graph;
    std::unique_ptr<toneui::FxMonitorView> visual;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttachment, qualityAttachment, crossoverSlopeAttachment;
    std::unique_ptr<juce::ParameterAttachment> spatialShapeAttachment, spatialSlopeAttachment, spatialDynamicModeAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> enabledAttachment, adaptiveAttachment, rawAttachment, levelMatchAttachment;
    std::unique_ptr<ExpandedWindow> expanded;
};
} // namespace vocalstack
