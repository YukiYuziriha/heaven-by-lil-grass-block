#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "VisualTheme.h"
#include "FluidBackground.h"
#include "MeterPanel.h"
#include "VolumeMatchControls.h"
#include "DoublerPanel.h"
#include "RoutingPanel.h"
#include "AlignPanel.h"
#include "MainBusFxRackPanel.h"
#include "PresetManager.h"

namespace vocalstack {

namespace editorLayout {
constexpr int editorWidth = 940, editorHeight = 610, baseDrawerHeight = 442;
constexpr int presetFooterHeight = PresetBar::preferredHeight + 8;
// Reserve only the growth beyond the original 12px voice scrollbar in the
// scrollable design; saved/default window dimensions must not grow with it.
constexpr int additionalVoiceScrollbarHeight = scrollbarMetrics::voiceStrip - 12;
// Reserve an assignment row below the main controls, even when not assigning.
constexpr int stackAssignmentY = 338, assignmentRowHeight = 26;
constexpr int stackPanelY = stackAssignmentY + assignmentRowHeight + 8;
inline const juce::Rectangle<int> trueMixCaption{542, 306, 124, 23};
constexpr int stackPanelHeight = voiceLayout::collapsedHeight;
constexpr int stackRackY = stackPanelY + stackPanelHeight + 12;
constexpr int stackBottomPadding = 12, latencyLabelWidth = 232;
constexpr int defaultWindowHeight = editorHeight + baseDrawerHeight + presetFooterHeight;
}

class Editor final : public juce::AudioProcessorEditor,
#if JucePlugin_Enable_ARA
                     public juce::AudioProcessorEditorARAExtension,
#endif
                     private juce::Timer {
public:
    explicit Editor(Processor&);
    ~Editor() override;
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    class Style final : public PixelLookAndFeel {
    public:
        bool flash = false;
        ButtonFluidBackground buttonBackground;
        FluidBackground arcTexture{FluidBackground::Material::control};
        juce::Label* createSliderTextBox(juce::Slider& slider) override {
            auto* label = createPassiveSliderTextBox(juce::LookAndFeel_V4::createSliderTextBox(slider));
            const auto font = themeFont(slider, 14.f);
            label->setFont(slider.getComponentID() == "double"
                ? typography::fit(font, "100% Stack", {0, 0, 86, 24}) : font);
            label->setMinimumHorizontalScale(1.f);
            return label;
        }
        void drawRotarySlider(juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
        void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
        juce::Font getTextButtonFont(juce::TextButton&, int) override;
    };

    void timerCallback() override;
    void visibilityChanged() override;
    void applyTheme();
    void showSettingsMenu();
    void syncLatencyFooter(const Processor::LatencyReadout&);
    void updateBypassControls(float bypassValue);
    void updateGainRiderReadout(float correctionDb);
    void syncSidechain(bool force = false);
    void updateSidechainAppearance(bool available);
    void syncDrawer();
    void layoutStackRack();
    enum class View { stack, routing, fxOnly, align };
    void openView(View);
    void openRouting();
    void drawCanvas(juce::Graphics&);
    void rememberView();
    void restoreViewWindow();
    void rememberWindow();
    void revealParameter(const juce::String&);
    bool keyPressed(const juce::KeyPress&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void focusArranger();

    Processor& owner;
    PresetBar presets;
    Style style;
    class LayoutCanvas final : public juce::Component {
    public:
        std::function<void(juce::Graphics&)> draw;
        void paint(juce::Graphics& g) override { if (draw) draw(g); }
    };
    LayoutCanvas layoutCanvas;
    FluidBackground rootBackground, canvasBackground, headerBackground, plateSurround;
    std::array<FluidBackground, 4> controlBackgrounds;
    DecorativeMotion decorativeMotion;
    ModulationSlider motion;
    ParameterKnob::Style motionStyle, outputStyle, leadMixStyle;

    double lastBackgroundFrame = -1.0;
    PassiveViewport stackViewport;

    bool restoringWindow = true;
    juce::Point<int> lastWindowSize;

    std::array<ModulationSlider, knobParameterIds.size()> knobs;
    ParameterKnob globalMix;
    ModulationSlider sidechainBlend;
    juce::Label assignmentBanner, sidechainLabel, gainRiderReadout, versionLabel, latencyLabel;
    juce::Component gainRiderControls, sidechainBlendControls;
    bool sidechainInsertionChecked = false;
    double nextSidechainPollMs = 0.0;
    juce::TextButton endAssignment;
    std::array<juce::Label, knobParameterIds.size()> labels;
    std::array<modulationui::Button, switchParameterIds.size()> switches;
    class SettingsButton final : public juce::TextButton {
        void paintButton(juce::Graphics&, bool hover, bool down) override;
    };
    SettingsButton settings;
    juce::ComboBox theme;
    juce::TextButton reset, copy, paste, stackTab, routingTab, fxOnlyTab, alignTab;
    // PROTOTYPE: HEAVEN_ALIGN_PROTO = A|B|C|D selects the Align placement (empty = off).
    juce::String alignProto;
    std::unique_ptr<AlignPanel> alignPanel;
    RoutingPanel routingPanel;
    View view = View::stack;
    bool routingOpened = false;
    DoublerPanel advancedPanel;
    MainBusFxRackPanel mainBusFxRack;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>, knobParameterIds.size()> knobLinks;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, switchParameterIds.size()> switchLinks;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sidechainLink;
    std::unique_ptr<juce::ParameterAttachment> bypassUiLink, sidechainOnUiLink;
    juce::TooltipWindow tips{this, 530};
    juce::BubbleMessageComponent revealBubble;
    MeterPanel meterPanel;
    VolumeMatchControls masterMatch{owner, -1};
    int feedbackTicks = 0;
};

} // namespace vocalstack
