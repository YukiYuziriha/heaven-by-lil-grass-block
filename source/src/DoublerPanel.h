#include "VisualTheme.h"
#pragma once

#include "PluginProcessor.h"
#include "VoiceMonitor.h"
#include "ParameterKnob.h"
#include "ModulationUI.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <optional>

namespace vocalstack {
namespace detail {
inline void passiveControl(juce::Component& component) {
    if (dynamic_cast<juce::TextEditor*>(&component) != nullptr) return;
    component.setWantsKeyboardFocus(false);
    component.setMouseClickGrabsKeyboardFocus(false);
    for (auto* child : component.getChildren()) passiveControl(*child);
}

// Signed tracks start at the actual zero value (gain is not symmetric).
using ParameterLookAndFeel = ParameterKnob::Style;

inline void styleSlider(juce::Slider& slider, bool neon) {
    const auto p = themePalette(slider, neon);
    const bool device = componentTheme(slider, neon) == Theme::device;
    slider.setColour(juce::Slider::textBoxTextColourId, p.text);
    slider.setColour(juce::Slider::textBoxBackgroundColourId, device ? juce::Colour(0xff20262d) : p.inset);
    slider.setColour(juce::Slider::textBoxOutlineColourId, device ? juce::Colour(0xff526071) : p.border);
    slider.setColour(juce::Slider::trackColourId, p.accent);
    slider.setColour(juce::Slider::thumbColourId, device ? p.text : p.secondary);
    passiveControl(slider);
}

class ParameterSlider final : public juce::Component {
public:
    ParameterSlider(Processor& owner, const juce::String& id, const juce::String& title, const char* unit) {
        label.setText(title, juce::dontSendNotification);
        label.setFont(juce::Font(pixelFontOptions(title == "PITCH" ? 13.0f : 11.5f,
                                                        title == "PITCH" ? juce::Font::bold : juce::Font::plain)));
        label.setMinimumHorizontalScale(1.f);
        label.setColour(juce::Label::textColourId, juce::Colour(0xffe4e9ee));
        label.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(label);
        slider.setLookAndFeel(&style);
        slider.bindModulation(owner, id);
        slider.setName(title);
        slider.setTitle(title);
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 88, 25);
        slider.setScrollWheelEnabled(false);
        addAndMakeVisible(slider);
        link = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(owner.parameters, id, slider);
        if (const auto* parameter = owner.parameters.getParameter(id))
            slider.setDoubleClickReturnValue(true, parameter->convertFrom0to1(parameter->getDefaultValue()));
        const auto suffix = juce::String(unit).isEmpty() ? juce::String() : juce::String(" ") + unit;
        const int decimals = juce::String(unit) == "%" ? 0 : 2;
        slider.textFromValueFunction = [suffix, decimals](double value) { return juce::String(value, decimals) + suffix; };
        slider.valueFromTextFunction = [](const juce::String& value) { return value.getDoubleValue(); };
        if (title == "Pan") {
            slider.textFromValueFunction = [](double v) {
                return std::abs(v) < 0.005 ? juce::String("C") : juce::String(std::abs(v) * 100, 0) + (v < 0 ? " L" : " R");
            };
            slider.valueFromTextFunction = [](const juce::String& value) {
                if (value.containsIgnoreCase("C")) return 0.0;
                const double v = value.getDoubleValue();
                if (value.containsIgnoreCase("L")) return -std::abs(v) / 100;
                if (value.containsIgnoreCase("R")) return std::abs(v) / 100;
                return v;
            };
        }
        slider.updateText();
        passiveControl(*this);
    }
    ~ParameterSlider() override { slider.setLookAndFeel(nullptr); }
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override {
        forwardPassiveWheel(*this, event, wheel);
    }
    void resized() override {
        auto area = getLocalBounds();
        label.setBounds(area.removeFromLeft(80));
        slider.setBounds(area);
    }
    void setNeon(bool neon) {
        label.setColour(juce::Label::textColourId, themePalette(*this, neon).text);
        styleSlider(slider, neon);
    }
    ModulationSlider slider;
private:
    ParameterLookAndFeel style;
    juce::Label label;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> link;
};
} // namespace detail

