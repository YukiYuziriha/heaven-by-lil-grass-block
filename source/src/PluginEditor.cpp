#include "VisualTheme.h"
#include "PluginEditor.h"

namespace vocalstack {
namespace {
using namespace juce;
constexpr auto sidechainParameterId = "sidechainBlend";
Colour rgb(uint32_t hex) { return Colour(0xff000000u | hex); }

Colour sidechainAccent(Theme theme) {
    const auto p = themePalette(theme);
    if (theme == Theme::neon) return rgb(0x63dfff);
    if (theme == Theme::meadow) return rgb(0xa4bfce);
    return theme == Theme::device ? p.secondary : p.accent;
}

bool hasUsableSidechainBlend(const Graph& graph) {
    const auto blend = std::find_if(graph.nodes.begin(), graph.nodes.end(), [](const auto& node) {
        return node.id == sidechainBlendNodeId && node.type == NodeType::sidechainBlend && node.enabled;
    });
    if (blend == graph.nodes.end()) return false;
    const auto source = std::find_if(graph.nodes.begin(), graph.nodes.end(), [](const auto& node) {
        return node.type == NodeType::sidechain;
    });
    const auto output = std::find_if(graph.nodes.begin(), graph.nodes.end(), [](const auto& node) {
        return node.type == NodeType::output;
    });
    if (source == graph.nodes.end() || output == graph.nodes.end()) return false;

    // Accept edited routes, but require an external donor and an Output path.
    const auto reaches = [&](uint32_t from, uint32_t to, int destinationPin) {
        std::vector<uint32_t> visited{from};
        for (size_t i = 0; i < visited.size(); ++i) {
            const auto next = visited[i];
            for (const auto& wire : graph.links) {
                if (wire.source != next) continue;
                if (wire.destination == to) {
                    if (destinationPin < 0 || wire.inputPin == destinationPin) return true;
                    continue;
                }
                if (std::find(visited.begin(), visited.end(), wire.destination) == visited.end())
                    visited.push_back(wire.destination);
            }
        }
        return false;
    };
    return reaches(source->id, blend->id, 1) && reaches(blend->id, output->id, -1);
}

using namespace editorLayout;
const std::array<Rectangle<int>, 4> controlPlates{{
    {18, 76, 104, 214}, {132, 76, 306, 214},
    {448, 76, 104, 214}, {562, 76, 104, 214}
}};
constexpr std::array<const char*, 4> controlCaptions{"", "GENERATED TAKES", "PITCH PRESERVED", "OUTPUT TRIM"};
constexpr int knobLabelWidth = 100, leadStackLabelPadding = 4;
constexpr int canvasInset = 18, sidechainLabelHeight = 24, fxOnlyRackY = 76;
constexpr int headerButtonY = 25, headerButtonHeight = 28;
constexpr int minWindowHeight = 560, maxWindowHeight = 2200, maxRoutingWidth = 2400;

int stackWindowHeight(const ValueTree& layout) {
    return jlimit(minWindowHeight, maxWindowHeight, int(layout.getProperty("stackEditorHeight",
        layout.getProperty("editorHeight", defaultWindowHeight))));
}
constexpr uint32_t night = 0x090d17, outline = 0x2b3a53;
constexpr uint32_t signPink = 0xff4ca0, signCyan = 0x64f5e3, signYellow = 0xf8de6b;

int fixedStackWidth(const Viewport& viewport) {
    return jmin(viewport.getWidth(), editorWidth) - viewport.getScrollBarThickness();
}

constexpr std::array<const char*, knobParameterIds.size()> knobNames{
    "Gain Rider", "Lead / Stack", "Human", "Width", "Formant", "Output"
};
constexpr std::array<const char*, knobParameterIds.size()> knobTips{
    "Set how strongly HEAVEN evens out phrases. The live dB readout shows the gain added or cut before the rack. 0% is off; this is not a limiter.",
    "Blend the processed lead with generated voices. Use Mix for the untouched input.",
    "How far the doubles vary in timing, pitch and tone",
    "How widely the generated takes are panned",
    "Make the voice tone deeper or brighter without changing the note. Double-click to reset.",
    "Turn the final output up or down. Double-click for 0 dB (no change)."
};
constexpr std::array<const char*, switchParameterIds.size()> switchNames{"RIDE", "DOUBLE", "FORMANT", "BYPASS"};

// The Routing owner supplies this small public bridge; never fall back to a
// processor-only write that would silently bypass the graph's Undo history.
template <typename Routing>
void connectMainBusUndo(MainBusFxRackPanel& rack, Routing& routing) {
    if constexpr (requires(const Graph& graph, String& error) { routing.commitExternalGraphEdit(graph, error); })
        rack.commitGraph = [&routing](const Graph& graph, String& error) {
            return routing.commitExternalGraphEdit(graph, error);
        };
}

void leaveKeyboardToHost(Component& component) {
    // Numeric entry owns keys only while its transient TextEditor is open.
    if (dynamic_cast<TextEditor*>(&component) != nullptr)
        return;
    component.setWantsKeyboardFocus(false);
    component.setMouseClickGrabsKeyboardFocus(false);
    for (int i = 0; i < component.getNumChildComponents(); ++i)
        leaveKeyboardToHost(*component.getChildComponent(i));
}

void text(const Component& source, Graphics& g, const String& value, Rectangle<int> box, Colour color,
          float size, bool bold = false, Justification align = Justification::centredLeft) {
    g.setFont(themeFont(source, size, bold ? Font::bold : Font::plain));
    g.setColour(color);
    g.drawText(value, box, align, false);
}

void drawControlCaption(const Component& source, Graphics& g, size_t index, Colour colour) {
    const auto& plate = controlPlates[index];
    const Rectangle<int> bounds{plate.getX() + 3, 267, plate.getWidth() - 6, 18};
    const String caption(controlCaptions[index]);
    g.setFont(typography::fit(themeFont(source, typography::caption), caption, bounds));
    g.setColour(colour);
    g.drawText(caption, bounds, Justification::centred, false);
}
}

void Editor::SettingsButton::paintButton(Graphics& g, bool hover, bool down) {
    const auto palette = themePalette(*this);
    if (hover || down) {
        g.setColour(palette.accent.withAlpha(down ? .24f : .12f));
        g.fillRect(getLocalBounds());
    }
    g.setColour(palette.accent);
    g.drawRect(getLocalBounds());
    const auto centre = getLocalBounds().toFloat().getCentre();
    juce::Path gear;
    gear.setUsingNonZeroWinding(false);
    constexpr int teeth = 8;
    for (int i = 0; i < teeth * 4; ++i) {
        const float angle = juce::MathConstants<float>::twoPi * float(i) / float(teeth * 4);
        const float radius = i % 4 < 2 ? 9.5f : 7.3f;
        const auto tip = centre.getPointOnCircumference(radius, angle);
        if (i == 0) gear.startNewSubPath(tip); else gear.lineTo(tip);
    }
    gear.closeSubPath();
    gear.addEllipse(centre.x - 3.2f, centre.y - 3.2f, 6.4f, 6.4f);
    g.fillPath(gear);
}

Editor::Editor(Processor& processor)
    : AudioProcessorEditor(processor),
#if JucePlugin_Enable_ARA
      AudioProcessorEditorARAExtension(&processor),
#endif
      owner(processor), presets(processor), globalMix(processor, "globalMix", "MIX", "%"), routingPanel(processor),
      advancedPanel(processor), mainBusFxRack(processor) {
    style.setTooltipThemeSource(*this);
    setLookAndFeel(&style);
    tips.setLookAndFeel(&style);
    getProperties().set(vocalstackAnimationTimeProperty, 0.0);
    addAndMakeVisible(stackViewport);
    stackViewport.setComponentID("stackViewport");
    versionLabel.setComponentID("pluginVersion");
    versionLabel.setText("v" JucePlugin_VersionString, dontSendNotification);
    versionLabel.setJustificationType(Justification::centred);
    versionLabel.setInterceptsMouseClicks(false, false);
    versionLabel.setTooltip("Version of the plugin binary loaded in this instance");
    layoutCanvas.addAndMakeVisible(versionLabel);
    latencyLabel.setComponentID("pluginLatency");
    latencyLabel.setJustificationType(Justification::centredRight);
    latencyLabel.setInterceptsMouseClicks(false, false);
    latencyLabel.setTooltip("Total latency currently reported to the host, including graph alignment. Pending changes apply on host reactivation.");
    addAndMakeVisible(latencyLabel);
    settings.setName("Settings");
    settings.setComponentID("editorSettings");
    settings.setTooltip("Settings");
    settings.onClick = [this] { showSettingsMenu(); };
    layoutCanvas.addAndMakeVisible(settings);
    detail::passiveControl(settings);
    layoutCanvas.setOpaque(true); // Every skin paints its full canvas background.
    stackViewport.setViewedComponent(&layoutCanvas, false);
    stackViewport.setScrollBarsShown(true, false);
    layoutCanvas.draw = [this](Graphics& g) { drawCanvas(g); };
    addAndMakeVisible(presets);
    presets.reserveStatusTrailingWidth(latencyLabelWidth);
    presets.onPatchLoaded = [this] {

        applyTheme();
        syncDrawer();
    };
    setResizable(true, true);

    layoutCanvas.addAndMakeVisible(motion);
    motion.setComponentID("decorativeMotion");
    motion.setName("Motion"); motion.setTitle("Motion");
    motion.setLookAndFeel(&motionStyle);
    motion.getProperties().set("vocalstackTexturedBar", true);
    motion.setSliderStyle(Slider::LinearHorizontal);
    motion.setRange(0, 100, .01);
    motion.setValue(owner.getMotionPercent(), dontSendNotification);
    motion.setTextBoxStyle(Slider::TextBoxAbove, false, 100, 25);
    motion.setDoubleClickReturnValue(true, Processor::defaultMotionPercent);
    motion.setScrollWheelEnabled(false);
    motion.textFromValueFunction = [](double v) { return String(v, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".") + "%"; };
    motion.valueFromTextFunction = [](const String& s) { return s.getDoubleValue(); };
    motion.updateText();
    motion.setTooltip("Decorative Motion only: 0% freeze, 3% original speed, 100% = 33.333x. Shift-drag for fine control. Does not slow audio telemetry.");
    motion.onValueChange = [this] {
        decorativeMotion.advance(Time::getMillisecondCounterHiRes() * .001, isShowing(), owner.getMotionPercent());
        owner.setMotionPercent(motion.getValue());
    };
    layoutCanvas.addAndMakeVisible(globalMix);
    globalMix.slider.getProperties().set("vocalstackSeparateBarValue", true);
    globalMix.setLinear(true);
    globalMix.slider.setTextBoxStyle(Slider::NoTextBox, false, 0, 0);
    globalMix.slider.setTooltip("Untouched input / complete processed output. Bypass preserves this setting");
    assignmentBanner.setComponentID("stackAssignmentBanner");
    assignmentBanner.setInterceptsMouseClicks(false, false);

    layoutCanvas.addChildComponent(assignmentBanner);
    endAssignment.setComponentID("stackAssignmentDone");
    endAssignment.setButtonText("Done");
    endAssignment.onClick = [this] { owner.endModulationAssignment(); };
    layoutCanvas.addChildComponent(endAssignment);
    // Host automation only; keep the passive slider behavior without binding modulation.
    sidechainBlend.setComponentID(sidechainParameterId);
    sidechainBlend.setScrollWheelEnabled(false);
    sidechainBlend.setName("Sidechain");
    sidechainBlend.setTitle("Sidechain");
    sidechainBlend.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
    sidechainBlend.setTextBoxStyle(Slider::TextBoxBelow, false, 96, 26);
    sidechainBlend.setDoubleClickReturnValue(true, 0.0);
    sidechainBlend.setTooltip("Blend the Lead branch with the host sidechain. 0% leaves the Lead unchanged.");
    sidechainBlendControls.addAndMakeVisible(sidechainBlend);
    sidechainLink = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(
        owner.parameters, sidechainParameterId, sidechainBlend);
    sidechainLabel.setComponentID("sidechainBlendLabel");
    sidechainLabel.setJustificationType(Justification::centred);
    sidechainLabel.setInterceptsMouseClicks(false, false);
    sidechainBlendControls.addAndMakeVisible(sidechainLabel);
    layoutCanvas.addAndMakeVisible(sidechainBlendControls);
    updateSidechainAppearance(false);

    for (size_t i = 0; i < knobs.size(); ++i) {
        auto& knob = knobs[i];
        auto& parent = i == 0 ? gainRiderControls : static_cast<Component&>(layoutCanvas);
        knob.bindModulation(owner, knobParameterIds[i]);
        knob.setName(knobNames[i]);
        knob.setTitle(knobNames[i]);
        knob.setTooltip(knobTips[i]);
        knob.setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
        knob.setTextBoxStyle(Slider::TextBoxBelow, false, 96, 26);
        knob.setScrollWheelEnabled(false);
        parent.addAndMakeVisible(knob);
        knobLinks[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(
            owner.parameters, knobParameterIds[i], knob);
        if (i == 1) configureCrossfadeDisplay(knob, true);
        if (const auto* parameter = owner.parameters.getParameter(knobParameterIds[i]))
            knob.setDoubleClickReturnValue(true, i == 4 || i == 5 ? 0.0
                : parameter->convertFrom0to1(parameter->getDefaultValue()));

        labels[i].setText(knobNames[i], dontSendNotification);
        labels[i].setJustificationType(Justification::centred);
        labels[i].setInterceptsMouseClicks(false, false);
        parent.addAndMakeVisible(labels[i]);
    }
    gainRiderReadout.setComponentID("gainRiderReadout");
    gainRiderReadout.setName("Gain Rider correction");
    gainRiderReadout.setJustificationType(Justification::centred);

    gainRiderReadout.setInterceptsMouseClicks(false, false);
    gainRiderControls.addAndMakeVisible(gainRiderReadout);
    for (size_t i = 0; i < switches.size(); ++i) {
        auto& button = switches[i];
        button.setModulationOwner(owner);
        button.setComponentID(switchParameterIds[i]);
        button.setName(switchNames[i]);
        button.setButtonText(switchNames[i]);
        button.setClickingTogglesState(true);
        button.setTooltip(i == 3 ? "Bypass the whole effect with latency compensation"
                                 : "Toggle this module on or off");
        auto& parent = i == 0 ? gainRiderControls : static_cast<Component&>(layoutCanvas);
        parent.addAndMakeVisible(button);
        switchLinks[i] = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(
            owner.parameters, switchParameterIds[i], button);
    }

    for (auto* button : {&reset, &copy, &paste})
        layoutCanvas.addAndMakeVisible(*button);
    layoutCanvas.addAndMakeVisible(theme);
    theme.setComponentID("skinSelector");
    theme.setTitle("Skin");
    theme.setTooltip("Choose the plugin skin");
    theme.setTextWhenNothingSelected("Skin");
    for (const auto& descriptor : themeDescriptors)
        theme.addItem(descriptor.name, int(descriptor.id) + 1);
    theme.onChange = [this] {
        const auto id = theme.getSelectedId();
        if (id > 0) owner.setSkin(id - 1);
        applyTheme();
    };
    reset.setButtonText("Reset");
    reset.setTooltip("Restore the default effect parameters");
    reset.onClick = [this] { owner.resetParameters(); };
    copy.setButtonText("Copy settings");
    copy.setTooltip("Copy this instance's settings as text");
    copy.onClick = [this] {
        SystemClipboard::copyTextToClipboard(owner.settingsText());
        copy.setButtonText("Copied");
        feedbackTicks = 48;
    };
    paste.setButtonText("Paste");
    paste.setTooltip("Load HEAVEN settings from the clipboard");
    paste.onClick = [this] {
        paste.setButtonText(owner.pasteSettings(SystemClipboard::getTextFromClipboard()) ? "Pasted" : "Invalid");
        feedbackTicks = 48;
    };
    stackTab.setButtonText("Stack");
    stackTab.setTooltip("Show the vocal stack controls");
    stackTab.onClick = [this] { openView(View::stack); };
    routingTab.setButtonText("Routing");
    routingTab.setTooltip("Show the audio graph and independent FX inspector");
    routingTab.onClick = [this] { openRouting(); };
    fxOnlyTab.setButtonText("FX Only");
    fxOnlyTab.setTooltip("Show only the main-bus FX rack without changing audio routing");
    fxOnlyTab.onClick = [this] { openView(View::fxOnly); };
    for (auto* button : {&stackTab, &routingTab, &fxOnlyTab}) layoutCanvas.addAndMakeVisible(*button);
    alignProto = SystemStats::getEnvironmentVariable("HEAVEN_ALIGN_PROTO", {}).trim().toUpperCase();
    const bool alignLive = alignProto.endsWith("LIVE"); // preview tool: real panel, empty session
    if (alignLive) alignProto = alignProto.dropLastCharacters(4);
    const bool alignPreview = alignProto.isNotEmpty() && !alignLive; // preview tool: fake data, no session
    if (alignProto.isEmpty()) alignProto = "D";
    {
        using L = AlignPanel::Layout;
        alignPanel = std::make_unique<AlignPanel>(alignProto == "B" ? L::stackStrip : alignProto == "C" ? L::routingStrip
                                                  : alignProto == "D" ? L::tabSide : L::tab,
                                                  alignPreview ? nullptr : &owner.alignSession(),
                                                  alignPreview ? ReferenceViewCallbacks{} : owner.referenceViewCallbacks());
        layoutCanvas.addChildComponent(*alignPanel);
        if (alignProto == "A" || alignProto == "D") {
            alignTab.setComponentID("alignViewTab");
            alignTab.setButtonText("Align");
            alignTab.setTooltip("Edit recorded voices and align them to a reference voice");
            alignTab.onClick = [this] { openView(View::align); focusArranger(); };
            layoutCanvas.addAndMakeVisible(alignTab);
        }
    }
    addChildComponent(routingPanel);

    layoutCanvas.addChildComponent(advancedPanel);
    gainRiderControls.setComponentID("gainRiderControls");
    advancedPanel.setLeadExtra(gainRiderControls);
    advancedPanel.onPreferredHeightChanged = [this] { if (view == View::stack) layoutStackRack(); };
    routingPanel.onRevealParameter = [this](const String& id) { revealParameter(id); };
    addChildComponent(revealBubble);

    connectMainBusUndo(mainBusFxRack, routingPanel);
    mainBusFxRack.onOpenRouting = [this](uint32_t crossover) {
        openRouting();
        if (crossover) routingPanel.focusEffect(crossover);
    };
    layoutCanvas.addAndMakeVisible(mainBusFxRack);
    mainBusFxRack.onPreferredHeightChanged = [this] { if (view != View::routing) layoutStackRack(); };
    mainBusFxRack.sync();
    layoutCanvas.addAndMakeVisible(meterPanel);
    meterPanel.setGainMatch(masterMatch);
    meterPanel.onReset = [this] { owner.requestMeterReset(); };
    meterPanel.setMeters(owner.getMeters());
    const auto savedView = owner.getRoutingLayout().getProperty("editorView").toString();
    addMouseListener(this, true);
    view = savedView == "align" ? View::align : savedView == "routing" ? View::routing : savedView == "fxOnly" ? View::fxOnly : View::stack;
    syncDrawer();
    applyTheme();
    restoreViewWindow();
    restoringWindow = false;
    if (view == View::routing) openRouting();
    bypassUiLink = std::make_unique<ParameterAttachment>(*owner.parameters.getParameter("bypass"),
        [this](float value) { updateBypassControls(value); }, nullptr);
    bypassUiLink->sendInitialUpdate();
    sidechainOnUiLink = std::make_unique<ParameterAttachment>(*owner.parameters.getParameter(sidechainParameterIds[0]),
        [this](float) { if (view == View::stack) syncSidechain(true); }, nullptr);
    timerCallback();
    startTimerHz(30);
}

Editor::~Editor() {
    removeMouseListener(this);
    stopTimer();
    motion.setLookAndFeel(nullptr);

    bypassUiLink.reset();
    sidechainOnUiLink.reset();
    rememberWindow();
    rememberView();
    tips.setLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
}

void Editor::openView(View next) {
    if (view == next) return;
    rememberWindow();
    if (view == View::align && hasKeyboardFocus(false)) giveAwayKeyboardFocus();
    if ((next == View::fxOnly || next == View::align) && owner.modulationAssignmentId() != 0) owner.endModulationAssignment();
    view = next;
    rememberView();
    stackViewport.setViewPosition(0, 0);
    restoreViewWindow();
    syncDrawer();
}

void Editor::openRouting() {
    openView(View::routing);
    if (!routingOpened) {
        routingOpened = true;
        routingPanel.fitIfUnpositioned();
    }
}

void Editor::showSettingsMenu() {
    const auto latency = owner.getLatencyReadout();
    juce::PopupMenu menu;
    menu.addSectionHeader("Pitch Engine");
    const auto mode = owner.getPitchEngineMode();
    menu.addItem(3, "Spectral", true, mode == PitchEngineMode::spectral);
    menu.addItem(4, "Low Latency", true, mode == PitchEngineMode::variableDelay);
    menu.addSeparator();
    menu.addSectionHeader("Settings");
    menu.addItem(1, "Show plugin latency at bottom right", true, latency.showPluginReadout);
    menu.addItem(2, "Show latency on nodes and FX", true, latency.showNodeReadouts);
    juce::Component::SafePointer<Editor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&settings), [safe](int id) {
        if (!safe || id < 1 || id > 4) return;
        if (id == 3 || id == 4) {
            safe->owner.setPitchEngineMode(id == 3 ? PitchEngineMode::spectral : PitchEngineMode::variableDelay);
            leaveKeyboardToHost(*safe);
            return;
        }
        auto layout = safe->owner.getRoutingLayout();
        const auto key = id == 1 ? Processor::showPluginLatencyOption : Processor::showNodeLatencyOption;
        layout.setProperty(key, !bool(layout.getProperty(key, true)), nullptr);
        safe->owner.setRoutingLayout(layout);
        safe->syncLatencyFooter(safe->owner.getLatencyReadout());
        safe->mainBusFxRack.sync();
        safe->routingPanel.repaint();
        leaveKeyboardToHost(*safe);
    });
}

