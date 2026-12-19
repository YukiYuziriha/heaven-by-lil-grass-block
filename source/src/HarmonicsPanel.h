#pragma once
#include "Harmonics.h"
#include "HarmonicsGraph.h"
#include "ParameterKnob.h"
#include "ModulationUI.h"
#include "DoublerPanel.h"

namespace vocalstack {
class HarmonicsPanel final : public juce::Component, private juce::Timer {
public:
    HarmonicsPanel(Processor& processor, size_t fxSlot) : owner(processor), slot(fxSlot), graph(processor, fxSlot) {
        setComponentID("harmonicsPanel");
        mix = std::make_unique<ParameterKnob>(owner, fxParameterId(slot, "Mix"), "Mix", "%");
        mix->setLinear(true);
        addAndMakeVisible(*mix);
        match.setButtonText("Match");
        match.setComponentID("harmonicsPhaseMatch");
        match.setClickingTogglesState(true);
        match.onClick = [this] {
            juce::String error;
            const auto safe = juce::Component::SafePointer<HarmonicsPanel>(this);
            const bool success = owner.setHarmonicsMatch(slot, match.getToggleState(), error);
            if (safe == nullptr) return;
            matchError = success ? juce::String{} : (error.isNotEmpty() ? error : juce::String("Could not change Match mode."));
            updateMatch();
        };
        addAndMakeVisible(match);
        matchStatus.setComponentID("harmonicsMatchLatency");
        matchStatus.setInterceptsMouseClicks(false, false);
        matchStatus.setMinimumHorizontalScale(1.f);
        addAndMakeVisible(matchStatus);
        for (size_t field = 0; field < harmonicsParameterCount; ++field) {
            const auto& d = harmonicsParameters[field];
            const auto id = harmonicsParameterId(slot, field);
            if (d.discrete) {
                const bool tracking = field == size_t(HarmonicsParameter::pitchTracking);
                const bool solo = field >= size_t(HarmonicsParameter::soloH1);
                const size_t index = solo ? field - size_t(HarmonicsParameter::soloH1)
                    : tracking ? 0 : (field - size_t(HarmonicsParameter::band1On)) / 4;
                auto& button = tracking ? pitchTracking : solo ? soloButtons[index] : bandButtons[index];
                button.setModulationOwner(owner);
                button.setComponentID(id);
                button.setButtonText(solo ? "Solo" : d.name);
                button.setClickingTogglesState(true);
                content.addAndMakeVisible(button);
                auto& link = tracking ? pitchTrackingLink : solo ? soloLinks[index] : bandLinks[index];
                link = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, id, button);
                if (tracking) button.setTooltip("Track the input fundamental inside the selected pitch-search range with Band 1 in low-pass mode");
                else if (solo) button.setTooltip(juce::String(d.name) + " inside the effect. Multiple solos can be active.");
                else if (index == 0) button.setTooltip("Band 1 becomes low-pass at the lower frequency limit or when Pitch Track is on; otherwise band-pass.");
                continue;
            }
            const bool strength = field == size_t(HarmonicsParameter::strength);
            const juce::String name = field == size_t(HarmonicsParameter::h1) ? "H1 Dry" : d.name;
            auto knob = std::make_unique<ParameterKnob>(owner, id, name, strength ? "%" : d.unit);
            if (strength) {
                knob->slider.textFromValueFunction = [](double value) { return juce::String(value * 100, 0) + "%"; };
                knob->slider.valueFromTextFunction = [](const juce::String& value) { return value.getDoubleValue() / 100; };
            } else if (field <= size_t(HarmonicsParameter::h5)) {
                knob->slider.textFromValueFunction = [](double value) {
                    return value <= -96 ? juce::String("Mute") : juce::String(value, 1) + " dB";
                };
                knob->slider.valueFromTextFunction = [](const juce::String& value) {
                    return value.equalsIgnoreCase("Mute") ? -96.0 : value.getDoubleValue();
                };
            } else if (field == size_t(HarmonicsParameter::dynamics) || field == size_t(HarmonicsParameter::spread)) {
                knob->slider.textFromValueFunction = [](double value) { return juce::String(value, 2); };
            } else if (juce::String(d.unit) == "Hz") {
                knob->slider.textFromValueFunction = [](double value) {
                    return value >= 1000 ? juce::String(value / 1000, 2) + " kHz" : juce::String(value, 1) + " Hz";
                };
                knob->slider.valueFromTextFunction = [](const juce::String& value) {
                    return value.getDoubleValue() * (value.containsIgnoreCase("k") ? 1000 : 1);
                };
            }
            knob->slider.updateText();
            content.addAndMakeVisible(*knob);
            knobs[field] = std::move(knob);
        }
        content.addAndMakeVisible(graph);
        harmonicLabel.setText("Harmonic levels", juce::dontSendNotification);
        shapeLabel.setText("Harmonic shaping", juce::dontSendNotification);
        for (auto* label : {&harmonicLabel, &shapeLabel}) {
            label->setInterceptsMouseClicks(false, false);
            content.addAndMakeVisible(*label);
        }
        viewport.setComponentID("harmonicsControlsViewport");
        viewport.setViewedComponent(&content, false);
        viewport.setScrollBarsShown(true, false);
        addAndMakeVisible(viewport);
        detail::passiveControl(*this);
        updateMatch();
        startTimerHz(12);
    }
    ~HarmonicsPanel() override { stopTimer(); }
    void setInspectorLayout(bool value) { inspector = value; resized(); }
    void setNeon(bool value) {
        neon = value;
        mix->setNeon(value);
        for (auto& knob : knobs) if (knob) knob->setNeon(value);
        for (size_t h = 2; h <= 5; ++h) {
            knobs[h - 1]->slider.setColour(juce::Slider::trackColourId, harmonicOrderColour(h));
            knobs[h - 1]->slider.setColour(juce::Slider::thumbColourId, harmonicOrderColour(h));
        }
        graph.setNeon(value);
        const auto p = themePalette(*this, neon);
        for (auto& button : bandButtons) modulationui::styleButton(button, p);
        for (auto& button : soloButtons) modulationui::styleButton(button, p);
        modulationui::styleButton(pitchTracking, p);
        modulationui::styleButton(match, p);
        matchStatus.setFont(themeFont(componentTheme(*this, neon), fxui::controlFontSize));
        matchStatus.setColour(juce::Label::textColourId, p.secondary);
        for (auto* label : {&harmonicLabel, &shapeLabel}) {
            label->setFont(themeFont(componentTheme(*this, neon), fxui::controlFontSize));
            label->setColour(juce::Label::textColourId, p.text);
        }
        repaint();
    }
    juce::Component* revealParameter(const juce::String& id) {
        if (mix->slider.getComponentID() == id) return &mix->slider;
        for (auto& knob : knobs) if (knob && knob->slider.getComponentID() == id) {
            viewport.setViewPosition(0, knob->getY());
            return &knob->slider;
        }
        for (auto& button : bandButtons) if (button.getComponentID() == id) {
            viewport.setViewPosition(0, button.getY());
            return &button;
        }
        for (auto& button : soloButtons) if (button.getComponentID() == id) {
            viewport.setViewPosition(0, button.getY());
            return &button;
        }
        if (pitchTracking.getComponentID() == id) {
            viewport.setViewPosition(0, pitchTracking.getY());
            return &pitchTracking;
        }
        return nullptr;
    }
    int preferredRackHeightForWidth(int width) {
        return 2 * inset + fxui::mixHeight + headerHeight + 2 * fxui::gap + layoutContent(juce::jmax(1, width - 2 * inset - viewport.getScrollBarThickness()), false);
    }
    void resized() override {
        auto area = getLocalBounds().reduced(inset);
        mix->setBounds(area.removeFromTop(fxui::mixHeight));
        area.removeFromTop(fxui::gap);
        auto mode = area.removeFromTop(headerHeight);
        match.setBounds(mode.removeFromLeft(100));
        mode.removeFromLeft(fxui::gap);
        matchStatus.setBounds(mode);
        area.removeFromTop(fxui::gap);
        viewport.setBounds(area);
        const int width = juce::jmax(1, area.getWidth() - viewport.getScrollBarThickness());
        content.setSize(width, layoutContent(width, true));
    }
private:
    void timerCallback() override { if (isShowing()) { updateMatch(); graph.repaint(); } }
    void updateMatch() {
        const bool requested = owner.harmonicsMatch(slot);
        match.setToggleState(requested, juce::dontSendNotification);
        const auto latency = owner.getLatencyReadout();
        const int active = latency.nodeSamples(uint32_t(99 + slot), NodeType::harmonics);
        const int target = requested ? Harmonics::matchLatency(latency.sampleRate) : Harmonics::minimalLatency;
        juce::String status;
        if (matchError.isNotEmpty()) status = "Match unavailable";
        else if (latency.pending && active != target) status = latency.milliseconds(target) + " pending";
        else if (latency.showNodeReadouts) status = active < 0 ? "Not active" : "Active: " + latency.milliseconds(active);
        matchStatus.setText(status, juce::dontSendNotification);
        match.setTooltip(juce::String("Request phase Match mode with 40 ms of latency. Off uses the low-latency process.")
            + (matchError.isNotEmpty() ? " " + matchError : juce::String())
            + (status.isNotEmpty() ? " " + status : juce::String()));
    }
    int layoutContent(int width, bool place) {
        const auto cell = fxui::knobCell(inspector ? fxui::Density::routing : fxui::Density::stack, fxui::KnobSize::medium);
        int y = 0;
        const auto header = [&](juce::Component& item) {
            if (place) item.setBounds(0, y, width, headerHeight);
            y += headerHeight;
        };
        const auto row = [&](size_t first, int count, bool withSolo = false) {
            const int columns = juce::jlimit(1, count, width / cell.width);
            const int cellWidth = width / columns;
            const int rows = (count + columns - 1) / columns;
            int height = cell.height;
            for (int i = 0; i < count; ++i)
                height = juce::jmax(height, cell.height - 30 + knobs[first + size_t(i)]->captionHeightForWidth(cellWidth));
            const int rowHeight = height + (withSolo ? headerHeight : 0);
            if (place) for (int i = 0; i < count; ++i) {
                const int x = (i % columns) * cellWidth, top = y + (i / columns) * rowHeight;
                knobs[first + size_t(i)]->setBounds(x, top, cellWidth, height);
                if (withSolo) soloButtons[i].setBounds(x + fxui::gap / 2, top + height, cellWidth - fxui::gap, headerHeight);
            }
            y += rows * rowHeight + fxui::gap;
        };
        const int graphHeight = juce::jlimit(185, 265, width * 2 / 3);
        if (place) graph.setBounds(0, y, width, graphHeight);
        y += graphHeight + fxui::gap;
        header(harmonicLabel); row(0, 5, true);
        header(shapeLabel); row(5, 4);
        for (size_t band = 0; band < bandButtons.size(); ++band) {
            if (band == 0) {
                if (place) {
                    const int half = width / 2;
                    bandButtons[band].setBounds(0, y, half - fxui::gap, headerHeight);
                    pitchTracking.setBounds(half, y, width - half, headerHeight);
                }
                y += headerHeight;
            } else header(bandButtons[band]);
            row(size_t(HarmonicsParameter::band1Frequency) + 4 * band, 3);
            if (band == 0) row(size_t(HarmonicsParameter::pitchLow), 2);
        }
        return y;
    }
    static constexpr int inset = 6, headerHeight = 24;
    bool inspector = false, neon = false;
    Processor& owner;
    size_t slot;
    juce::TextButton match;
    juce::Label matchStatus;
    juce::String matchError;
    juce::Component content;
    PassiveViewport viewport;
    HarmonicsGraph graph;
    std::unique_ptr<ParameterKnob> mix;
    juce::Label harmonicLabel, shapeLabel;
    std::array<std::unique_ptr<ParameterKnob>, harmonicsParameterCount> knobs;
    std::array<modulationui::Button, 4> bandButtons;
    std::array<modulationui::Button, 5> soloButtons;
    modulationui::Button pitchTracking;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 4> bandLinks;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 5> soloLinks;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> pitchTrackingLink;
};
}