// Lead and Sidechain have dedicated parameter IDs; generated slots 0..7 keep theirs.
class VoiceControls final : public juce::Component {
    class SelectionClicks final : public juce::MouseListener {
    public:
        std::function<void()> onClick;
        void mouseDown(const juce::MouseEvent& e) override { if (e.mods.isLeftButtonDown() && onClick) onClick(); }
    } selectionClicks;
    public:
        enum class ControlMode { knobs, stackSliders };
        static constexpr int leadSlot = -1, sidechainSlot = -2;
        VoiceControls(Processor& owner, int index, ControlMode mode = ControlMode::knobs)
            : voiceSlot(index), controlMode(mode), pitch(owner, parameterId(index, 8), "PITCH", "st") {
            jassert(index >= sidechainSlot && index < 8);
            setComponentID(isSidechain() ? "sidechainCard" : index == leadSlot ? "leadCard" : "voice" + juce::String(index + 1) + "Card");
            enabled.setModulationOwner(owner);
            enabled.setComponentID(parameterId(index, 0));
            enabled.setButtonText(isSidechain() ? "Process" : "On");
            enabled.setName(isSidechain() ? "Process Sidechain" : index == leadSlot ? "Enable Lead" : "Enable voice " + juce::String(index + 1));
            enabled.setClickingTogglesState(true);
            enabled.setTooltip(isSidechain() ? "Bypass Sidechain processing without muting the input"
                                             : "Mute this voice without removing its card or settings");
            if (isStack()) {
                tabCell.setComponentID(getComponentID() + "TabCell");
                tab.setComponentID(getComponentID() + "Tab");
                tab.setButtonText(isSidechain() ? "Sidechain" : index == leadSlot ? "Lead" : "Voice " + juce::String(index + 1));
                tab.setTooltip("Expand all voice cards");
                tabCell.addAndMakeVisible(tab);
                tabCell.addAndMakeVisible(enabled);
                tab.onClick = [this] { if (onOpenStackCard) onOpenStackCard(); };
                enabled.onStateChange = [this] { updateEnableCaption(); };
                enabled.onClick = [&owner, index] {
                    // The attachment has already recorded this explicit edit.
                    if (index < 0 || owner.isVoiceReal(size_t(index))) return;
                    const auto settings = owner.settings();
                    if (!settings.voiceSettings[size_t(index)].present) owner.activateFakeVoice(size_t(index));
                    else if (!settings.advanced) owner.setAdvancedEnabled(true);
                };
            } else {
                addAndMakeVisible(enabled);
            }
            link = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, parameterId(index, 0), enabled);
            addAndMakeVisible(pitch);
            pitch.slider.setTooltip("Musical interval: -36 to +36 semitones; independent of Fine Detune. Fractional intervals supported");
            const std::array<const char*, 7> names{"Gain", "Pan", "Delay", "Fine", "Formant", "Depth", "Rate"};
            const std::array<const char*, 7> units{"dB", "", "ms", "ct", "st", "x", "Hz"};
            for (size_t f = 0; f < fields.size(); ++f) {
                fields[f] = std::make_unique<ParameterKnob>(owner, parameterId(index, f + 1), names[f], units[f]);
                addAndMakeVisible(*fields[f]);
            }
            pitch.setLinear(controlMode == ControlMode::stackSliders);
            pitch.useVoiceCaption();
            for (auto& field : fields) {
                field->setLinear(isStack());
                field->useVoiceCaption();
            }
            fields[1]->slider.setTooltip(isSidechain() ? "Sidechain pan: L / C / R" : "L / C / R; effective spread also includes main Width");
            fields[3]->slider.setTooltip("Fine Detune in cents, separate from musical Pitch");
            fields[4]->slider.setTooltip(isSidechain() ? "Independent Sidechain formant shift in semitones"
                : "Voice formant +/-24 st; adds to shared formant and remains active when shared Formant is off");
            fields[5]->slider.setTooltip("Motion depth: zero stops motion, not static offsets");
            if (index >= 2) {
                remove.setButtonText("Remove");
                remove.setTooltip("Remove this stable voice slot; surviving voices are not renumbered");
                remove.onClick = [&owner, index] { owner.removeVoice(size_t(index)); };
                addAndMakeVisible(remove);
            }
            selectionClicks.onClick = [this, &owner, index] {
                if (index >= 0 && !source.isMouseOver(true) && !owner.isVoiceReal(size_t(index)) && !owner.settings().advanced)
                    owner.setAdvancedEnabled(true);
                if (!isStack() && onSelect) onSelect();
            };
            if (index >= 0) {
                source.setComponentID("voiceSource" + juce::String(index + 1));
                source.setTooltip("Fake uses the input. Real plays only this voice's arranger clips, with silence in gaps.");
                source.onClick = [&owner, index] { owner.setVoiceReal(size_t(index), !owner.isVoiceReal(size_t(index))); };
                addAndMakeVisible(source);
                sourceLink = std::make_unique<juce::ParameterAttachment>(
                    *owner.parameters.getParameter(voiceRealModeParameterId(size_t(index))),
                    [this, &owner, index](float value) {
                        const bool real = value >= .5f;
                        source.setToggleState(real, juce::dontSendNotification);
                        source.setButtonText(real ? "Real" : "Fake");
                        remove.setVisible(index >= 2 && !real && !inArranger);
                        if (realBank == real) return;
                        realBank = real;
                        const auto id = [index, real](size_t field) {
                            return real ? voiceRealParameterId(size_t(index), field) : parameterId(index, field);
                        };
                        link.reset();
                        enabled.setComponentID(id(0));
                        link = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, id(0), enabled);
                        pitch.bindVoiceBank(owner, id(8));
                        for (size_t i = 0; i < fields.size(); ++i) fields[i]->bindVoiceBank(owner, id(i + 1));
                        repaint();
                    }, nullptr);
                sourceLink->sendInitialUpdate();
            }
            if (!isSidechain()) addMouseListener(&selectionClicks, true);
            detail::passiveControl(*this);
            detail::passiveControl(tabCell);
            if (isStack()) enabled.onStateChange();
        }
        ~VoiceControls() override { removeMouseListener(&selectionClicks); }
        void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override {
            forwardPassiveWheel(*this, event, wheel);
        }
        void resized() override {
            auto area = getLocalBounds().reduced(8);
            auto header = area.removeFromTop(25);
            if (isStack()) {
                if (enabled.getParentComponent() == this) {
                    auto switchArea = header.withTrimmedLeft(108);
                    enabled.setBounds(switchArea.removeFromLeft(44));
                }
                if (voiceSlot >= 2) remove.setBounds(getWidth() - 58, 35, 50, 18);
            } else {
                if (!compact) remove.setBounds(header.removeFromRight(64));
                else if (voiceSlot >= 2) remove.setBounds(getWidth() - 58, 35, 50, 18);
                header.removeFromLeft(compact ? 108 : 112);
                enabled.setBounds(header.removeFromLeft(isSidechain() ? 76 : 44));
            }
            if (voiceSlot >= 0) {
                if (isStack() || compact) source.setBounds(40, 8, 64, 25);
                else source.setBounds(170, 8, 66, 25);
            }
            area.removeFromTop(5);
            std::array<ParameterKnob*, 8> controls{&pitch, fields[3].get(), fields[4].get(), fields[0].get(),
                fields[1].get(), fields[2].get(), fields[5].get(), fields[6].get()};
            const int columns = isStack() ? 2 : compact ? (isSidechain() ? 3 : 2) : 4;
            if (isStack() || (compact && !isSidechain())) area.removeFromTop(14);
            if (stackExtra != nullptr) {
                auto extra = area.removeFromRight(104);
                stackExtra->setBounds(extra.withTrimmedLeft(4));
                area.removeFromRight(6);
            }
            const int width = area.getWidth() / columns;
            const int height = isStack() ? 54 : 104;
            for (size_t i = 0; i < controls.size(); ++i)
                controls[i]->setBounds(area.getX() + int(i % size_t(columns)) * width,
                    area.getY() + int(i / size_t(columns)) * height, width, height);
        }

        void paint(juce::Graphics& g) override {
            const auto p = themePalette(*this, neon);
            const auto selectedTheme = componentTheme(*this, neon);
            const bool device = selectedTheme == Theme::device;
            const auto colour = doublerInactive ? p.muted.withSaturation(0.f)
                : isSidechain() ? sidechainCardAccent(selectedTheme) : device
                ? (voiceSlot == leadSlot ? juce::Colour(0xfff8de6b) : VoiceMonitor::voiceColour(size_t(voiceSlot)))
                : (voiceSlot == leadSlot ? p.secondary : p.accent);
            const auto background = doublerInactive ? p.panel.withSaturation(0.f) : p.panel;
            cardMaterial.paint(g, getLocalBounds(), background, isSidechain() || doublerInactive ? colour : p.accent,
                               fluidAnimationSeconds(*this), .45f, 24);
            g.setColour(selected ? colour : device ? juce::Colour(0xff515850) : p.border);
            g.drawRect(getLocalBounds().toFloat().reduced(0.7f), selected ? 1.6f : 1.0f);
            g.setColour(colour.withAlpha(device || selected ? 0.12f : 0.05f));
            g.fillRect(5.0f, 5.0f, float(getWidth() - 10), 32.0f);
            g.setColour(colour);
            g.fillRect(12, 10, 22, 22);
            g.setFont(themeFont(selectedTheme, typography::control, juce::Font::bold));
            g.setColour(juce::Colour(0xff151b20));
            g.drawText(isSidechain() ? "SC" : juce::String(voiceSlot + 1), 12, 10, 22, 22, juce::Justification::centred);
            g.setColour(doublerInactive ? colour : p.text);
            const juce::Rectangle<int> titleBounds{42, 10, 72, 22};
            const auto heading = isSidechain() ? "SIDECHAIN" : voiceSlot == leadSlot ? "LEAD" : "VOICE";
            g.setFont(typography::fit(g.getCurrentFont(), heading, titleBounds));
            if (voiceSlot < 0 || (!isStack() && !compact)) g.drawText(heading, titleBounds, juce::Justification::centredLeft);
        }
        void setInArranger(bool active) {
            inArranger = active;
            remove.setVisible(!active && voiceSlot >= 2 && !realBank);
        }
        void setCompact(bool value) { compact = value; resized(); }
        void setSelected(bool value) {
            jassert(!isStack());
            selected = value;
            repaint();
        }
        void setDoublerInactive(bool inactive) {
            jassert(isStack() && voiceSlot >= 0);
            if (doublerInactive == inactive) return;
            doublerInactive = inactive;
            const float alpha = inactive ? .55f : 1.f;
            tab.setAlpha(alpha);
            updateTabColour();
            pitch.setAlpha(alpha);
            for (auto& field : fields) field->setAlpha(alpha);
            remove.setAlpha(alpha);
            repaint();
        }
        void setStackExtra(juce::Component& extra) {
            jassert(isStack());
            stackExtra = &extra;
            addAndMakeVisible(extra);
            resized();
        }
        juce::Component& stackTab() { return tabCell; }
        const juce::Component& stackTab() const { return tabCell; }
        void showStackCard(bool show) {
            auto& destination = show ? static_cast<juce::Component&>(*this) : tabCell;
            if (enabled.getParentComponent() != &destination) destination.addAndMakeVisible(enabled);
            updateEnableCaption();
        }
        void layoutStackTab(juce::Rectangle<int> bounds) {
            tabCell.setBounds(bounds);
            auto area = tabCell.getLocalBounds();
            const auto switchBounds = area.removeFromRight(44);
            if (enabled.getParentComponent() == &tabCell) enabled.setBounds(switchBounds);
            area.removeFromRight(1);
            tab.setBounds(area);
        }
        void setNeon(bool value) {
            neon = value;
            for (auto* button : std::array<juce::TextButton*, 3>{&enabled, &remove, &source}) {
                button->setColour(juce::TextButton::textColourOffId, themePalette(*this, neon).text);
                button->setColour(juce::TextButton::textColourOnId, juce::Colour(0xff17171c));
            }
            updateTabColour();
            const auto styleControl = [this](ParameterKnob& control) {
                control.setNeon(neon);
                if (isSidechain())
                    control.slider.setColour(juce::Slider::trackColourId, sidechainCardAccent(componentTheme(*this, neon)));
            };
            styleControl(pitch);
            for (auto& field : fields) styleControl(*field);
            repaint();
        }
        std::function<void()> onSelect, onOpenStackCard;
    private:
        void updateTabColour() {
            const auto p = themePalette(*this, neon);
            tab.setColour(juce::TextButton::textColourOffId, doublerInactive ? p.muted.withSaturation(0.f) : p.text);
        }
        void updateEnableCaption() {
            enabled.setButtonText(isSidechain() || enabled.getParentComponent() == &tabCell
                ? (enabled.getToggleState() ? "On" : "Off") : "On");
        }
        bool isSidechain() const { return voiceSlot == sidechainSlot; }
        bool isStack() const { return controlMode == ControlMode::stackSliders; }
        static const char* parameterId(int slot, size_t field) {
            if (slot == sidechainSlot) return sidechainParameterIds[field];
            if (slot == leadSlot) return leadParameterIds[field];
            return field == 8 ? voicePitchParameterId(size_t(slot)) : voiceParameterId(size_t(slot), field);
        }
        static juce::Colour sidechainCardAccent(Theme theme) {
            // Match the Stack Sidechain Mix accent in PluginEditor.cpp.
            const auto p = themePalette(theme);
            if (theme == Theme::neon) return juce::Colour(0xff63dfff);
            return theme == Theme::device ? p.secondary : p.accent;
        }
        FluidBackground cardMaterial;
        const int voiceSlot;
        const ControlMode controlMode;
        bool neon = false, selected = false, compact = false, doublerInactive = false;
        juce::Component* stackExtra = nullptr;
        juce::Component tabCell;
        modulationui::Button enabled;
        juce::TextButton remove, tab, source;
        bool realBank = false, inArranger = false;
        ParameterKnob pitch;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> link;
        std::array<std::unique_ptr<ParameterKnob>, 7> fields;
        std::unique_ptr<juce::ParameterAttachment> sourceLink;
};