void Editor::applyTheme() {
    const auto selectedTheme = themeFromInt(owner.getSkin());
    getProperties().set(vocalstackThemeProperty, int(selectedTheme));
    style.flash = selectedTheme == Theme::neon;
    const auto palette = themePalette(*this);
    auto& stackScrollBar = stackViewport.getVerticalScrollBar();
    const auto scrollAccent = selectedTheme == Theme::neon ? palette.secondary : palette.accent;
    stackScrollBar.setColour(ScrollBar::thumbColourId, palette.border.interpolatedWith(scrollAccent, .55f));
    stackScrollBar.setColour(ScrollBar::backgroundColourId, palette.inset);
    style.setColour(TooltipWindow::backgroundColourId, palette.inset);
    style.setColour(TooltipWindow::textColourId, palette.text);
    style.setColour(TooltipWindow::outlineColourId, palette.border);
    style.setColour(TextEditor::backgroundColourId, palette.inset);
    style.setColour(TextEditor::textColourId, palette.text);
    style.setColour(TextEditor::outlineColourId, palette.border);
    style.setColour(TextEditor::focusedOutlineColourId, palette.accent);
    presets.applyTheme();
    globalMix.setNeon(style.flash);
    motion.setColour(Slider::trackColourId, palette.secondary);
    motion.setColour(Slider::textBoxTextColourId, palette.text);
    motion.setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
    motion.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
    const bool usePalette = selectedTheme == Theme::spectral || selectedTheme == Theme::grass || selectedTheme == Theme::meadow;
    assignmentBanner.setFont(themeFont(*this, 12.f, Font::bold));
    assignmentBanner.setColour(Label::textColourId, usePalette ? palette.accent : rgb(0xb798ff));
    meterPanel.setNeon(style.flash);
    masterMatch.refreshTheme();
    advancedPanel.setNeon(style.flash);
    mainBusFxRack.setNeon(style.flash);
    routingPanel.setNeon(style.flash);
    versionLabel.setFont(themeFont(*this, 11.5f));
    versionLabel.setColour(Label::textColourId, palette.text);
    latencyLabel.setFont(themeFont(*this, 11.5f));
    latencyLabel.setColour(Label::textColourId, palette.text);
    const auto foreground = palette.text;
    const auto muted = palette.muted;
    theme.setColour(ComboBox::backgroundColourId, palette.panel);
    theme.setColour(ComboBox::textColourId, foreground);
    theme.setColour(ComboBox::outlineColourId, palette.border);
    theme.setColour(ComboBox::arrowColourId, palette.accent);
    theme.setSelectedId(int(selectedTheme) + 1, dontSendNotification);
    theme.sendLookAndFeelChange();
    for (auto& label : labels) {
        label.setColour(Label::textColourId, foreground);
        label.setFont(themeFont(*this, typography::control));
    }
    auto& leadStackLabel = labels[1];
    leadStackLabel.setBorderSize({0, leadStackLabelPadding, 0, leadStackLabelPadding});
    leadStackLabel.setFont(typography::fit(leadStackLabel.getFont(), leadStackLabel.getText(),
                        {0, 0, knobLabelWidth - 2 * leadStackLabelPadding, 24}));
    const auto themeKnob = [&](Slider& knob) {
        knob.setColour(Slider::trackColourId, palette.accent);
        knob.setColour(Slider::thumbColourId, palette.text);
        knob.setColour(Slider::textBoxTextColourId, muted);
        knob.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
        knob.setColour(Slider::textBoxBackgroundColourId, Colours::transparentBlack);
        knob.setColour(Slider::textBoxHighlightColourId, usePalette
                    ? palette.accent.withAlpha(0.3f) : rgb(style.flash ? 0x34496a : 0x4b5175));
        knob.repaint();
    };
    for (auto& knob : knobs) themeKnob(knob);
    themeKnob(sidechainBlend);
    updateSidechainAppearance(sidechainBlend.isEnabled());
    gainRiderReadout.setFont(themeFont(*this, 11.5f, Font::bold));
    updateGainRiderReadout(owner.getMeters().correctionDb);
    for (auto* button : {&reset, &copy, &paste, &stackTab, &routingTab, &fxOnlyTab, &alignTab}) {
        button->setColour(TextButton::textColourOffId, foreground);
        const bool nav = button == &stackTab || button == &routingTab || button == &fxOnlyTab || button == &alignTab;
        button->setColour(TextButton::textColourOnId, nav && usesRelayChrome(selectedTheme) ? foreground : rgb(0x17171c));
        button->repaint();
    }
    for (auto& button : switches) {
        button.setColour(TextButton::textColourOffId, muted);
        button.setColour(TextButton::textColourOnId, rgb(0x17171c));
        button.repaint();
    }
    resized();
    // Theme changes recreate slider text labels, so reapply their idle focus policy.
    leaveKeyboardToHost(*this);
    repaint();
}

