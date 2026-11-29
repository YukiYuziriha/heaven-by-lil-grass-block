#pragma once

#include "PluginProcessor.h"
#include "VisualTheme.h"

namespace vocalstack {

class VolumeMatchControls final : public juce::Component, private juce::Timer {
public:
    // A negative slot denotes the final output trim, not an effect slot.
    VolumeMatchControls(Processor& processor, int fxSlot) : owner(processor), slot(fxSlot) {
        const auto* id = slot < 0 ? masterGainMatchParameterId : fxVolumeMatchParameterId(size_t(slot));
        setComponentID(juce::String(id) + "Controls");
        toggle.setComponentID(id);
        toggle.setButtonText(slot < 0 ? "Gain Match" : "Volume Match");
        toggle.setTooltip("Learn a fixed output trim for level-matched A/B; Off preserves the learned trim.");
        toggle.setClickingTogglesState(true);
        toggle.onClick = [this] { refresh(); };
        relearn.setComponentID(juce::String(id) + "Relearn");
        status.setComponentID(juce::String(id) + "Status");
        relearn.setButtonText("Relearn");
        relearn.setTooltip("Measure a new trim from the next stretch of active audio.");
        relearn.onClick = [this] {
            if (slot < 0) owner.requestMasterGainMatchRelearn();
            else owner.requestFxVolumeMatchRelearn(size_t(slot));
            refresh();
        };
        status.setJustificationType(juce::Justification::centred);
        if (slot < 0) status.setBorderSize({0, 3, 0, 3});
        for (auto* child : {static_cast<juce::Component*>(&toggle), static_cast<juce::Component*>(&relearn), static_cast<juce::Component*>(&status)}) {
            child->setWantsKeyboardFocus(false);
            child->setMouseClickGrabsKeyboardFocus(false);
            addAndMakeVisible(*child);
        }
        link = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, id, toggle);
        refresh();
    }

    static constexpr int rowHeight = 26;

    void refreshTheme() {
        const auto palette = themePalette(*this);
        for (auto* button : {&toggle, &relearn}) {
            button->setColour(juce::TextButton::buttonColourId, palette.panel);
            button->setColour(juce::TextButton::buttonOnColourId, palette.accent);
            button->setColour(juce::TextButton::textColourOffId, palette.text);
            button->setColour(juce::TextButton::textColourOnId, palette.accent.contrasting());
        }
        status.setColour(juce::Label::textColourId, palette.text);
        fitStatus();
    }

    void resized() override {
        auto area = getLocalBounds();
        if (slot < 0) {
            constexpr int gap = 4;
            const int contentWidth = juce::jmax(0, area.getWidth() - 2 * gap);
            toggle.setBounds(area.removeFromLeft(contentWidth * 34 / 100));
            relearn.setBounds(area.removeFromRight(contentWidth * 25 / 100));
            area.removeFromLeft(gap);
            area.removeFromRight(gap);
        } else {
            toggle.setBounds(area.removeFromLeft(114));
            relearn.setBounds(area.removeFromRight(68));
        }
        status.setBounds(area);
        fitStatus();
    }

private:
    void visibilityChanged() override { updatePolling(); }
    void parentHierarchyChanged() override { updatePolling(); }
    void updatePolling() {
        // A hidden ancestor does not notify this component on reappearance.
        // The Stack card explicitly hides inactive rows; keep visible rows armed.
        if (isVisible() && getParentComponent() != nullptr) { refresh(); startTimerHz(10); }
        else stopTimer();
    }
    void timerCallback() override { if (isShowing()) refresh(); }
    void fitStatus() {
        if (status.getWidth() <= 4 || status.getHeight() <= 0) return;
        status.setFont(typography::fit(themeFont(*this, typography::caption), status.getText(),
                                      status.getLocalBounds().reduced(3, 0)));
    }
    void refresh() {
        const auto snapshot = slot < 0 ? owner.getMasterGainMatchSnapshot() : owner.getFxVolumeMatchSnapshot(size_t(slot));
        const auto db = juce::String(snapshot.trimDb > 0 ? "+" : "") + juce::String(snapshot.trimDb, 1) + " dB";
        const auto text = !toggle.getToggleState() ? juce::String("Off")
            : snapshot.status == VolumeMatchStatus::matched ? "Matched " + db : juce::String("Learning");
        if (text != status.getText()) {
            status.setText(text, juce::dontSendNotification);
            fitStatus();
        }
        status.setTooltip(snapshot.status == VolumeMatchStatus::matched ? "Matched: " + db : text);
        relearn.setEnabled(toggle.getToggleState());
    }

    Processor& owner;
    const int slot;
    juce::TextButton toggle, relearn;
    juce::Label status;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> link;
};

} // namespace vocalstack