namespace voiceLayout {
constexpr int actionsHeight = 26, monitorHeight = 100, tabHeight = 32;
constexpr int gap = 6, tabWidth = 108, sidechainTabWidth = 142;
constexpr int voiceCardWidth = 172, leadCardWidth = 282, cardGap = 8, bodyHeight = 278;
constexpr int headerHeight = actionsHeight + monitorHeight + 2 * gap;
constexpr int collapsedHeight = headerHeight + tabHeight;
}

class DoublerPanel final : public juce::Component {
public:
    explicit DoublerPanel(Processor& processor) : owner(processor),
        lead(processor, VoiceControls::leadSlot, VoiceControls::ControlMode::stackSliders),
        sidechain(processor, VoiceControls::sidechainSlot, VoiceControls::ControlMode::stackSliders) {
        setName("Advanced Doubler drawer");
        reset.setButtonText("Reset to Basic");
        reset.setTooltip("Restore two Basic-derived voices; unrelated modules stay unchanged");
        reset.onClick = [this] { owner.resetVoicesToBasic(); sync(); };
        add.setButtonText("+ Add voice");
        add.onClick = [this] {
            const auto before = owner.settings();
            if (!owner.addVoice()) return;
            sync();
            for (size_t i = 0; i < cards.size(); ++i)
                if (!before.voiceSettings[i].present) { open(int(i)); break; }
        };
        collapse.setButtonText("Expand Voices");
        collapse.setComponentID("collapseVoices");
        collapse.setTooltip("Show or hide all voice controls without changing any settings");
        collapse.onClick = [this] { setExpanded(!expanded); };
        for (auto* button : {&reset, &add, &collapse}) addAndMakeVisible(*button);
        addAndMakeVisible(monitor);
        viewport.setComponentID("voiceTabStrip");
        viewport.setViewedComponent(&row, false);
        tabs.setComponentID("voiceTabs");
        row.addAndMakeVisible(tabs);
        viewport.setScrollBarsShown(false, true);
        viewport.setScrollBarThickness(scrollbarMetrics::voiceStrip);
        viewport.setScrollOnDragEnabled(false);
        addAndMakeVisible(viewport);
        install(sidechain, VoiceControls::sidechainSlot);
        install(lead, VoiceControls::leadSlot);
        for (size_t v = 0; v < cards.size(); ++v) {
            cards[v] = std::make_unique<VoiceControls>(owner, int(v), VoiceControls::ControlMode::stackSliders);
            install(*cards[v], int(v));
        }
        sync();
        detail::passiveControl(*this);
    }
    ~DoublerPanel() override { viewport.setViewedComponent(nullptr, false); }