void Editor::resized() {
    if (getWidth() <= 0 || getHeight() <= 0) return;
    const bool routing = view == View::routing;
    const bool fxOnly = view == View::fxOnly;
    // In FX Only pin the existing stack bottom padding rather than adding a second footer.
    const int contentHeight = jmax(1, getHeight() - (fxOnly ? (latencyLabel.isVisible() ? stackBottomPadding : 0) : presetFooterHeight));
    stackViewport.setBounds(0, 0, getWidth(), contentHeight);
    stackViewport.setScrollBarsShown(!routing, false, !routing);
    const int footerSpace = routing ? getWidth() : getWidth() - stackViewport.getScrollBarThickness();
    const int footerWidth = routing ? footerSpace : fixedStackWidth(stackViewport);
    presets.setBounds((footerSpace - footerWidth) / 2 + canvasInset, contentHeight + 4,
                      jmax(0, footerWidth - 2 * canvasInset), presetFooterHeight - 8);
    latencyLabel.setBounds(fxOnly
        ? getLocalBounds().removeFromBottom(stackBottomPadding).removeFromRight(latencyLabelWidth).translated(-canvasInset, 0)
        : presets.getBounds().withTrimmedTop(PresetBar::statusRowTop).removeFromRight(latencyLabelWidth).reduced(3, 0));
    layoutCanvas.setTransform(AffineTransform());
    if (routing) {
        layoutCanvas.setSize(getWidth(), contentHeight);
        stackViewport.setViewPosition(0, 0);
    } else {
        layoutStackRack();
    }
    const int sectionWidth = routing ? layoutCanvas.getWidth() : fixedStackWidth(stackViewport);
    const int left = (layoutCanvas.getWidth() - sectionWidth) / 2;
    const int right = left + sectionWidth - canvasInset;
    constexpr std::array<int, 6> centers{70, 183, 285, 387, 500, 614};
    for (size_t i = 1; i < knobs.size(); ++i) {
        labels[i].setBounds(left + centers[i] - knobLabelWidth / 2, 120, knobLabelWidth, 24);
        knobs[i].setBounds(left + centers[i] - 50, 148, 100, 116);
    }
    const auto& sidechainPlate = controlPlates.front();
    sidechainBlendControls.setBounds(sidechainPlate.translated(left, 0));
    sidechainLabel.setBounds(2, 120 - sidechainPlate.getY(), knobLabelWidth, sidechainLabelHeight);
    sidechainBlend.setBounds(2, 148 - sidechainPlate.getY(), 100, 116);
    switches[0].setBounds(10, 4, 80, 28);
    labels[0].setBounds(0, 37, 100, 24);
    knobs[0].setBounds(0, 65, 100, 116);
    gainRiderReadout.setBounds(0, 184, 100, 18);
    switches[1].setBounds(left + 242, 86, 86, 28);
    switches[2].setBounds(left + 456, 86, 88, 28);
    switches[3].setBounds(right - 85, headerButtonY, 85, headerButtonHeight);
    // The textured slider has an 8 px top lane, even without a value field.
    globalMix.setBounds(right - 185, headerButtonY - 8, 90, headerButtonHeight + 8);
    const bool alignTabs = alignProto == "A" || alignProto == "D";
    const bool relayShell = themeDescriptor(componentTheme(*this)).routingLayout == RoutingLayoutStyle::relay;
    theme.setBounds(alignTabs ? right - 326 : right - 332, headerButtonY, alignTabs ? 132 : 138, headerButtonHeight);
    versionLabel.setBounds(right - 332, 53, 138, 13);

    reset.setBounds(left + 24, 304, 72, 28);
    copy.setBounds(left + 106, 304, 116, 28);
    paste.setBounds(left + 232, 304, 72, 28);
    meterPanel.setBounds(jmax(left + 678, right - 244), 76, jmin(244, right - left - 678), 246);

    motion.setBounds(left + 228, 14, 88, 46);
    if (alignTabs) {
        auto views = juce::Rectangle<int>::leftTopRightBottom(motion.getRight() + 10, headerButtonY,
            theme.getX() - 12, headerButtonY + headerButtonHeight);
        constexpr int gap = 6;
        const auto placeView = [&](juce::TextButton& button, int width) {
            button.setBounds(views.removeFromLeft(width));
            views.removeFromLeft(gap);
        };
        if (relayShell) {
            placeView(routingTab, 64);
            placeView(stackTab, 52);
        } else {
            placeView(stackTab, 52);
            placeView(routingTab, 64);
        }
        placeView(fxOnlyTab, 62);
        alignTab.setBounds(views.removeFromLeft(54));
    } else {
        stackTab.setBounds(left + (relayShell ? 410 : 324), headerButtonY, 66, headerButtonHeight);
        routingTab.setBounds(left + (relayShell ? 324 : 396), headerButtonY, 80, headerButtonHeight);
        fxOnlyTab.setBounds(left + 482, headerButtonY, 76, headerButtonHeight);
    }
    const bool relayRouting = relayShell && routing;
    if (relayRouting) {
        int tabX = left + 27;
        for (auto* tab : {&routingTab, &stackTab, &fxOnlyTab, &alignTab}) {
            if (!tab->isVisible()) continue;
            tab->setTopLeftPosition(tabX, 58);
            tabX = tab->getRight() + 8;
        }
    }
    settings.setBounds(left + (relayRouting ? 356 : relayShell ? 186 : 35), relayRouting ? 56 : 22, 32, 32);
    const bool routingStrip = alignPanel && alignProto == "C" && routing;
    const int routingStart = relayRouting ? 119 : 100;
    const int routingTop = routingStrip ? routingStart + AlignPanel::stripHeight(AlignPanel::Layout::routingStrip) + 8 : routingStart;
    routingPanel.setBounds(18, routingTop, jmax(0, getWidth() - 36), jmax(0, contentHeight - routingTop - 18));
    if (alignPanel) {
        if (view == View::align) {
            const int shift = sectionWidth / 2 - 398;
            switches[1].setBounds(left + shift + 139, 86, 86, 28);
            switches[2].setBounds(left + shift + 456, 86, 88, 28);
            for (size_t i = 1; i < knobs.size(); ++i) {
                labels[i].setTopLeftPosition(labels[i].getX() + shift, labels[i].getY());
                knobs[i].setTopLeftPosition(knobs[i].getX() + shift, knobs[i].getY());
            }
        }
        else if (routingStrip) alignPanel->setBounds(18, routingStart, jmax(0, getWidth() - 36), AlignPanel::stripHeight(AlignPanel::Layout::routingStrip));
    }
    const int assignmentY = routing ? (relayRouting ? 88 : 70) : stackAssignmentY;
    const int assignmentDoneX = routing ? getWidth() - 98 : right - 74;
    const int assignmentLeft = left + 24;
    const int assignmentGap = routing ? 6 : 8;
    assignmentBanner.setBounds(assignmentLeft, assignmentY,
                               jmax(0, assignmentDoneX - assignmentLeft - assignmentGap), assignmentRowHeight);
    endAssignment.setBounds(assignmentDoneX, assignmentY, 74, assignmentRowHeight);
    if (!restoringWindow) rememberWindow();
}

