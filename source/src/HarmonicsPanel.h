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
        setLookAndFeel(&panelStyle);
        matchStatus.setJustificationType(juce::Justification::centredLeft);
        mix = std::make_unique<ParameterKnob>(owner, fxParameterId(slot, "Mix"), "Mix", "%");
        mix->setLinear(true);
        mix->slider.getProperties().set("vocalstackSharpPointers", true);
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
                button.setButtonText(solo ? "S" : tracking ? "Track fundamental" : juce::String(int(index + 1)));
                button.setClickingTogglesState(true);
                if (solo) content.addAndMakeVisible(button);
                else addAndMakeVisible(button);
                auto& link = tracking ? pitchTrackingLink : solo ? soloLinks[index] : bandLinks[index];
                link = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, id, button);
                if (tracking) button.setTooltip("Follow the fundamental within the graph's search range.");
                else if (solo) button.setTooltip(juce::String(d.name) + " solo");
                else {
                    button.setTooltip("Source " + juce::String(int(index + 1)) + " on / off");
                    button.onClick = [this, index] { graph.select(index); };
                }
                continue;
            }
            if (field > size_t(HarmonicsParameter::strength)) continue;
            const bool strength = field == size_t(HarmonicsParameter::strength);
            const juce::String name = field == size_t(HarmonicsParameter::h1) ? "H1" : d.name;
            auto knob = std::make_unique<ParameterKnob>(owner, id, name, strength ? "%" : d.unit);
            if (strength) {
                knob->slider.textFromValueFunction = [](double value) { return juce::String(value * 100, 0) + "%"; };
                knob->slider.valueFromTextFunction = [](const juce::String& value) { return value.getDoubleValue() / 100; };
            } else if (field <= size_t(HarmonicsParameter::h5)) {
                knob->slider.textFromValueFunction = [](double value) {
                    return value <= -96 ? juce::String("Mute") : juce::String(value, 1);
                };
                knob->slider.valueFromTextFunction = [](const juce::String& value) {
                    return value.equalsIgnoreCase("Mute") ? -96.0 : value.getDoubleValue();
                };
            } else if (field == size_t(HarmonicsParameter::dynamics) || field == size_t(HarmonicsParameter::spread)) {
                knob->slider.textFromValueFunction = [](double value) { return juce::String(value, 2); };
            }
            knob->useCompactFader(field <= size_t(HarmonicsParameter::h5));
            knob->slider.setTooltip(field <= size_t(HarmonicsParameter::h5) ? name + " level (dB)" : name);
            knob->slider.updateText();
            content.addAndMakeVisible(*knob);
            knobs[field] = std::move(knob);
        }
        content.addAndMakeVisible(graph);
        for (size_t i = 0; i < pages.size(); ++i) {
            auto& button = pages[i];
            button.setButtonText(std::array<const char*, 2>{"Levels", "Shaping"}[i]);
            button.setComponentID("harmonicsPage" + juce::String(int(i)));
            button.onClick = [this, i] { page = i; resized(); };
            content.addAndMakeVisible(button);
        }
        addAndMakeVisible(content);
        detail::passiveControl(*this);
        updateMatch();
        startTimerHz(12);
    }
    ~HarmonicsPanel() override { stopTimer(); setLookAndFeel(nullptr); }
    void setInspectorLayout(bool value) { inspector = value; resized(); }
    void setNeon(bool value) {
        neon = value;
        mix->setNeon(value);
        for (auto& knob : knobs) if (knob) knob->setNeon(value);
        for (size_t h = 2; h <= 5; ++h) {
            knobs[h - 1]->slider.setColour(juce::Slider::trackColourId, harmonicOrderColour(h));
            knobs[h - 1]->slider.setColour(juce::Slider::thumbColourId, harmonicOrderColour(h));
        }
        knobs[0]->slider.setColour(juce::Slider::trackColourId, themePalette(*this, neon).text);
        graph.setNeon(value);
        const auto p = themePalette(*this, neon);
        panelStyle.setPalette(p);
        for (auto& button : bandButtons) modulationui::styleButton(button, p);
        for (auto& button : soloButtons) modulationui::styleButton(button, p);
        modulationui::styleButton(pitchTracking, p);
        modulationui::styleButton(match, p);
        matchStatus.setFont(themeFont(componentTheme(*this, neon), fxui::controlFontSize));
        matchStatus.setColour(juce::Label::textColourId, p.secondary);
        for (auto& button : pages) modulationui::styleButton(button, p);
        repaint();
    }
    juce::Component* revealParameter(const juce::String& id) {
        if (mix->slider.getComponentID() == id) return &mix->slider;
        for (size_t field = 0; field < harmonicsParameterCount; ++field) {
            if (harmonicsParameterId(slot, field) != id) continue;
            if (field <= size_t(HarmonicsParameter::strength)) {
                page = field < 5 ? size_t(0) : size_t(1);
                resized(); return &knobs[field]->slider;
            }
            if (field >= size_t(HarmonicsParameter::soloH1) && field <= size_t(HarmonicsParameter::soloH5)) {
                page = 0; resized(); return &soloButtons[field - size_t(HarmonicsParameter::soloH1)];
            }
            if (field < size_t(HarmonicsParameter::pitchTracking)) {
                const size_t band = (field - size_t(HarmonicsParameter::band1On)) / 4;
                graph.select(band);
                if ((field - size_t(HarmonicsParameter::band1On)) % 4 == 0) return &bandButtons[band];
            }
            if (field == size_t(HarmonicsParameter::pitchTracking)) return &pitchTracking;
            return &graph;
        }
        return nullptr;
    }
    int preferredRackHeightForWidth(int width) {
        return width >= wideWidth ? 420 : 400;
    }
    void resized() override {
        auto area = getLocalBounds().reduced(inset);
        mix->setBounds(area.removeFromTop(fxui::mixHeight));
        area.removeFromTop(fxui::gap);
        const bool wide = getWidth() >= wideWidth;
        auto header = area.removeFromTop(headerHeight);
        match.setBounds(header.removeFromLeft(68));
        header.removeFromLeft(fxui::gap);
        auto sourceRow = wide ? header.removeFromRight(248) : area.removeFromTop(headerHeight);
        matchStatus.setBounds(header);
        const int trackingWidth = wide ? 148 : juce::jmin(148, sourceRow.getWidth() * 3 / 5);
        pitchTracking.setBounds(sourceRow.removeFromLeft(trackingWidth).reduced(1, 0));
        const int sourceWidth = juce::jmin(40, sourceRow.getWidth() / 4);
        for (auto& button : bandButtons) button.setBounds(sourceRow.removeFromLeft(sourceWidth).reduced(1, 0));
        area.removeFromTop(fxui::gap);
        content.setBounds(area);
        area = content.getLocalBounds();
        const int controlsHeight = juce::jmin(240, juce::jmax(130, area.getHeight() / 2));
        auto controls = area.removeFromBottom(juce::jmin(area.getHeight(), controlsHeight));
        area.removeFromBottom(fxui::gap);
        graph.setBounds(area);
        for (auto& button : pages) button.setVisible(!wide);
        if (!wide) {
            auto tabs = controls.removeFromTop(headerHeight);
            for (size_t i = 0; i < pages.size(); ++i) {
                pages[i].setBounds(tabs.removeFromLeft(tabs.getWidth() / int(pages.size() - i)).reduced(1, 0));
                pages[i].setToggleState(page == i, juce::dontSendNotification);
            }
        }
        const bool showLevels = wide || page == 0;
        const bool showShape = wide || page == 1;
        for (size_t i = 0; i < 9; ++i) knobs[i]->setVisible(i < 5 ? showLevels : showShape);
        for (auto& button : soloButtons) button.setVisible(showLevels);
        auto bank = controls.withSizeKeepingCentre(juce::jmin(controls.getWidth(), 700), controls.getHeight());
        auto levels = wide ? bank.removeFromLeft(bank.getWidth() * 55 / 100) : bank;
        if (wide) bank.removeFromLeft(12);
        const int cellWidth = juce::jmin(80, levels.getWidth() / 5);
        if (showLevels) {
            levels = levels.withSizeKeepingCentre(5 * cellWidth, levels.getHeight());
            for (size_t i = 0; i < 5; ++i) {
                auto cell = levels.removeFromLeft(cellWidth);
                auto solo = cell.removeFromBottom(20);
                soloButtons[i].setBounds(solo.withSizeKeepingCentre(juce::jmin(44, solo.getWidth() - 4), 20));
                knobs[i]->setBounds(cell);
            }
        }
        if (showShape) {
            for (size_t i = 0; i < 4; ++i)
                knobs[i + 5]->setBounds(bank.removeFromTop(bank.getHeight() / int(4 - i)).reduced(2, 0));
        }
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
        match.setTooltip(juce::String("40 ms phase Match.")
            + (matchError.isNotEmpty() ? " " + matchError : juce::String())
            + (status.isNotEmpty() ? " " + status : juce::String()));
    }
    static constexpr int inset = 6, headerHeight = 24;
    static constexpr int wideWidth = 500;
    size_t page = 0;
    bool inspector = false, neon = false;
    Processor& owner;
    size_t slot;
    modulationui::PanelStyle panelStyle;
    juce::TextButton match;
    juce::Label matchStatus;
    juce::String matchError;
    juce::Component content;
    HarmonicsGraph graph;
    std::unique_ptr<ParameterKnob> mix;
    std::array<juce::TextButton, 2> pages;
    std::array<std::unique_ptr<ParameterKnob>, harmonicsParameterCount> knobs;
    std::array<modulationui::Button, 4> bandButtons;
    std::array<modulationui::Button, 5> soloButtons;
    modulationui::Button pitchTracking;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 4> bandLinks;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 5> soloLinks;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> pitchTrackingLink;
};
}