    void setArranger(bool active) {
        if (arranger == active) return;
        if (active) stackExpanded = expanded;
        arranger = active;
        for (auto* b : {&reset, &add, &collapse}) b->setVisible(!active);
        monitor.setVisible(!active);
        for (auto& card : cards) card->setInArranger(active);
        setExpanded(active || stackExpanded);
        sync();
        viewport.setViewPosition(0, 0);
        resized();
    }

    void sync() {
        const auto settings = owner.settings();
        const bool showSidechain = !arranger && owner.externalSidechainChannels() > 0;
        const bool sidechainChanged = sidechain.stackTab().isVisible() != showSidechain;
        const int previousViewX = viewport.getViewPositionX();
        const auto* revealedCard = sidechainChanged && revealedSlot ? forSlot(*revealedSlot) : nullptr;
        const bool keepReveal = revealedCard != nullptr && revealedCard->stackTab().isVisible()
            && viewport.getViewArea().contains(revealedCard->getBounds());
        bool changed = false;
        const auto showTab = [&](VoiceControls& card, bool visible) {
            changed |= card.stackTab().isVisible() != visible;
            card.stackTab().setVisible(visible);
        };
        showTab(sidechain, showSidechain);
        showTab(lead, !arranger);
        int count = 0;
        for (size_t i = 0; i < cards.size(); ++i) {
            const bool present = settings.voiceSettings[i].present || owner.isVoiceReal(i);
            showTab(*cards[i], arranger || present);
            cards[i]->setDoublerInactive(!settings.doubleOn && !owner.isVoiceReal(i));
            if (present) ++count;
        }
        add.setEnabled(count < int(cards.size()));
        if (changed) {
            if (revealedSlot && !forSlot(*revealedSlot)->stackTab().isVisible()) revealedSlot.reset();
            updateCardVisibility();
            layoutChanged();
            if (sidechainChanged) {
                using namespace voiceLayout;
                const int span = expanded ? voiceCardWidth + cardGap : sidechainTabWidth + gap;
                // Show the new leading card at the start unless it would displace the last reveal.
                int x = previousViewX == 0 ? 0 : previousViewX + (showSidechain ? span : -span);
                if (keepReveal && revealedCard->stackTab().isVisible()) {
                    const auto bounds = revealedCard->getBounds();
                    const int viewWidth = viewport.getViewWidth();
                    if (viewWidth >= bounds.getWidth())
                        x = juce::jlimit(bounds.getRight() - viewWidth, bounds.getX(), x);
                }
                viewport.setViewPosition(juce::jmax(0, x), 0);
            }
        }
        monitor.update(owner.getVoiceSnapshots(), owner.getLeadSnapshot());
    }