void Editor::layoutStackRack() {
    const int canvasWidth = stackViewport.getWidth() - stackViewport.getScrollBarThickness();
    const int fixedWidth = fixedStackWidth(stackViewport) - 2 * canvasInset;
    if (fixedWidth <= 0) return;
    if (view == View::align && alignPanel) {
        const int width = canvasWidth - 2 * canvasInset;
        advancedPanel.setHeaderWidth(width);
        const int cardHeight = advancedPanel.preferredHeightForWidth(width);
        constexpr int y = 282;
        const int timelineHeight = jmax(620, stackViewport.getHeight() - y - cardHeight - 22);
        alignPanel->setBounds(canvasInset, y, width, timelineHeight);
        advancedPanel.setBounds(canvasInset, alignPanel->getBottom() + 10, width, cardHeight);
        layoutCanvas.setSize(canvasWidth, advancedPanel.getBottom() + 12);
        return;
    }
    int rackY = fxOnlyRackY;
    if (view == View::stack) {
        const int voiceWidth = canvasWidth - 2 * canvasInset;
        advancedPanel.setHeaderWidth(fixedWidth);
        int voicesY = stackPanelY;
        if (alignPanel && alignProto == "B") {
            const int h = AlignPanel::stripHeight(AlignPanel::Layout::stackStrip);
            alignPanel->setBounds(canvasInset, stackPanelY, voiceWidth, h);
            voicesY += h + 8;
        }
        advancedPanel.setBounds(canvasInset, voicesY, voiceWidth, advancedPanel.preferredHeightForWidth(voiceWidth));
        rackY = advancedPanel.getBottom() + 12;
    }
    const int rackHeight = mainBusFxRack.preferredHeightForWidth(fixedWidth);
    mainBusFxRack.setBounds((canvasWidth - fixedWidth) / 2, rackY, fixedWidth, rackHeight);
    const bool pinnedPadding = view == View::fxOnly && latencyLabel.isVisible();
    layoutCanvas.setSize(canvasWidth, mainBusFxRack.getBottom() + (pinnedPadding ? 0 : stackBottomPadding));
}

