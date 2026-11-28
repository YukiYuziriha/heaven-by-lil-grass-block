#pragma once

#include "PluginProcessor.h"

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
        relearn.setButtonText("Relearn");
        relearn.setTooltip("Measure a new trim from the next stretch of active audio.");
        relearn.onClick = [this] {
            if (slot < 0) owner.requestMasterGainMatchRelearn();
            else owner.requestFxVolumeMatchRelearn(size_t(slot));
            refresh();
        };
        status.setJustificationType(juce::Justification::centred);
        for (auto* child : {static_cast<juce::Component*>(&toggle), static_cast<juce::Component*>(&relearn), static_cast<juce::Component*>(&status)}) {
            child->setWantsKeyboardFocus(false);
            child->setMouseClickGrabsKeyboardFocus(false);
            addAndMakeVisible(*child);
        }
        link = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, id, toggle);
        refresh();
    }

    static constexpr int rowHeight = 26;

    void resized() override {
        auto area = getLocalBounds();
        toggle.setBounds(area.removeFromLeft(slot < 0 ? 94 : 114));
        relearn.setBounds(area.removeFromRight(68));
        status.setBounds(area);
    }

private:
    void visibilityChanged() override { updateTimer(); }
    void parentHierarchyChanged() override { updateTimer(); }
    void updateTimer() {
        if (isShowing()) { refresh(); startTimerHz(10); }
        else stopTimer();
    }
    void timerCallback() override {
        if (!isShowing()) { stopTimer(); return; }
        refresh();
    }
    void refresh() {
        const auto snapshot = slot < 0 ? owner.getMasterGainMatchSnapshot() : owner.getFxVolumeMatchSnapshot(size_t(slot));
        const auto db = juce::String(snapshot.trimDb > 0 ? "+" : "") + juce::String(snapshot.trimDb, 1) + " dB";
        const auto text = !toggle.getToggleState() ? juce::String("Off")
            : snapshot.status == VolumeMatchStatus::matched ? "Matched " + db : juce::String("Learning");
        status.setText(text, juce::dontSendNotification);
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