    void setNeon(bool neon) {
        for (auto* button : {&reset, &add, &collapse}) {
            button->setColour(juce::TextButton::textColourOffId, themePalette(*this, neon).text);
            button->setColour(juce::TextButton::textColourOnId, juce::Colour(0xff17171c));
        }
        const auto p = themePalette(*this, neon);
        viewport.getHorizontalScrollBar().setColour(juce::ScrollBar::thumbColourId, p.muted.withAlpha(.45f));
        viewport.getHorizontalScrollBar().setColour(juce::ScrollBar::backgroundColourId, p.inset);
        monitor.setNeon(neon);
        lead.setNeon(neon);
        sidechain.setNeon(neon);
        for (auto& card : cards) card->setNeon(neon);
    }

    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override {
        forwardPassiveWheel(*this, event, wheel);
    }

    std::function<void()> onPreferredHeightChanged;
    void setLeadExtra(juce::Component& extra) { lead.setStackExtra(extra); }
    void openLead() { open(VoiceControls::leadSlot); }
    void setHeaderWidth(int width) {
        if (headerWidth == width) return;
        headerWidth = width;
        resized();
    }
    int preferredHeightForWidth(int width) const {
        using namespace voiceLayout;
        const int rowHeight = expanded ? bodyHeight : tabHeight;
        const int viewportWidth = fixedSectionWidth(width);
        return (arranger ? 0 : headerHeight) + rowHeight + (rowWidth() > viewportWidth ? scrollbarMetrics::voiceStrip : 0);
    }
    void resized() override {
        using namespace voiceLayout;
        auto area = getLocalBounds();
        const int fixedWidth = fixedSectionWidth(area.getWidth());
        const int headerX = (area.getWidth() - fixedWidth) / 2;
        auto actions = area.removeFromTop(actionsHeight).withX(headerX).withWidth(fixedWidth);
        reset.setBounds(actions.removeFromRight(116));
        actions.removeFromRight(gap);
        add.setBounds(actions.removeFromRight(116));
        actions.removeFromRight(gap);
        collapse.setBounds(actions.removeFromRight(144));
        area.removeFromTop(gap);
        monitor.setBounds(area.removeFromTop(monitorHeight).withX(headerX).withWidth(fixedWidth));
        area.removeFromTop(gap);
        viewport.setBounds(arranger ? getLocalBounds() : area.withX(headerX).withWidth(fixedWidth));
        const int width = rowWidth();
        const int height = expanded ? bodyHeight : tabHeight;
        int x = 0;
        const auto place = [&](VoiceControls& card, int compactWidth, int expandedWidth) {
            if (!card.stackTab().isVisible()) return;
            if (expanded) {
                card.setBounds(x, 0, expandedWidth, height);
                card.resized();
                x += expandedWidth + cardGap;
            } else {
                card.layoutStackTab({x, 0, compactWidth, height});
                x += compactWidth + gap;
            }
        };
        place(sidechain, sidechainTabWidth, voiceCardWidth);
        place(lead, tabWidth, leadCardWidth);
        for (auto& card : cards) place(*card, tabWidth, voiceCardWidth);
        row.setSize(width, height);
        if (!expanded) tabs.setBounds(row.getLocalBounds());
    }
private:
    int fixedSectionWidth(int availableWidth) const {
        return headerWidth > 0 ? juce::jmin(headerWidth, availableWidth) : availableWidth;
    }
    VoiceControls* forSlot(int slot) {
        if (slot == VoiceControls::leadSlot) return &lead;
        if (slot == VoiceControls::sidechainSlot) return &sidechain;
        return slot >= 0 && slot < int(cards.size()) ? cards[size_t(slot)].get() : nullptr;
    }
    int regularTabCount() const {
        return 1 + int(std::count_if(cards.begin(), cards.end(), [](const auto& card) { return card->stackTab().isVisible(); }));
    }
    int rowWidth() const {
        using namespace voiceLayout;
        if (arranger) return int(cards.size()) * (voiceCardWidth + cardGap) - cardGap;
        const int count = regularTabCount();
        const bool hasSidechain = sidechain.stackTab().isVisible();
        if (expanded)
            return leadCardWidth + (count - 1 + int(hasSidechain)) * (voiceCardWidth + cardGap);
        return count * tabWidth + (count - 1) * gap + (hasSidechain ? sidechainTabWidth + gap : 0);
    }
    void install(VoiceControls& card, int slot) {
        row.addChildComponent(card);
        tabs.addAndMakeVisible(card.stackTab());
        card.onOpenStackCard = [this, slot] { open(slot); };
    }
    void open(int slot) {
        auto* card = forSlot(slot);
        if (card == nullptr || !card->stackTab().isVisible()) return;
        setExpanded(true);
        revealedSlot = slot;
        revealVoice(*card);
    }
    void updateCardVisibility() {
        tabs.setVisible(!expanded);
        const auto update = [&](VoiceControls& card) {
            card.showStackCard(expanded);
            card.setVisible(expanded && card.stackTab().isVisible());
        };
        update(sidechain);
        update(lead);
        for (auto& card : cards) update(*card);
    }
    void setExpanded(bool value) {
        if (expanded == value) return;
        expanded = value;
        revealedSlot.reset();
        collapse.setButtonText(expanded ? "Collapse Voices" : "Expand Voices");
        updateCardVisibility();
        layoutChanged();
        viewport.setViewPosition(0, 0);
    }
    void layoutChanged() {
        if (onPreferredHeightChanged) onPreferredHeightChanged();
        resized();
    }
    void revealVoice(VoiceControls& card) {
        const auto bounds = card.getBounds();
        const int x = viewport.getViewPositionX();
        const int viewWidth = viewport.getViewArea().getWidth();
        if (bounds.getX() < x) viewport.setViewPosition(bounds.getX(), 0);
        else if (bounds.getRight() > x + viewWidth) viewport.setViewPosition(bounds.getRight() - viewWidth, 0);
    }
    Processor& owner;
    std::optional<int> revealedSlot;
    int headerWidth = 0;
    bool expanded = false, arranger = false, stackExpanded = false;
    juce::TextButton reset, add, collapse;
    VoiceMonitor monitor{VoiceMonitor::Interaction::passive};
    juce::Component row, tabs;
    PassiveViewport viewport;
    VoiceControls lead, sidechain;
    std::array<std::unique_ptr<VoiceControls>, 8> cards;
};