void Editor::syncDrawer() {
    const bool stack = view == View::stack;
    const bool routing = view == View::routing;
    const bool align = view == View::align;
    if (alignPanel) alignPanel->setVisible(align || (alignProto == "B" && stack) || (alignProto == "C" && routing));
    for (size_t i = 1; i < knobs.size(); ++i) {
        knobs[i].setVisible(stack || align);
        labels[i].setVisible(stack || align);
    }
    for (size_t i = 1; i < switches.size() - 1; ++i)
        switches[i].setVisible(stack || align);
    for (auto* button : {&reset, &copy, &paste}) button->setVisible(stack);
    presets.setVisible(view != View::fxOnly);
    alignTab.setToggleState(align, dontSendNotification);

    meterPanel.setVisible(stack);
    sidechainBlendControls.setVisible(stack);
    mainBusFxRack.setVisible(!routing && !align);
    advancedPanel.setArranger(align);
    advancedPanel.setVisible(stack || align);
    routingPanel.setVisible(routing);
    stackTab.setToggleState(stack, dontSendNotification);
    routingTab.setToggleState(routing, dontSendNotification);
    fxOnlyTab.setToggleState(view == View::fxOnly, dontSendNotification);
    if (view == View::fxOnly) {
        assignmentBanner.setVisible(false);
        endAssignment.setVisible(false);
    }
    if (stack) syncSidechain(true);
    if (!routing && !align) mainBusFxRack.sync();
    resized();
    if (stack) advancedPanel.sync();
    leaveKeyboardToHost(*this);
    repaint();
}

void Editor::updateBypassControls(float bypassValue) {
    const bool bypassed = bypassValue >= 0.5f;
    globalMix.setEnabled(!bypassed);
    globalMix.setAlpha(bypassed ? 0.35f : 1.0f);
}

void Editor::updateGainRiderReadout(float correctionDb) {
    const auto p = themePalette(*this);
    const bool unity = !std::isfinite(correctionDb) || std::abs(correctionDb) < 0.05f;
    const auto signedGain = unity ? String("0.0")
        : (correctionDb > 0.f ? "+" : "") + String(correctionDb, 1);
    gainRiderReadout.setText("Ride " + signedGain + " dB", dontSendNotification);
    gainRiderReadout.setColour(Label::textColourId, unity ? p.muted : p.text);
}

void Editor::syncSidechain(bool force) {
    if (owner.externalSidechainChannels() <= 0) {
        sidechainInsertionChecked = false;
        nextSidechainPollMs = 0.0;
        if (sidechainBlend.isEnabled()) updateSidechainAppearance(false);
        return;
    }

    // Keep bus changes responsive without copying the routing snapshot at meter rate.
    const double now = Time::getMillisecondCounterHiRes();
    if (!force && now < nextSidechainPollMs) return;
    nextSidechainPollMs = now + 100.0;
    bool available = false;
    if (!owner.routingRestartPending()) {
        const bool newlyEnabled = !sidechainInsertionChecked;
        sidechainInsertionChecked = true;
        auto graph = owner.getRoutingGraph();
        // Only offer automatic insertion on bus activation. Do not fight subsequent Routing edits.
        if (newlyEnabled && std::none_of(graph.nodes.begin(), graph.nodes.end(), [](const auto& node) {
                return node.id == sidechainBlendNodeId && node.type == NodeType::sidechainBlend;
            })) {
            String ignored;
            if (owner.ensureSidechainBlend(ignored)) graph = owner.getRoutingGraph();
        }
        const bool cardOn = owner.parameters.getRawParameterValue(sidechainParameterIds[0])->load() >= 0.5f;
        available = cardOn && hasUsableSidechainBlend(graph) && !owner.routingRestartPending();
    }
    if (available != sidechainBlend.isEnabled()) updateSidechainAppearance(available);
}

void Editor::updateSidechainAppearance(bool available) {
    const auto accent = sidechainAccent(componentTheme(*this));
    sidechainBlend.setEnabled(available);
    sidechainBlend.setAlpha(available ? 1.f : .55f);
    sidechainBlend.setColour(Slider::trackColourId, available ? accent : rgb(0x717171));
    sidechainBlend.setColour(Slider::textBoxTextColourId, available ? accent : rgb(0xa5a5a5));
    sidechainLabel.setEnabled(available);
    sidechainLabel.setText(available ? "Sidechain" : "Sidechain?", dontSendNotification);
    sidechainLabel.setFont(typography::fit(themeFont(*this, typography::control), sidechainLabel.getText(),
                                          {0, 0, controlPlates.front().getWidth() - 4, sidechainLabelHeight}));
    sidechainLabel.setColour(Label::textColourId, available ? accent : rgb(0xa5a5a5));
    sidechainBlendControls.repaint();
}

void Editor::visibilityChanged() {
    decorativeMotion.pause();
}

void Editor::syncLatencyFooter(const Processor::LatencyReadout& latency) {
    if (latencyLabel.isVisible() != latency.showPluginReadout) {
        latencyLabel.setVisible(latency.showPluginReadout);
        presets.reserveStatusTrailingWidth(latency.showPluginReadout ? latencyLabelWidth : 0);
        resized();
    }
    if (latency.showPluginReadout) latencyLabel.setText(latency.pluginText(), dontSendNotification);
}

void Editor::timerCallback() {
    syncLatencyFooter(owner.getLatencyReadout());
    if (isShowing()) {
        const double now = Time::getMillisecondCounterHiRes() * 0.001;
        decorativeMotion.advance(now, true, owner.getMotionPercent());
        motion.setValue(owner.getMotionPercent(), dontSendNotification);
        getProperties().set(vocalstackAnimationTimeProperty, decorativeMotion.seconds());
        // Sliders consume the fresh phase through their existing modulation
        // refresh. Repaint whole surfaces only for a new background frame.
        const double frame = std::floor(jlimit(0.0, 1.0e9, fluidAnimationSeconds(*this)) * 10.0);
        if (frame != lastBackgroundFrame) {
            lastBackgroundFrame = frame;
            style.setDecorativePhase(fluidAnimationSeconds(*this));
            // Popup and tooltip peers are outside this component subtree. Repaint
            // only peers sharing this editor's look-and-feel, on the same clock.
            auto& desktop = Desktop::getInstance();
            for (int i = 0; i < desktop.getNumComponents(); ++i) {
                auto* peer = desktop.getComponent(i);
                if (peer != this && &peer->getLookAndFeel() == &style) peer->repaint();
            }
            // The canvas paints its whole rectangle. Skip covered root material,
            // but retain root damage below short content in a tall viewport.
            auto exposed = RectangleList<int>(getLocalBounds());
            exposed.subtract(getLocalArea(&layoutCanvas, layoutCanvas.getLocalBounds()).getIntersection(stackViewport.getBounds()));
            for (const auto& rect : exposed) repaint(rect);
            // Voice/rack surrounds still rely on this decorative clock; excluding
            // their whole rectangles would freeze materials between value edits.
            if (layoutCanvas.isShowing()) layoutCanvas.repaint();
        }
    } else {
        decorativeMotion.pause();
    }
    if (view == View::stack || view == View::align) advancedPanel.sync();
    if (themeFromInt(owner.getSkin()) != componentTheme(*this))
        applyTheme();
    if (feedbackTicks > 0 && --feedbackTicks == 0) {
        copy.setButtonText("Copy settings");
        paste.setButtonText("Paste");
    }
    const auto meters = owner.getMeters();
    if (view == View::stack) {
        syncSidechain();
        meterPanel.setMeters(meters);
        updateGainRiderReadout(meters.correctionDb);
    }
    updateBypassControls(owner.parameters.getRawParameterValue("bypass")->load());
    const auto assigning = owner.modulationAssignmentId();
    const auto modulationState = owner.getModulationState();
    modulationui::refreshWithSelection(*this, owner, owner.getModulationSnapshot(), modulationState, assigning);
    const auto repaintSwitches = [](auto&& self, Component& component) -> void {
        if (dynamic_cast<modulationui::Button*>(&component)) component.repaint();
        for (auto* child : component.getChildren()) if (child->isVisible()) self(self, *child);
    };
    repaintSwitches(repaintSwitches, *this);
    const bool showAssignment = assigning != 0 && view != View::fxOnly && view != View::align;
    assignmentBanner.setVisible(showAssignment);
    endAssignment.setVisible(showAssignment);
    if (showAssignment) {
        String name = "Modulator " + String(assigning);
        for (const auto& mod : modulationState.modulators) if (mod.id == assigning)
            name = String(mod.type == ModulatorType::lfo ? "LFO " : "Random ") + String(assigning);
        assignmentBanner.setText("Assigning: " + name + "  /  drag a control to set depth", dontSendNotification);
    }
}

void Editor::revealParameter(const String& id) {
    const auto find = [&](auto&& self, Component& parent) -> Component* {
        if (parent.getComponentID() == id) return &parent;
        for (auto* child : parent.getChildren())
            if (auto* found = self(self, *child)) return found;
        return nullptr;
    };
    auto* target = find(find, layoutCanvas);
    if (target == nullptr) return;
    openView(View::stack);
    if (gainRiderControls.isParentOf(target)) advancedPanel.openLead();
    for (auto* part = target; part != nullptr && part != &layoutCanvas; part = part->getParentComponent())
        if (!part->isVisible()) return;
    const auto bounds = layoutCanvas.getLocalArea(target, target->getLocalBounds());
    const auto view = stackViewport.getViewArea();
    if (bounds.getY() < view.getY()) stackViewport.setViewPosition(0, bounds.getY());
    else if (bounds.getBottom() > view.getBottom())
        stackViewport.setViewPosition(0, bounds.getBottom() - view.getHeight() + 12);
    revealBubble.toFront(false);
    AttributedString text;
    text.append("Target: " + (target->getName().isNotEmpty() ? target->getName() : id),
                themeFont(*this, 12.f), Colours::white);
    revealBubble.showAt(target, text, 1600, true, false);
    leaveKeyboardToHost(revealBubble);
}