class ChoralePanel final : public juce::Component {
public:
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override {
        forwardPassiveWheel(*this, event, wheel);
    }
    explicit ChoralePanel(Processor& owner)
        : mix(owner, "choraleMix", "Mix", "%"), motion(owner, "choraleMotion", "Motion", "%") {
        setName("Chorale section");
        enabled.setModulationOwner(owner);
        enabled.setComponentID("choraleOn");
        enabled.setButtonText("CHORALE");
        enabled.setClickingTogglesState(true);
        enabled.setTooltip("Enable the separate Chorale effect (off by default)");
        addAndMakeVisible(enabled);
        addAndMakeVisible(mix);
        addAndMakeVisible(motion);
        for (auto* control : {&mix, &motion}) control->setLinear(true);
        link = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, "choraleOn", enabled);
        detail::passiveControl(*this);
    }
    void resized() override {
        enabled.setBounds(12, 16, 112, 26);
        mix.setBounds(148, 2, 140, 60);
        motion.setBounds(312, 2, 140, 60);
    }
    void paint(juce::Graphics& g) override {
        const auto p = themePalette(*this, neon);
        const bool device = componentTheme(*this, neon) == Theme::device;
        cardMaterial.paint(g, getLocalBounds(), p.panel, p.accent, fluidAnimationSeconds(*this), .45f, 24);
        g.setColour(device ? juce::Colour(0xff515850) : p.border);
        g.drawRect(getLocalBounds().toFloat().reduced(0.5f), 1.0f);
    }
    void setNeon(bool value) {
        neon = value;
        enabled.setColour(juce::TextButton::textColourOffId, themePalette(*this, neon).text);
        enabled.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff17171c));
        mix.setNeon(neon);
        motion.setNeon(neon);
        repaint();
    }
private:
    FluidBackground cardMaterial;
    bool neon = false;
    modulationui::Button enabled;
    ParameterKnob mix, motion;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> link;
};
} // namespace vocalstack