void Editor::rememberView() {
    auto layout = owner.getRoutingLayout();
    const String name = view == View::align ? "align" : view == View::routing ? "routing" : view == View::fxOnly ? "fxOnly" : "stack";
    if (layout.getProperty("editorView", "stack").toString() != name) {
        layout.setProperty("editorView", name, nullptr);
        owner.setRoutingLayout(layout);
    }
}

void Editor::restoreViewWindow() {
    const ScopedValueSetter<bool> restoring(restoringWindow, true);
    const auto layout = owner.getRoutingLayout();
    const int stackHeight = stackWindowHeight(layout);
    const bool routing = view == View::routing;
    const bool align = view == View::align;
    const int minHeight = routing ? stackHeight : align ? 740 : minWindowHeight;
    const int maxWidth = routing || align ? maxRoutingWidth : editorWidth;
    const int width = routing ? jlimit(editorWidth, maxWidth, int(layout.getProperty("routingEditorWidth",
        layout.getProperty("editorWidth", editorWidth)))) : align
        ? jlimit(editorWidth, maxWidth, int(layout.getProperty("alignEditorWidth", editorWidth))) : editorWidth;
    const int height = align ? jlimit(minHeight, maxWindowHeight, int(layout.getProperty("alignEditorHeight", 880)))
        : view == View::stack ? stackHeight : jlimit(minHeight, maxWindowHeight,
        int(routing ? layout.getProperty("routingEditorHeight", layout.getProperty("editorHeight", defaultWindowHeight))
                    : layout.getProperty("fxOnlyEditorHeight", layout.getProperty("editorHeight", minWindowHeight))));
    setResizeLimits(editorWidth, minHeight, maxWidth, maxWindowHeight);
    // AudioProcessorEditor recreates its resize grip when the limits change.
    for (auto* child : getChildren())
        if (auto* grip = dynamic_cast<ResizableCornerComponent*>(child))
            leaveKeyboardToHost(*grip);
    setSize(width, height);
    // A size clamped on entry (for example by Stack's height) isn't a user preference.
    lastWindowSize = {getWidth(), getHeight()};
}

void Editor::rememberWindow() {
    if (restoringWindow || getWidth() <= 0 || getHeight() <= 0) return;
    const Point<int> size{getWidth(), getHeight()};
    if (size == lastWindowSize) return;
    auto layout = owner.getRoutingLayout();
    bool changed = false;
    const auto save = [&](const Identifier& key, int value) {
        if (layout.hasProperty(key) && int(layout.getProperty(key)) == value) return;
        layout.setProperty(key, value, nullptr);
        changed = true;
    };
    if (view == View::routing && size.x != lastWindowSize.x)
        save("routingEditorWidth", jlimit(editorWidth, maxRoutingWidth, size.x));
    if (view == View::align && size.x != lastWindowSize.x)
        save("alignEditorWidth", jlimit(editorWidth, maxRoutingWidth, size.x));
    if (size.y != lastWindowSize.y) {
        const auto* key = view == View::stack ? "stackEditorHeight"
                         : view == View::routing ? "routingEditorHeight"
                         : view == View::align ? "alignEditorHeight" : "fxOnlyEditorHeight";
        save(key, jlimit(view == View::routing ? stackWindowHeight(layout) : view == View::align ? 740 : minWindowHeight,
                         maxWindowHeight, size.y));
    }
    lastWindowSize = size;
    if (changed) owner.setRoutingLayout(layout);
}

void Editor::focusArranger() {
    if (view != View::align || !isShowing()) return;
    setWantsKeyboardFocus(true);
    grabKeyboardFocus();
}

void Editor::mouseDown(const MouseEvent& e) {
    if (view != View::align) return;
    for (auto* c = e.originalComponent; c != nullptr; c = c->getParentComponent())
        if (dynamic_cast<TextEditor*>(c)) return;
    focusArranger();
}

bool Editor::keyPressed(const KeyPress& key) {
    if (key == KeyPress::escapeKey && owner.modulationAssignmentId() != 0) {
        owner.endModulationAssignment(); return true;
    }
    if (view == View::align && alignPanel && key.getKeyCode() != KeyPress::spaceKey
        && hasKeyboardFocus(false) && !Component::getCurrentlyModalComponent())
        return alignPanel->handleEditorKey(key);
    return false;
}

void Editor::paint(Graphics& g) {
    const auto skin = componentTheme(*this);
    const auto palette = themePalette(skin);
    if (usesRelayChrome(skin)) { g.fillAll(palette.background); return; }
    const auto tint = skin == Theme::grass ? palette.secondary : palette.accent;
    rootBackground.paint(g, getLocalBounds(), palette.background, tint, fluidAnimationSeconds(*this));
}

void Editor::drawCanvas(Graphics& g) {
    const auto skin = componentTheme(*this);
    const auto p = themePalette(skin);
    const bool grass = skin == Theme::grass;
    const double phase = fluidAnimationSeconds(*this);
    const bool relayShell = usesRelayChrome(skin);
    const bool relayRouting = relayShell && view == View::routing;
    if (relayShell)
        g.fillAll(p.background);
    else
        canvasBackground.paint(g, layoutCanvas.getLocalBounds(), p.background, grass ? p.secondary : p.accent, phase);
    const int headerWidth = view == View::routing ? layoutCanvas.getWidth() : fixedStackWidth(stackViewport);
    const Graphics::ScopedSaveState save(g);
    g.setOrigin((layoutCanvas.getWidth() - headerWidth) / 2, 0);
    const Rectangle<int> header{canvasInset, 14, headerWidth - 2 * canvasInset, relayRouting ? 74 : 50};
    if (relayShell) {
        paintRelaySurface(g, header.toFloat(), p.panel, p.border, 9.f);
        if (relayRouting) {
            g.setColour(p.border.withAlpha(.65f));
            g.drawHorizontalLine(57, float(header.getX() + 9), float(header.getRight() - 9));
            text(*this, g, "Relay", {154, 18, 64, 23}, p.accent, 13.f, true);
        }
    } else {
        headerBackground.paint(g, header, p.panel, p.accent, phase, .45f);
        g.setColour(p.border);
        g.drawRect(header);
        g.setColour(p.accent);
        g.fillRect(18, 14, 4, 50);
    }
    const int mastheadX = relayShell ? 31 : 78;
    text(*this, g, "HEAVEN", {mastheadX, 16, 142, 27}, p.text, 23.0f, true);
    text(*this, g, "by lil grass block", {mastheadX, 42, 142, 18}, relayShell ? p.muted : p.text, 12.0f);

    if (view == View::align) {
        g.addTransform(AffineTransform::translation(float(headerWidth / 2 - 398), 0.f));
        const std::array<Rectangle<int>, 3> plates{{{128, 76, 312, 198}, {448, 76, 104, 198}, {560, 76, 108, 198}}};
        for (size_t i = 0; i < plates.size(); ++i) {
            if (relayShell) paintRelaySurface(g, plates[i].toFloat(), p.panel, p.border);
            else {
                controlBackgrounds[i + 1].paint(g, plates[i], p.panel, p.accent, phase, 1.f, 24);
                g.setColour(p.border);
                g.drawRect(plates[i]);
                g.setColour(i == 1 ? p.secondary : p.accent);
                g.fillRect(plates[i].getX(), 76, plates[i].getWidth(), 2);
            }
        }
        text(*this, g, "FINAL GAIN", {570, 88, 88, 23}, p.accent, 12.f, true, Justification::centred);
        text(*this, g, "GENERATED VOICES", {237, 88, 192, 23}, p.muted, 12.f, true, Justification::centred);
        return;
    }
    if (view != View::stack) return;

    for (size_t i = 0; i < controlPlates.size(); ++i) {
        const auto& plate = controlPlates[i];
        const auto accent = i == 0 ? sidechainBlend.findColour(Slider::trackColourId)
                         : i == 2 ? p.secondary : p.accent;
        if (relayShell) paintRelaySurface(g, plate.toFloat(), p.panel, p.border);
        else {
            controlBackgrounds[i].paint(g, plate, p.panel, i == 0 ? accent : p.accent, phase, 1.f, 24);
            g.setColour(p.border);
            g.drawRect(plate);
            g.setColour(accent);
            g.fillRect(plate.getX(), plate.getY(), plate.getWidth(), 2);
        }
        if (i != 0) drawControlCaption(*this, g, i, p.muted);
    }
    text(*this, g, "FINAL GAIN", {570, 88, 88, 23}, p.accent, 12.0f, true, Justification::centred);
    g.setColour(p.border);
    for (const int x : {234, 336})
        g.drawVerticalLine(x, 121.0f, 260.0f);
    g.drawHorizontalLine(298, 18.0f, 666.0f);

    text(*this, g, "TRUE MIX", trueMixCaption, p.muted, 12.0f, true, Justification::centredRight);
}

void Editor::Style::drawRotarySlider(Graphics& g, int x, int y, int w, int h, float position,
                                    float start, float end, Slider& slider) {
    const auto area = Rectangle<float>(static_cast<float>(x), static_cast<float>(y),
                                       static_cast<float>(w), static_cast<float>(h));
    const float radius = std::min(area.getWidth(), area.getHeight()) * 0.41f;
    const float ringWidth = ParameterKnob::Style::rotaryRingWidth(radius + 2.56f);
    const float ringRadius = radius + 2.56f - ringWidth * .5f;
    const auto centre = area.getCentre();
    const float angle = start + position * (end - start);
    const auto name = slider.getName();
    const auto skin = componentTheme(slider);
    const auto p = themePalette(skin);
    const bool usePalette = skin == Theme::spectral || skin == Theme::grass || skin == Theme::meadow;
    const auto accent = slider.getComponentID() == sidechainParameterId ? slider.findColour(Slider::trackColourId)
        : usePalette ? (name == "Formant" ? p.secondary : p.accent)
        : rgb(!flash ? 0xf5a24b : name == "Formant" ? signCyan
             : slider.getComponentID() == "level" || name == "Output" ? signYellow : signPink);
    Path track, value;
    track.addCentredArc(centre.x, centre.y, ringRadius, ringRadius, 0.0f, start, end, true);
    g.setColour(p.border);
    g.strokePath(track, PathStrokeType(ringWidth, PathStrokeType::curved, PathStrokeType::butt));
    const float origin = name == "Formant" || name == "Output"
        ? start + static_cast<float>(slider.valueToProportionOfLength(0.0)) * (end - start) : start;
    if (std::abs(angle - origin) > 0.001f) {
        value.addCentredArc(centre.x, centre.y, ringRadius, ringRadius, 0.0f,
                            std::min(angle, origin), std::max(angle, origin), true);
        Path stroke;
        PathStrokeType(ringWidth, PathStrokeType::curved, PathStrokeType::butt).createStrokedPath(stroke, value);
        const Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(stroke);
        arcTexture.paint(g, stroke.getBounds().getSmallestIntegerContainer(), accent, p.accent,
                         fluidAnimationSeconds(slider), .45f);
    }
    if (name == "Formant" || name == "Output") {
        g.setColour(accent.withAlpha(0.8f));
        g.drawLine({centre.getPointOnCircumference(radius + 3.0f, origin),
                    centre.getPointOnCircumference(radius + 7.0f, origin)}, 1.2f);
    }
    const float inner = jmax(1.f, radius + 2.56f - ringWidth - 1.f);
    const auto face = Rectangle<float>(inner * 2, inner * 2).withCentre(centre);
    if (usePalette || flash)
        g.setColour(usePalette ? p.inset : rgb(night));
    else
        g.setGradientFill(ColourGradient(rgb(0x414641), centre.x, face.getY(),
                                         rgb(0x282b28), centre.x, face.getBottom(), false));
    g.fillEllipse(face);
    { Path clip; clip.addEllipse(face); Graphics::ScopedSaveState state(g);
      g.reduceClipRegion(clip); g.setOpacity(.18f);
      buttonBackground.paint(g, slider, face.toNearestInt(), usePalette || flash ? p.inset : rgb(0x343a34),
                             p.accent); }
    g.setColour(usePalette ? p.border : rgb(flash ? outline : 0x555b54));
    g.drawEllipse(face, 1.0f);
    g.setColour(accent);
    const auto a = centre.getPointOnCircumference(inner - 3.6f, angle);
    const auto b = centre.getPointOnCircumference(inner - 11.0f, angle);
    g.drawLine({a, b}, 2.6f);
    if (auto* modulation = dynamic_cast<ModulationSlider*>(&slider))
        modulation->drawModulation(g, centre, radius, start, end);
}

void Editor::Style::drawButtonBackground(Graphics& g, Button& button, const Colour&,
                                         bool hover, bool down) {
    const auto area = button.getLocalBounds().toFloat().reduced(0.7f);
    const bool lit = button.getToggleState();
    const auto name = button.getButtonText();
    const bool viewTab = name == "Routing" || name == "Stack" || name == "FX Only" || button.getComponentID() == "alignViewTab";
    const bool routingAction = name == "Open Routing" || viewTab;
    const auto selectedTheme = componentTheme(button);
    const bool grassTab = selectedTheme == Theme::grass && viewTab;
    const auto p = themePalette(button);
    const auto accent = name == "BYPASS" ? rgb(0xf58680)
        : grassTab ? rgb(0xa4bd7a)
        : selectedTheme == Theme::device ? rgb(0xe3a15e)
        : routingAction || name == "FORMANT" ? p.secondary : p.accent;
    auto fill = lit ? accent : grassTab ? rgb(0x5b5037)
        : routingAction ? accent.withAlpha(selectedTheme == Theme::device ? 0.18f : 0.12f)
        : selectedTheme == Theme::device ? rgb(0x333733) : p.panel;
    if (hover) fill = fill.brighter(0.12f);
    if (down) fill = fill.darker(0.12f);
    if (usesRelayChrome(selectedTheme)) {
        if (viewTab) {
            const auto background = lit ? p.panel.interpolatedWith(p.accent, .12f) : p.panel;
            g.setColour(hover ? background.brighter(.10f) : background);
            g.fillRoundedRectangle(area.reduced(1.f, 2.f), 4.f);
            if (lit) {
                g.setColour(p.accent);
                g.fillRoundedRectangle(area.getX() + 8, area.getBottom() - 2, area.getWidth() - 16, 2.f, 1.f);
            }
        } else {
            paintRelaySurface(g, area, fill, hover || lit ? accent : p.border, 5.f);
        }
        return;
    }
    // Keep lit/pressed/hover colours as the material base, with the existing
    // border and text painted afterwards, clipped to the square silhouette.
    {
        Graphics::ScopedSaveState state(g);
        Path clip;
        clip.addRectangle(area);
        g.reduceClipRegion(clip);
        buttonBackground.paint(g, button, button.getLocalBounds(), fill, p.accent);
    }
    const bool focused = button.hasKeyboardFocus(false);
    if (selectedTheme != Theme::device) {
        g.setColour(grassTab && !lit && !focused ? rgb(0x877c54)
            : lit || focused || routingAction || name.startsWith("SKIN") ? accent : p.border);
        g.drawRect(area, focused ? 2.0f : 1.0f);
    } else {
        g.setColour(lit || routingAction ? accent.brighter(0.13f) : rgb(0x515850));
        g.drawRect(area, focused ? 2.0f : 1.0f);
    }
}

juce::Font Editor::Style::getTextButtonFont(juce::TextButton& button, int) {
    const auto skin = componentTheme(button);
    return typography::fit(themeFont(skin, typography::control, Font::bold), button.getButtonText(),
                           button.getLocalBounds().reduced(4, 0));
}

} // namespace vocalstack
