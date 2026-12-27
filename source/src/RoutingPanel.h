#include <bitset>
#include "VisualTheme.h"
#pragma once

#include "VolumeMatchControls.h"

#include "ToneEffectPanel.h"
#include "CreativeEffectPanel.h"
#include "SpectralMorphVisual.h"
#include "HarmonicsPanel.h"
#include "UtilityEffectPanel.h"
#include "ModulationPanel.h"
#include "FluidBackground.h"
#include "WetPinConnections.h"
#include <map>
#include <limits>
#include <optional>

namespace vocalstack {

namespace routingCableStyle {
// Absolute screen-pixel widths: exactly twice the 2 / 3.5 px preview baseline.
constexpr float normal = 4.0f, selected = 7.0f, hit = 12.0f;
inline juce::PathStrokeType stroke(bool isSelected = false) {
    return {isSelected ? selected : normal, juce::PathStrokeType::mitered, juce::PathStrokeType::butt};
}
}

namespace workflowUiTests { inline void run(); }
namespace rackUndoIntegrationTests { inline void fullRackSlotReuse(); }

// Header-only presentation. The processor owns the accepted graph and publication.
class RoutingPanel final : public juce::Component, private juce::Timer {
    friend void workflowUiTests::run();
    friend void rackUndoIntegrationTests::fullRackSlotReuse();
    PixelLookAndFeel routingStyle;
    struct EditState {
        Graph graph;
        juce::ValueTree layout;
        std::array<std::array<float, 3>, 16> fxValues{};
        std::array<std::array<float, toneParametersPerSlot>, 15> toneValues{};
        std::array<float, spatialEqParameterCount> spatialEqValues{};
        std::array<float, spatialEqSlopeParameterCount> spatialEqSlopeValues{};
        std::array<float, spatialEqDynamicParameterCount> spatialEqDynamicValues{};
                std::array<std::array<float, 2>, 15> waveValues{};
                        std::array<float, 15> qualityValues{}, levelMatchValues{}, crossoverSlopeValues{};
        std::array<std::array<float, creativeParameterCount>, 15> creativeValues{};
        static_assert(utilityParameterCount <= 64);
        std::array<std::bitset<creativeParameterCount>, 15> creativeUndoMasks{};
        std::array<std::array<float, utilityParameterCount>, 15> utilityValues{};
        std::array<std::array<float, harmonicsParameterCount>, 15> harmonicsValues{};
        std::array<std::uint64_t, 15> utilityUndoMasks{};
        unsigned fxMixUndoMask = 0;
        unsigned fxOnUndoMask = 0;
        unsigned bandCountUndoMask = 0;
        bool parameterEdit = false;
        bool layoutOnly = false;
        std::vector<Assignment> modulationAssignments;
        uint64_t routingStateRevision = 0;
    };
    class Canvas final : public juce::Component {
    public:
        explicit Canvas(RoutingPanel& p) : panel(p) { detail::passiveControl(*this); }
        void paint(juce::Graphics& g) override { panel.paintCanvas(g); }
        void mouseMove(const juce::MouseEvent& e) override { panel.updateCanvasCursor(e.position); }
        void mouseExit(const juce::MouseEvent&) override {
            if (!panel.cardResize) setMouseCursor(juce::MouseCursor::NormalCursor);
        }
        void mouseDown(const juce::MouseEvent& e) override { panel.canvasDown(e); }
        void mouseDrag(const juce::MouseEvent& e) override { panel.canvasDrag(e); }
        void mouseUp(const juce::MouseEvent& e) override { panel.canvasUp(e); }
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
            if (!panel.cardResize && wheel.deltaY != 0.0f)
                panel.zoomAt(e.position, wheel.deltaY > 0 ? 1.12f : 1.0f / 1.12f);
        }
    private:
        RoutingPanel& panel;
    } canvas;
    // Only the body is a child component: the canvas retains the header, ports
    // and all world-space geometry, including when this card is virtualized out.
    class NodeCard final : public juce::Component {
    public:
        NodeCard(RoutingPanel& p, const RoutingNode& n) : panel(p), model(n) {
            const int slot = panel.fxSlot(n);
            if (isEffect(n.type) && slot >= 0) {
                enabled.setModulationOwner(panel.owner);
                enabled.setComponentID(fxParameterId(size_t(slot), "On"));
                enabled.setButtonText("FX enabled"); enabled.setClickingTogglesState(true);
                addAndMakeVisible(enabled);
                enabledLink = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(panel.owner.parameters, fxParameterId(size_t(slot), "On"), enabled);
            }
            if (n.type == NodeType::voice || n.type == NodeType::lead) {
                voice = std::make_unique<VoiceControls>(panel.owner, n.type == NodeType::lead ? -1 : n.voiceSlot);
                voice->onSelect = [this] { panel.selectVoice(model.type == NodeType::lead ? -1 : model.voiceSlot); };
                addAndMakeVisible(*voice);
            } else if (n.type == NodeType::chorale && slot >= 0) {
                addKnob(fxParameterId(size_t(slot), "Mix"), "Mix", "%");
                addKnob(fxParameterId(size_t(slot), "Motion"), "Motion", "%");
            } else if (slot > 0 && n.type == NodeType::harmonics) {
                harmonics = std::make_unique<HarmonicsPanel>(panel.owner, size_t(slot));
                harmonics->setInspectorLayout(true);
                addAndMakeVisible(*harmonics);
            } else if (slot > 0 && n.type == NodeType::spectralMorph) {
                spectral = std::make_unique<SpectralMorphPanel>(panel.owner, size_t(slot));
                spectral->onOpenRouting = [this] { panel.selectedNode = model.id; panel.rebuildInspector(); panel.canvas.repaint(); };
                addAndMakeVisible(*spectral);
            } else if (slot > 0 && isCreativeEffect(n.type)) {
                creative = std::make_unique<CreativeEffectPanel>(panel.owner, size_t(slot), creativeKind(n.type));
                creative->setInspectorLayout(true);
                panel.bindCardEdits(*creative, slot, false, editing); addAndMakeVisible(*creative);
            } else if (slot > 0 && isUtilityEffect(n.type)) {
                utility = std::make_unique<UtilityEffectPanel>(panel.owner, size_t(slot), utilityKind(n.type));
                if (n.type == NodeType::autoLevel) utility->setInspectorLayout(true);
                if (n.type == NodeType::gain) utility->useCompactRoutingGainLayout();
                if (n.type == NodeType::stereo) utility->bindMonoAuditionParameter(stereoMonoParameterId(size_t(slot)));
                panel.bindCardEdits(*utility, slot, true, editing); addAndMakeVisible(*utility);
            } else if (slot > 0 && isEffect(n.type)) {
                tone = std::make_unique<ToneEffectPanel>(panel.owner, size_t(slot), n.type); addAndMakeVisible(*tone);
            } else if (n.type == NodeType::sidechainBlend) {
                setInterceptsMouseClicks(false, true);
                addKnob("sidechainBlend", "Blend", "%");
                knobs.back()->useVoiceCaption();
                knobs.back()->slider.setTooltip("Lead / Sidechain: 0% Lead, 100% Sidechain. With no host sidechain, the Lead input passes through.");
                refresh(n);
            } else if (n.type == NodeType::output) {
                addKnob("outputGain", "Output trim", "dB");
            } else if (n.type == NodeType::mix) {
                const auto id = n.mainControls ? juce::String("double") : localMixParameterId(n.id);
                if (id.isNotEmpty()) addKnob(id, "Dry / Wet", "%");
                else {
                    addAndMakeVisible(localMix);
                    localMix.setSliderStyle(juce::Slider::LinearHorizontal);
                    localMix.setTextBoxStyle(juce::Slider::TextBoxRight, false, 62, 22);
                    localMix.setRange(0, 100, .1); localMix.setScrollWheelEnabled(false);
                    localMix.setValue(n.mix * 100, juce::dontSendNotification);
                    localMix.setTooltip("Graph-local Dry / Wet (%); not a host modulation target");
                    localMix.onDragStart = [this] { panel.remember(); panel.inspectorDragging = true; };
                    localMix.onDragEnd = [this] { panel.inspectorDragging = false; };
                    localMix.onValueChange = [this] {
                        if (!panel.inspectorDragging) panel.remember();
                        if (auto* current = panel.node(model.id)) { current->mix = float(localMix.getValue() / 100); panel.publish(); }
                    };
                }
            }
            detail::passiveControl(*this);
        }
        ~NodeCard() override {
            // Attachments and panel edit callbacks must still be alive here.
            // SliderParameterAttachment's destructor does not close a gesture.
            RoutingPanel::cancelControlGestures(*this);
            if (editing) {
                if (creative && creative->onEndEdit) creative->onEndEdit();
                if (utility && utility->onEndEdit) utility->onEndEdit();
            }
        }
       #if JUCE_WINDOWS
        void setRoutingDragPreview(bool enabled) {
            if (tone) tone->setRoutingDragPreview(enabled);
        }
       #endif
        void resized() override {
            auto body = getLocalBounds();
            if (enabled.getParentComponent()) { enabled.setBounds(body.removeFromTop(28).withWidth(150)); body.removeFromTop(4); }
            if (voice) voice->setBounds(body);
            if (tone) tone->setBounds(body);
            if (spectral) spectral->setBounds(body);
            if (harmonics) harmonics->setBounds(body);
            if (creative) creative->setBounds(body);
            if (utility) utility->setBounds(body);
            const int rowHeight = model.type == NodeType::sidechainBlend ? blendRowHeight : fxui::mixHeight;
            const int controlsHeight = int(knobs.size()) * rowHeight;
            if (controlsHeight > 0) {
                auto controls = body.withSizeKeepingCentre(body.getWidth(), controlsHeight);
                for (auto& knob : knobs) knob->setBounds(controls.removeFromTop(rowHeight));
            }
            localMix.setBounds(body.withSizeKeepingCentre(body.getWidth(), fxui::mixHeight));
        }
        void setNeon(bool neon) {
            if (voice) voice->setNeon(neon);
            if (tone) tone->setNeon(neon);
            if (spectral) spectral->setNeon(neon);
            if (harmonics) harmonics->setNeon(neon);
            if (creative) creative->setNeon(neon);
            if (utility) utility->setNeon(neon);
            for (auto& knob : knobs) knob->setNeon(neon);
            if (model.type == NodeType::sidechainBlend) {
                auto& slider = knobs.front()->slider;
                const auto colour = panel.sidechainColour();
                slider.setColour(juce::Slider::trackColourId, colour);
                slider.setColour(juce::Slider::thumbColourId, colour);
            }
            const auto p = themePalette(*this, neon);
            enabled.setColour(juce::TextButton::buttonColourId, p.inset);
            enabled.setColour(juce::TextButton::buttonOnColourId, p.accent);
            enabled.setColour(juce::TextButton::textColourOffId, p.text);
            enabled.setColour(juce::TextButton::textColourOnId, p.background);
            modulationui::styleRotary(localMix, neon);
        }
        juce::Component* reveal(const juce::String& id) {
            if (tone) tone->revealParameter(id);
            if (creative) creative->revealParameter(id);
            if (harmonics) return harmonics->revealParameter(id);
            return utility ? utility->revealParameter(id) : nullptr;
        }
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
            if (wheel.deltaY != 0) panel.zoomAt(e.getEventRelativeTo(&panel.canvas).position, wheel.deltaY > 0 ? 1.12f : 1 / 1.12f);
        }
        void refresh(const RoutingNode& n) {
            if (n.type == NodeType::voice) setAlpha(panel.doublesOn() || panel.owner.isVoiceReal(size_t(n.voiceSlot)) ? 1.f : inactiveVoiceAlpha);
            if (n.type == NodeType::sidechainBlend) {
                auto& knob = *knobs.front();
                const bool available = panel.sidechainAvailable();

                if (knob.isEnabled() != available) {
                    if (!available) RoutingPanel::cancelControlGestures(knob);
                    knob.setEnabled(available);
                    setNeon(panel.neon);
                }
            }
            if (localMix.getParentComponent() && !localMix.isMouseButtonDown(true))
                localMix.setValue(n.mix * 100, juce::dontSendNotification);
        }
        bool matches(const RoutingNode& n) const {
            return model.type == n.type && model.voiceSlot == n.voiceSlot
                && model.mainControls == n.mainControls;
        }
    private:
        void addKnob(const juce::String& id, const juce::String& label, const char* unit) {
            knobs.push_back(std::make_unique<ParameterKnob>(panel.owner, id, label, unit));
            knobs.back()->setLinear(true);
                        if (model.type == NodeType::mix) configureCrossfadeDisplay(knobs.back()->slider);
                        if (model.type == NodeType::mix && !model.mainControls)
                            knobs.back()->slider.setTooltip("Blend Dry and Wet inputs: 0% Dry, 100% Wet; 50% is half of each.");
            addAndMakeVisible(*knobs.back());
        }
        RoutingPanel& panel;
        RoutingNode model;
        bool editing = false;
        modulationui::Button enabled;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> enabledLink;
        std::unique_ptr<VoiceControls> voice;
        std::unique_ptr<ToneEffectPanel> tone;
        std::unique_ptr<SpectralMorphPanel> spectral;
        std::unique_ptr<HarmonicsPanel> harmonics;
        std::unique_ptr<CreativeEffectPanel> creative;
        std::unique_ptr<UtilityEffectPanel> utility;
        std::vector<std::unique_ptr<ParameterKnob>> knobs;
        juce::Slider localMix;
    };
    class InspectorDivider final : public juce::Component {
    public:
        explicit InspectorDivider(RoutingPanel& p) : panel(p) {
            setName("Resize node inspector");
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
            detail::passiveControl(*this);
        }
        void mouseDown(const juce::MouseEvent&) override {
            startWidth = panel.inspector.getWidth();
            panel.resizingInspector = true;
        }
        void mouseDrag(const juce::MouseEvent& e) override {
            const int width = panel.constrainedInspectorWidth(startWidth - e.getDistanceFromDragStartX());
            if (width == panel.inspector.getWidth()) return;
            panel.desiredInspectorWidth = juce::jlimit(320, 480, width);
            panel.resized();
            panel.repaint();
        }
        void mouseUp(const juce::MouseEvent&) override {
            panel.resizingInspector = false;
            panel.saveInspectorWidth();
        }
    private:
        RoutingPanel& panel;
        int startWidth = 320;
    };
    class ModulationDivider final : public juce::Component {
    public:
        explicit ModulationDivider(RoutingPanel& p) : panel(p) {
            setName("Resize modulation panel");
            setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
            detail::passiveControl(*this);
        }
        void mouseDown(const juce::MouseEvent&) override {
            startHeight = panel.modulationPanel.getHeight();
            panel.resizingModulation = true;
        }
        void mouseDrag(const juce::MouseEvent& e) override {
            const int height = panel.constrainedModulationHeight(startHeight - e.getDistanceFromDragStartY(), panel.canvas.getY());
            if (height == panel.modulationPanel.getHeight()) return;
            panel.desiredModulationHeight = juce::jlimit(160, 480, height);
            panel.resized();
            panel.repaint();
        }
        void mouseUp(const juce::MouseEvent&) override {
            panel.resizingModulation = false;
            panel.saveModulationHeight();
        }
    private:
        RoutingPanel& panel;
        int startHeight = ModulationPanel::preferredHeight;
    };
    class ModulatorTile final : public juce::TextButton {
    public:
        explicit ModulatorTile(const Modulator& m) : TextButton(modulatorName(m)), model(m) {}
        Modulator model;
        float phase = 0;
        std::vector<float> history, waveform;
        Modulator previewModel;
        bool previewValid = false;
        void refreshWaveform() {
            if (model.type == ModulatorType::random) return;
            if (previewValid && model.phase == previewModel.phase && model.depth == previewModel.depth
                && model.shape == previewModel.shape && model.waveform == previewModel.waveform
                && model.bipolar == previewModel.bipolar) return;
            previewModel = model; previewValid = true;
            // Use the audio evaluator, not a second approximation of its skew/polarity rules.
            auto evaluator = std::make_unique<ModulationBackend>();
            ModulationBackend::Plan plan;
            plan.modulatorCount = 1; plan.modulators[0] = model;
            plan.assignmentCount = 1; plan.assignments[0] = {0, 0, 1};
            plan.modulators[0].sync = false; plan.modulators[0].rateHz = 1;
            if (!evaluator->publish(plan)) return;
            evaluator->prepare(48000);
            std::array<float, ModulationBackend::maxTargets> contributions{};
            waveform.clear(); waveform.reserve(65);
            for (int i = 0; i <= 64; ++i) {
                evaluator->tick(contributions);
                waveform.push_back(contributions[0]);
                evaluator->advance(750);
            }
        }
        void paintButton(juce::Graphics& g, bool hovered, bool down) override {
            auto bounds = getLocalBounds().toFloat().reduced(1);
            const auto accent = findColour(juce::TextButton::buttonOnColourId);
            tileMaterial.paint(g, bounds.toNearestInt(),
                findColour(juce::TextButton::buttonColourId).brighter(hovered || down ? .15f : 0),
                accent, fluidAnimationSeconds(*this), .35f, 24);
            g.setColour(getToggleState() ? accent : accent.withAlpha(.25f));
            g.drawRect(bounds, getToggleState() ? 2.0f : 1.0f);
            g.setColour(findColour(juce::TextButton::textColourOffId));
            g.setFont(themeFont(*this, 12.0f));
            g.drawFittedText(getButtonText(), bounds.removeFromTop(17).toNearestInt(), juce::Justification::centred, 1, 1.f);
            const auto plot = bounds.reduced(3, 2);
            g.setColour(accent.withAlpha(.2f));
            g.drawHorizontalLine(int(plot.getCentreY()), plot.getX(), plot.getRight());
            juce::Path path;
            const bool random = model.type == ModulatorType::random;
            const auto& values = random ? history : waveform;
            const size_t count = values.size();
            for (size_t i = 0; i < count; ++i) {
                const float t = float(i) / float(juce::jmax(size_t(1), count - 1));
                const float value = values[i];
                const float x = plot.getX() + t * plot.getWidth();
                const float y = plot.getCentreY() - value * plot.getHeight() * .45f;
                if (i == 0) path.startNewSubPath(x, y); else path.lineTo(x, y);
            }
            g.setColour(accent); g.strokePath(path, juce::PathStrokeType(1.5f));
            if (!random) {
                g.setColour(accent.withAlpha(.6f));
                const float relativePhase = phase - model.phase;
                const float x = plot.getX() + (relativePhase - std::floor(relativePhase)) * plot.getWidth();
                g.drawLine(x, plot.getY(), x, plot.getBottom(), 1);
            }
        }
        FluidBackground tileMaterial{FluidBackground::Material::control};
    };
public:
    explicit RoutingPanel(Processor& processor) : canvas(*this), owner(processor), inspectorDivider(*this), modulationPanel(processor), modulationDivider(*this) {
        setLookAndFeel(&routingStyle);
        setName("Audio routing canvas and inspector");
        addAndMakeVisible(canvas);
        addAndMakeVisible(inspector);
        inspector.setComponentID("routingInspector");
        addAndMakeVisible(inspectorDivider);
        addChildComponent(deviceFilter);
        addChildComponent(deviceCatalog.list);
        deviceFilter.setComponentID("relayDeviceFilter");
        deviceFilter.setTitle("Find a routing device");
        deviceFilter.setTextToShowWhenEmpty("Find device", themePalette(*this).muted);
        deviceFilter.setPopupMenuEnabled(false);
        deviceFilter.onTextChange = [this] { refreshDeviceCatalog(); };
        deviceFilter.onEscapeKey = [this] { deviceFilter.setText({}); deviceFilter.giveAwayKeyboardFocus(); };
        deviceFilter.onReturnKey = [this] { deviceFilter.giveAwayKeyboardFocus(); };
        deviceCatalog.list.setComponentID("relayDeviceCatalog");
        deviceCatalog.list.setWantsKeyboardFocus(false);
        deviceCatalog.list.setMouseClickGrabsKeyboardFocus(false);
        deviceCatalog.list.setRowHeight(26);
        deviceCatalog.list.getViewport()->setScrollBarThickness(scrollbarMetrics::standard);
        addChildComponent(modulationPanel);
        addChildComponent(modulationDivider);
        addAndMakeVisible(modulationToggle);
        modulationToggle.setName("Toggle modulation editor");
        modulationToggle.onClick = [this] {
            rememberLayout();
            if (modulationVisible) cancelControlGestures(modulationPanel);
            modulationVisible = !modulationVisible;
            updateModulationPanel(); saveLayout(); updateButtons();
        };
        addAndMakeVisible(status);
                addAndMakeVisible(modulatorViewport); modulatorViewport.setViewedComponent(&modulatorStrip, false);
                modulatorViewport.setScrollBarThickness(scrollbarMetrics::standard);
                toneViewport.setScrollBarThickness(scrollbarMetrics::standard);
                modulatorViewport.setScrollBarsShown(true, false);
                addAndMakeVisible(addModulator); addModulator.setButtonText("+ Mod");
                addModulator.onClick = [this] { showModulatorMenu(); };
                addChildComponent(assignmentBanner);
                assignmentBanner.onClick = [this] { owner.endModulationAssignment(); refreshAssignmentBanner(); };
                modulationPanel.onDeleted = [this] {
                            selectedModulator = 0;
                            if (!modulationui::selectedModulator(owner)) modulationui::selectModulator(owner, 0);
                            rebuildModulatorStrip(); updateModulationPanel(); saveLayout();
                        };
                modulationPanel.onReveal = [this](const juce::String& id) { revealTarget(id); };
        inspectorTitle.setTooltip("Double-click a machine title to rename it. Stable voice/parameter identities do not change.");
        inspectorTitle.onTextChange = [this] {
            const auto* selected = node(selectedNode);
            if (!selected) return;
            const auto name = inspectorTitle.getText().trim().substring(0, 48);
            rememberLayout();
            if (name.isEmpty()) names.erase(selectedNode); else names[selectedNode] = name;
            inspectorTitle.setText(nodeLabel(*selected), juce::dontSendNotification);
            saveLayout(); updateButtons(); canvas.repaint();
        };
        for (auto* b : {&add, &undo, &redo, &remove, &bypass, &fit, &zoomOut, &zoomIn}) addAndMakeVisible(*b);
        for (auto* b : {&expandAll, &collapseAll, &inspectorToggle}) addAndMakeVisible(*b);
        expandAll.setButtonText("Expand all"); collapseAll.setButtonText("Collapse all");
        expandAll.onClick = [this] { setAllExpanded(true); };
        collapseAll.onClick = [this] { setAllExpanded(false); };
        inspectorToggle.onClick = [this] {
            rememberLayout(); inspectorVisible = !inspectorVisible;
            rebuildInspector(); resized(); saveLayout(); canvas.repaint();
        };
        add.setButtonText("+ Node"); undo.setButtonText("Undo"); redo.setButtonText("Redo");
        remove.setButtonText("Delete node"); bypass.setButtonText("Bypass FX");
        fit.setButtonText("Fit"); zoomOut.setButtonText("-"); zoomIn.setButtonText("+");
        add.onClick = [this] { showAddMenu(false); };
        undo.onClick = [this] { stepHistory(undoStates, redoStates); };
        redo.onClick = [this] { stepHistory(redoStates, undoStates); };

        remove.onClick = [this] { deleteSelection(); };
        disconnect.setButtonText("Disconnect");
        disconnect.setName("Disconnect selected audio connection");
        disconnect.onClick = [this] { disconnectSelection(); };
        bypass.onClick = [this] { toggleBypass(); };
        fit.onClick = [this] { fitGraph(); };
        zoomOut.onClick = [this] { zoomAt(canvas.getLocalBounds().getCentre().toFloat(), 1.0f / 1.2f); };
        zoomIn.onClick = [this] { zoomAt(canvas.getLocalBounds().getCentre().toFloat(), 1.2f); };
        canvas.setName("Routing node canvas");
        canvas.setComponentID("routingCanvas");
        add.setTooltip("Add an effect, mixer, splitter, sidechain blend, or missing source");
        remove.setTooltip("Delete the selected node, its cables, and any FX on its wet path. Output is retained.");
        bypass.setTooltip("Bypass the selected FX through its host parameter. Bypassed Multiband passes full-band audio on port 0 only.");
        graph = readCanvasGraph();
        loadLayout(owner.getRoutingLayout());
        ensurePositions();
        rebuildModulatorStrip();
        showStatus();
        rebuildInspector();
        lastSignature = signature(graph);
        lastPortSignature = portSignature();
        lastLayoutSignature = owner.getRoutingLayout().toXmlString();
        lastStateRevision = stateRevision();
        setNeon(owner.isFlash());
        detail::passiveControl(*this);
        refreshAssignmentBanner();
        // setSize invokes resized(); wait until the viewports and saved layout are ready.
        setSize(1280, 800);
        startTimerHz(15);
    }
    ~RoutingPanel() override {
        stopTimer(); nodeCards.clear();
        cancelControlGestures(inspector);
        if (inspectorDragging) {
            if (creativePanel && creativePanel->onEndEdit) creativePanel->onEndEdit();
            if (utilityPanel && utilityPanel->onEndEdit) utilityPanel->onEndEdit();
            inspectorDragging = false;
        }
        toneViewport.setViewedComponent(nullptr, false);
        modulatorViewport.setViewedComponent(nullptr, false); nodeValue.setLookAndFeel(nullptr);
        setLookAndFeel(nullptr);
    }
    // Rack topology edits share Routing's history, including lifecycle parameter snapshots.
    bool commitExternalGraphEdit(const Graph& candidate, juce::String& rejectionReason) {
        auto latest = readCanvasGraph();
        const auto next = signature(latest);
        const auto savedLayout = owner.getRoutingLayout();
        const auto layoutSignature = savedLayout.toXmlString();
        const auto revision = stateRevision();
        if (next != lastSignature || layoutSignature != lastLayoutSignature || revision != lastStateRevision) {
            lastStateRevision = revision;
            cancelCanvasGesture();
            // Hidden panels may not have observed a preset/host graph or layout change.
            undoStates.clear(); redoStates.clear(); selectedLink = -1;
            graph = std::move(latest);
            loadLayout(savedLayout); lastLayoutSignature = layoutSignature;
        } else graph = std::move(latest);
        lastSignature = next;
        lastPortSignature = portSignature();
        ensurePositions(); validateSelection();

        const auto validation = RoutingExecutor::validate(candidate);
        if (!validation) {
            error = juce::String(validation.message);
            rejectionReason = error;
            showStatus(); rebuildInspector(); syncNodeCards(); canvas.repaint();
            return false;
        }

        auto previousRedo = std::move(redoStates);
        remember();
        unsigned bandCountEdits = 0;
        for (const auto& n : candidate.nodes) if (n.type == NodeType::crossover)
            if (const auto* old = node(n.id); old && old->type == n.type && old->bandCount != n.bandCount)
                if (const auto slot = fxSlot(n); slot > 0) bandCountEdits |= 1u << slot;
        undoStates.back().bandCountUndoMask = bandCountEdits;
        graph = candidate;
        const bool accepted = publish(true, nullptr, bandCountEdits);
        if (!accepted) redoStates = std::move(previousRedo);
        validateSelection(); rebuildInspector(); updateButtons();
        rejectionReason = error;
        return accepted;
    }
    void visibilityChanged() override { if (!isShowing()) cancelCardResize(); syncNodeCards(); }
    void parentHierarchyChanged() override { if (!isShowing()) cancelCardResize(); syncNodeCards(); }
    // Call only after the embedded canvas has its final bounds.
    void fitIfUnpositioned() {
        const auto savedLayout = owner.getRoutingLayout();
        for (const auto& child : savedLayout)
            if (child.hasType("NODE")) return;
        fitGraph();
    }
    void setNeon(bool value) {
        neon = value;
        const auto theme = componentTheme(*this, neon);
        const auto palette = themePalette(theme);
        deviceFilter.setColour(juce::TextEditor::backgroundColourId, palette.inset);
        deviceFilter.setColour(juce::TextEditor::textColourId, palette.text);
        deviceFilter.setColour(juce::TextEditor::outlineColourId, palette.border);
        deviceFilter.setColour(juce::TextEditor::focusedOutlineColourId, palette.accent);
        deviceFilter.setFont(themeFont(theme, 12.0f));
        deviceFilter.setTextToShowWhenEmpty("Find device", palette.muted);
        deviceCatalog.list.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        deviceCatalog.list.repaint();
        if (volumeMatch) volumeMatch->refreshTheme();
        status.setFont(themeFont(theme, 12.0f));
        inspectorTitle.setFont(themeFont(theme, 14.0f, juce::Font::bold));
        inspectorInfo.setFont(themeFont(theme, (tonePanel || spectralPanel || harmonicsPanel || creativePanel || utilityPanel) ? 11.0f : 12.0f));
        const auto* selected = node(selectedNode);
        if (!selected && selectedLink < 0 && inspectorVisible) {
            const bool relay = usesRelayChrome(theme);
            inspectorTitle.setText(relay ? "No node selected" : "ROUTING INSPECTOR", juce::dontSendNotification);
            inspectorInfo.setText(relay ? "Select a node or cable to edit it." : routingInspectorHelp(), juce::dontSendNotification);
            inspectorInfo.setTooltip(relay ? routingInspectorHelp() : juce::String{});
        } else {
            inspectorInfo.setTooltip({});
        }
        inspectorTitle.setColour(juce::Label::textColourId,
            selected && selected->type == NodeType::sidechain ? sidechainColour() : palette.text);
        inspectorInfo.setColour(juce::Label::textColourId, palette.muted);
        status.setColour(juce::Label::textColourId, error.isEmpty() ? palette.secondary : palette.accent);
        for (auto* b : std::initializer_list<juce::TextButton*>{&fxOn, &disconnect, &addModulator, &assignmentBanner, &modulationToggle}) {
            b->setColour(juce::TextButton::buttonColourId, palette.panel);
            b->setColour(juce::TextButton::buttonOnColourId, palette.accent);
            b->setColour(juce::TextButton::textColourOffId, palette.text);
            b->setColour(juce::TextButton::textColourOnId, palette.background);
        }
        for (auto& button : modulatorButtons) {
            button->setColour(juce::TextButton::buttonColourId, palette.panel);
            button->setColour(juce::TextButton::buttonOnColourId, palette.accent);
            button->setColour(juce::TextButton::textColourOffId, palette.text);
            button->setColour(juce::TextButton::textColourOnId, palette.background);
        }
        for (auto& field : fields) field->setNeon(neon);
        if (tonePanel) tonePanel->setNeon(neon);
        if (spectralPanel) spectralPanel->setNeon(neon);
        if (harmonicsPanel) harmonicsPanel->setNeon(neon);
        if (creativePanel) creativePanel->setNeon(neon);
        if (utilityPanel) utilityPanel->setNeon(neon);
                if (voiceControls) voiceControls->setNeon(neon);
                if (mixControl) mixControl->setNeon(neon);
                modulationPanel.setNeon(neon);
        modulationui::styleRotary(nodeValue, neon);
        for (auto& entry : nodeCards) entry.second->setNeon(neon);
        if (getWidth() > 0) resized();
        repaint(); canvas.repaint();
    }
    void paint(juce::Graphics& g) override {
        const auto theme = componentTheme(*this, neon);
        const auto palette = themePalette(theme);
        const bool grass = theme == Theme::grass;
        const auto time = fluidAnimationSeconds(*this);
        if (usesRelayLayout())
            paintRelayChrome(g, palette);
        else
            background.paint(g, getLocalBounds(), palette.background, grass ? palette.secondary : palette.accent, time);
        if (grass && inspectorVisible && !inspector.getBounds().isEmpty())
            inspectorBackground.paint(g, inspector.getBounds(), palette.panel, palette.accent, time, .65f);
        g.setColour(palette.border);
        if (inspectorVisible) g.drawVerticalLine(inspectorDivider.getBounds().getCentreX(),
                                                 float(inspectorDivider.getY() + 2), float(inspector.getBottom()));
        if (modulationDivider.isVisible())
            g.drawHorizontalLine(modulationDivider.getBounds().getCentreY(), float(canvas.getX()), float(canvas.getRight()));
        g.setColour(palette.muted);
        g.setFont(themeFont(theme, 11.5f));
        if (usesRelayLayout()) {
            const auto info = "Drag jacks to patch   |   Wheel zooms   |   Alt-drag pans";
            const auto labelFont = themeFont(*this, 12.f, juce::Font::bold);
            const int labelRight = 8 + juce::GlyphArrangement::getStringWidthInt(labelFont, "SIGNAL FLOW");
            const auto area = relayGraphHeading.withTrimmedLeft(labelRight + 14).withTrimmedRight(8);
            const auto hintWidth = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), info);
            if (area.getWidth() >= hintWidth)
                g.drawText(info, area, juce::Justification::centredRight);
        } else
            g.drawText("Output drag: move / empty drop disconnects  |  Ctrl/Cmd+drag output: source  |  Wheel: zoom  |  Alt/middle drag: pan",
                       12, hintTop, getWidth() - 24, 22, juce::Justification::centredLeft);
    }
    void resized() override {
        constexpr int inset = 12, gap = actionButtonStyle::gap, rowHeight = FooterActionButton::rowHeight;
        const int right = getWidth() - inset;
        inspectorToggle.setButtonText(inspectorVisible ? ">" : "<");
        inspectorToggle.setTooltip(inspectorVisible ? "Hide inspector (sticky)" : "Show inspector");
        const int toggleWidth = juce::jmax(32, inspectorToggle.widthToFit());
        inspectorToggle.setBounds(right - toggleWidth, inset, toggleWidth, rowHeight);
        if (usesRelayLayout()) {
            layoutRelay();
            return;
        }
        deviceFilter.setVisible(false);
        deviceCatalog.list.setVisible(false);

        const int bypassWidth = juce::jmax(bypass.widthToFit("Bypass FX"), bypass.widthToFit("Enable FX"));
        int buttonX = inset, rowY = inset, rowRight = inspectorToggle.getX() - gap;
        for (auto* button : {&add, &undo, &redo, &remove, &bypass, &fit, &zoomOut, &zoomIn, &expandAll, &collapseAll}) {
            const int width = juce::jmax(rowHeight, button == &bypass ? bypassWidth : button->widthToFit());
            if (buttonX + width > rowRight && (rowY == inset || buttonX != inset)) {
                rowY += rowHeight + gap;
                buttonX = inset;
                rowRight = right;
            }
            button->setBounds(buttonX, rowY, width, rowHeight);
            buttonX += width + gap;
        }
        hintTop = rowY + rowHeight + 1;
        const int canvasTop = hintTop + 27;
        inspector.setVisible(inspectorVisible); inspectorDivider.setVisible(inspectorVisible);
        const int inspectorWidth = inspectorVisible ? constrainedInspectorWidth(desiredInspectorWidth) : 0;
        const int railWidth = 66;
        const int bottom = getHeight() - 40;
        const int modulationHeight = constrainedModulationHeight(desiredModulationHeight, canvasTop);
        const bool showModulation = modulationVisible && selectedModulator != 0;
        const int stripTop = showModulation ? bottom - modulationHeight : bottom;
        const int x = getWidth() - inspectorWidth - 12;
        canvas.setBounds(railWidth + 24, canvasTop, juce::jmax(100, x - railWidth - 44), juce::jmax(0, stripTop - canvasTop - 8));
        assignmentBanner.setBounds(inspectorVisible ? x : juce::jmax(canvas.getX(), getWidth() - 360), hintTop + 1,
                                   inspectorVisible ? inspectorWidth : juce::jmin(348, canvas.getWidth()), 27);
        inspector.setBounds(x, canvasTop + 6, inspectorWidth, juce::jmax(0, bottom - canvasTop - 14));
        inspectorDivider.setBounds(x - 13, hintTop + 1, 10, juce::jmax(0, bottom - hintTop - 9));
        addModulator.setBounds(12, canvasTop + 2, railWidth, 28);
        modulatorViewport.setBounds(12, canvasTop + 36, railWidth, juce::jmax(0, bottom - canvasTop - 36));
        modulatorStrip.setSize(railWidth - modulatorViewport.getScrollBarThickness(), int(modulatorButtons.size()) * 44);
        for (size_t i = 0; i < modulatorButtons.size(); ++i)
            modulatorButtons[i]->setBounds(0, int(i) * 44, modulatorStrip.getWidth(), 41);
        modulationDivider.setVisible(showModulation);
        modulationPanel.setVisible(showModulation);
        modulationToggle.setButtonText(modulationVisible ? "v" : "^");
        modulationToggle.setTooltip(modulationVisible ? "Hide modulation editor (sticky)" : "Show modulation editor");
        modulationToggle.setBounds(canvas.getRight() - 34, bottom + 3, 30, 26);
        modulationToggle.toFront(false);
        modulationDivider.setBounds(canvas.getX(), stripTop - 8, canvas.getWidth(), 8);
        modulationPanel.setBounds(canvas.getX(), stripTop, canvas.getWidth(), modulationHeight);
        status.setBounds(8, getHeight() - 33, juce::jmax(0, canvas.getRight() - 50), 28);
        layoutInspector(); syncNodeCards();
    }
public:
    // Editor bridge: -1 = Lead, 0..7 = generated voice. Does not end Assign.
    void selectVoice(int slot) {
        for (const auto& n : graph.nodes)
            if ((slot < 0 && n.type == NodeType::lead) || (n.type == NodeType::voice && int(n.voiceSlot) == slot)) {
                selectedNode = n.id; selectedLink = -1;
                rebuildInspector(); saveLayout(); syncNodeCards(); canvas.repaint(); return;
            }
    }
    void selectEffect(uint32_t id) {
        const auto* target = node(id);
        if (!target || !isEffect(target->type)) return;
        selectedNode = id; selectedLink = -1;
        rebuildInspector(); saveLayout(); canvas.repaint();
    }
    void focusEffect(uint32_t id) {
        refreshGraphFromOwner();
        if (const auto* target = node(id); target && isEffect(target->type)) {
            selectEffect(id);
            revealExpanded(*target);
            saveLayout(); syncNodeCards(); canvas.repaint();
        }
    }
    // After opening Routing, focus the existing blend (including a manually wired one).
    bool selectSidechainBlend() {
        refreshGraphFromOwner();
        const auto* blend = node(sidechainBlendNodeId);
        if (!blend || blend->type != NodeType::sidechainBlend) return false;
        selectedNode = blend->id; selectedLink = -1;
        revealExpanded(*blend);
        rebuildInspector(); saveLayout(); syncNodeCards(); canvas.repaint();
        return true;
    }
    uint32_t selectedModulationId() const { return modulationui::selectedModulator(owner); }
        std::function<void(int)> onSelectVoice;
    std::function<void(const juce::String&)> onRevealParameter;
private:
    int hintTop = 43;
    bool usesRelayLayout() const {
        return themeDescriptor(componentTheme(*this, neon)).routingLayout == RoutingLayoutStyle::relay;
    }
    int relayRailWidth() const {
        if (getWidth() < 740) return 66;
        return getWidth() < 1040 ? 144 : 168;
    }
    void layoutRelay() {
        constexpr int margin = 10, gap = 8, headHeight = 24, rowHeight = FooterActionButton::rowHeight;
        const int right = getWidth() - margin;
        int x = margin;
        int y = margin + headHeight;
        const int bypassWidth = juce::jmax(bypass.widthToFit("Bypass FX"), bypass.widthToFit("Enable FX"));
        for (auto* button : {&add, &undo, &redo, &fit, &zoomOut, &zoomIn, &expandAll, &collapseAll, &remove, &bypass}) {
            const int width = juce::jmax(rowHeight, button == &bypass ? bypassWidth : button->widthToFit());
            if (x != margin && x + width > right) { x = margin; y += rowHeight + 4; }
            button->setBounds(x, y, width, rowHeight);
            x += width + 5;
        }
        relayToolbar = {margin, margin, right - margin, y + rowHeight + 6 - margin};
        const int top = relayToolbar.getBottom() + gap;
        const int bottom = getHeight() - 40;
        const int railWidth = relayRailWidth();
        const bool showDevices = railWidth > 66;
        const bool inspectorHasSelection = selectedNode != 0 || selectedLink >= 0;
        const int fullInspectorWidth = constrainedInspectorWidth(desiredInspectorWidth);
        const int inspectorWidth = !inspectorVisible ? 0
            : inspectorHasSelection ? fullInspectorWidth : juce::jmin(216, fullInspectorWidth);
        const int inspectorX = right - inspectorWidth;
        const int graphX = margin + railWidth + gap;
        const int graphRight = inspectorVisible ? inspectorX - 2 * gap : right;
        const int graphWidth = juce::jmax(1, graphRight - graphX);
        const int graphTop = top + headHeight;
        const bool showModulation = modulationVisible && selectedModulator != 0;
        const int modulationHeight = constrainedModulationHeight(desiredModulationHeight, graphTop);
        const int stripTop = showModulation ? bottom - modulationHeight : bottom;

        relayRail = {margin, top, railWidth, juce::jmax(0, bottom - top)};
        relayGraphHeading = {graphX, top, graphWidth, headHeight};
        relayInspector = {inspectorX, top, inspectorWidth, juce::jmax(0, bottom - top)};
        canvas.setBounds(graphX, graphTop, graphWidth, juce::jmax(0, stripTop - graphTop - 8));
        inspector.setVisible(inspectorVisible);
        inspectorDivider.setVisible(inspectorVisible && inspectorHasSelection);
        inspector.setBounds(relayInspector.withTrimmedTop(headHeight).reduced(4, 0));
        inspectorDivider.setBounds(inspectorX - 13, top, 10, juce::jmax(0, bottom - top));
        if (inspectorVisible)
            inspectorToggle.setBounds(right - 33, top, 32, headHeight);
        else
            inspectorToggle.setBounds(right - 34, margin, 32, headHeight);
        assignmentBanner.setBounds(graphRight - juce::jmin(graphWidth, 300), top,
                                   juce::jmin(graphWidth, 300), headHeight);
        assignmentBanner.toFront(false);

        deviceFilter.setVisible(showDevices);
        deviceCatalog.list.setVisible(showDevices);
        const int separator = showDevices ? juce::jmax(graphTop + 112, bottom - juce::jlimit(110, 178, (bottom - top) / 4))
                                          : top;
        const auto sidebar = relayRail.reduced(5, 0);
        if (showDevices) {
            deviceFilter.setBounds(sidebar.withY(graphTop).withHeight(27));
            deviceCatalog.list.setBounds(sidebar.withY(graphTop + 32).withHeight(juce::jmax(0, separator - graphTop - 36)));
            refreshDeviceCatalog();
        }
        addModulator.setBounds(sidebar.withY(separator + 3).withHeight(26));
        modulatorViewport.setBounds(sidebar.withY(separator + 32).withHeight(juce::jmax(0, bottom - separator - 35)));
        modulatorStrip.setSize(juce::jmax(1, sidebar.getWidth() - modulatorViewport.getScrollBarThickness()), int(modulatorButtons.size()) * 44);
        for (size_t i = 0; i < modulatorButtons.size(); ++i)
            modulatorButtons[i]->setBounds(0, int(i) * 44, modulatorStrip.getWidth(), 41);
        modulationToggle.setButtonText(modulationVisible ? "v" : "^");
        modulationToggle.setTooltip(modulationVisible ? "Hide modulation editor (sticky)" : "Show modulation editor");
        modulationToggle.setBounds(graphRight - 32, bottom + 3, 30, 26);
        modulationDivider.setVisible(showModulation);
        modulationPanel.setVisible(showModulation);
        modulationDivider.setBounds(graphX, stripTop - 8, graphWidth, 8);
        modulationPanel.setBounds(graphX, stripTop, graphWidth, modulationHeight);
        status.setBounds(margin, bottom + 3, juce::jmax(0, graphRight - margin - 36), 27);
        layoutInspector();
        syncNodeCards();
    }
    void paintRelayChrome(juce::Graphics& g, const ThemePalette& p) const {
        g.fillAll(p.background);
        const auto plate = [&](juce::Rectangle<int> r) {
            paintRelaySurface(g, r.toFloat(), p.panel, p.border.withAlpha(.8f), 7.f);
        };
        plate(relayToolbar);
        plate(relayRail);
        plate(relayGraphHeading);
        plate(selectedNode == 0 && selectedLink < 0 && inspectorVisible ? relayInspector.withHeight(116) : relayInspector);
        const auto label = [&](const char* title, juce::Rectangle<int> r) {
            g.setColour(p.accent);
            g.setFont(themeFont(*this, 12.f, juce::Font::bold));
            g.drawText(title, r.withHeight(24).withTrimmedLeft(8), juce::Justification::centredLeft);
        };
        label("ROUTING PATCH", relayToolbar);
        if (relayRailWidth() > 66) label("DEVICES", relayRail);
        label("SIGNAL FLOW", relayGraphHeading);
        if (inspectorVisible) label("NODE INSPECTOR", relayInspector);
    }
    int constrainedInspectorWidth(int desired) const {
        if (usesRelayLayout()) {
            const int available = getWidth() - relayRailWidth() - 44;
            const int graphSpace = juce::jlimit(100, 340, available - 320);
            return juce::jmax(0, juce::jmin(juce::jlimit(320, 480, desired), available - graphSpace));
        }
        // Match resized(): rail 66 + margins/gap 56 + canvas minimum 100.
        const int available = juce::jmax(0, getWidth() - 222);
        return juce::jmin(juce::jlimit(320, 480, desired), available);
    }
    void saveInspectorWidth() {
        auto saved = owner.getRoutingLayout();
        const bool currentLayout = saved.toXmlString() == lastLayoutSignature;
        if (!saved.isValid()) saved = juce::ValueTree("RoutingLayout");
        saved.setProperty("inspectorWidth", desiredInspectorWidth, nullptr);
        owner.setRoutingLayout(saved);
        // Do not hide a pending external layout change from the timer.
        if (currentLayout) lastLayoutSignature = saved.toXmlString();
    }
    int constrainedModulationHeight(int desired, int canvasTop) const {
        // Reserve the 8px divider and 40px status area below the canvas.
        const int available = juce::jmax(0, getHeight() - canvasTop - 48);
        const int canvasMinimum = juce::jlimit(0, 100, available - 160);
        return juce::jmin(juce::jlimit(160, 480, desired), available - canvasMinimum);
    }
    void saveModulationHeight() {
        auto saved = owner.getRoutingLayout();
        const bool currentLayout = saved.toXmlString() == lastLayoutSignature;
        if (!saved.isValid()) saved = juce::ValueTree("RoutingLayout");
        saved.setProperty("modulationHeight", desiredModulationHeight, nullptr);
        owner.setRoutingLayout(saved);
        // Do not hide a pending external layout change from the timer.
        if (currentLayout) lastLayoutSignature = saved.toXmlString();
    }
    void refreshAssignmentBanner() {
        if (isShowing() && juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::escapeKey)) owner.endModulationAssignment();
        juce::String text;
        for (const auto& m : owner.getModulationState().modulators)
            if (m.id == owner.modulationAssignmentId()) text = "Assigning: " + modulatorName(m) + "  /  Escape or click to cancel";
        assignmentBanner.setButtonText(text); assignmentBanner.setVisible(text.isNotEmpty());
    }
    void showModulatorMenu() {
        juce::PopupMenu menu; menu.setLookAndFeel(&getLookAndFeel()); menu.addItem(1, "Classic LFO"); menu.addItem(2, "Random");
        juce::Component::SafePointer<RoutingPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(addModulator), [safe](int result) {
            if (!safe || result == 0) return;
            auto state = safe->owner.getModulationState(); Modulator m;
            m.id = 1; for (const auto& existing : state.modulators) m.id = juce::jmax(m.id, existing.id + 1);
            m.type = result == 1 ? ModulatorType::lfo : ModulatorType::random;
            state.modulators.push_back(m); juce::String error;
            if (!safe->owner.setModulationState(state, error)) { safe->error = error; safe->showStatus(); return; }
            safe->selectedModulator = m.id;
            safe->rebuildModulatorStrip(); safe->updateModulationPanel(); safe->saveLayout();
        });
    }
    void rebuildModulatorStripIfChanged() {
        juce::String signature;
        for (const auto& m : owner.getModulationState().modulators) signature += juce::String(m.id) + ":" + juce::String(int(m.type)) + ";";
        if (signature == modulatorSignature) return;
        modulatorSignature = signature; rebuildModulatorStrip();
        if (selectedModulator) {
            bool found = false; for (const auto& m : owner.getModulationState().modulators) found |= m.id == selectedModulator;
            if (!found) { selectedModulator = 0; updateModulationPanel(); saveLayout(); }
        }
    }
    void rebuildModulatorStrip() {
        auto previous = std::move(modulatorButtons);
        modulatorButtons.clear();
        for (const auto& m : owner.getModulationState().modulators) {
            std::unique_ptr<ModulatorTile> button;
            for (auto& old : previous) if (old && old->model.id == m.id && old->model.type == m.type) { button = std::move(old); break; }
            if (!button) button = std::make_unique<ModulatorTile>(m);
            button->model = m; button->refreshWaveform();
            button->setTooltip(modulatorName(m) + ": select controls / assignments; audio routing selection never cancels Assign");

            button->onClick = [this, id = m.id] {
                selectedModulator = id;
                updateModulationPanel(); saveLayout();
            };
            detail::passiveControl(*button); modulatorStrip.addAndMakeVisible(*button); modulatorButtons.push_back(std::move(button));
        }
        resized(); setNeon(neon);
    }
    void updateModulationPanel() {
        const auto state = owner.getModulationState();
        bool found = false;
        for (const auto& m : state.modulators) found |= m.id == selectedModulator;
        if (!found) selectedModulator = 0;
        if (selectedModulator) modulationui::selectModulator(owner, selectedModulator);
        if (modulationPanel.selectedId() != selectedModulator) modulationPanel.select(selectedModulator);
        modulationPanel.setVisible(modulationVisible && selectedModulator != 0);
        for (auto& tile : modulatorButtons)
            tile->setToggleState(tile->model.id == selectedModulationId(), juce::dontSendNotification);
        resized(); repaint();
    }
    void revealTarget(const juce::String& id) {
        if (id.startsWith("voice")) { selectVoice(id.substring(5).getIntValue() - 1); }
        else if (id.startsWith("lead")) selectVoice(-1);
        else {
            for (const auto& n : graph.nodes) {
                const bool fx = id.startsWith("fx") && isEffect(n.type) && fxSlot(n) == id.substring(2).getIntValue();
                const bool legacyFx = id.startsWith("chorale") && n.type == NodeType::chorale && n.mainControls;
                const bool mix = n.type == NodeType::mix && (n.mainControls ? id == "double" : id == localMixParameterId(n.id));
                const bool output = id == "outputGain" && n.type == NodeType::output;
                if (fx || legacyFx) { selectEffect(n.id); break; }
                if (mix || output) { selectedNode = n.id; selectedLink = -1; rebuildInspector(); break; }
            }
        }
        juce::Component* utilityTarget = nullptr;
        if (!inspectorVisible) if (const auto* n = node(selectedNode); n && isExpanded(*n)) {
            if (!canvas.getLocalBounds().toFloat().contains(cardScreenBounds(*n))) {
                const auto b = nodeBounds(*n);
                const auto size = bodySize(*n);
                const auto centre = b.getTopLeft() + juce::Point<float>(8 + float(size.x) * .5f, bodyTop(*n) + float(size.y) * .5f);
                pan = canvas.getLocalBounds().getCentre().toFloat() - centre * zoom;
            }
            syncNodeCards();
            if (const auto it = nodeCards.find(n->id); it != nodeCards.end()) utilityTarget = it->second->reveal(id);
        }
        if (tonePanel) tonePanel->revealParameter(id);
        if (creativePanel) creativePanel->revealParameter(id);
        if (harmonicsPanel) harmonicsPanel->revealParameter(id);
        if (utilityPanel) {
            auto* target = utilityPanel->revealParameter(id);
            if (inspectorVisible) utilityTarget = target;
        }
        std::function<juce::Component*(juce::Component&)> find = [&](juce::Component& c) -> juce::Component* {
            if (c.getComponentID() == id) return &c;
            for (auto* child : c.getChildren()) if (auto* match = find(*child)) return match;
            return nullptr;
        };
        if (auto* target = utilityTarget ? utilityTarget : find(inspectorVisible ? inspector : static_cast<juce::Component&>(canvas))) {
            if (auto* content = toneViewport.getViewedComponent(); content && content->isParentOf(target)) {
                const auto bounds = content->getLocalArea(target, target->getLocalBounds());
                toneViewport.setViewPosition(0, juce::jmax(0, bounds.getY() - 48));
            }
            addChildComponent(revealBubble);
            const auto message = utilityTarget && target->getComponentID() != id
                ? juce::String("Enable Manual Activity to show Activity Threshold") : "Target: " + id;
            juce::AttributedString text; text.append(message, themeFont(componentTheme(*this, neon), 12.0f), juce::Colours::white);
            revealBubble.showAt(target, text, 1600, true, false);
        } else if (onRevealParameter) onRevealParameter(id);
        saveLayout(); syncNodeCards(); canvas.repaint();
    }
    static bool mixUsesHostParameter(const RoutingNode& n) {
        return n.type == NodeType::sidechainBlend || (n.type == NodeType::mix && !localMixParameterId(n.id).isEmpty());
    }
    static juce::String signature(const Graph& g) {
        juce::String s;
        for (const auto& n : g.nodes)
            s += juce::String(n.id) + ":" + juce::String(int(n.type)) + ":" + juce::String(n.voiceSlot) + ":"
                + juce::String(int(n.enabled)) + ":" + juce::String(mixUsesHostParameter(n) ? 0.0f : n.mix, 6) + ":" + juce::String(n.motion, 6)
                + ":" + juce::String(int(n.mainControls)) + ":" + juce::String(n.referencePower, 6) + ":" + juce::String(n.latencySamples) + ":" + juce::String(n.wetOwner) + ";";
        s += "|";
        for (const auto& l : g.links) s += juce::String(l.source) + ":" + juce::String(l.sourcePin) + ">" + juce::String(l.destination) + ":" + juce::String(l.inputPin) + ";";
        return s;
    }
    bool sidechainAvailable() const { return owner.externalSidechainChannels() > 0; }
    const char* sidechainLabel() const { return sidechainAvailable() ? "Sidechain" : "Sidechain?"; }
    juce::Colour sidechainColour() const {
        if (!sidechainAvailable()) return juce::Colour(0xffa6a8ad);
        switch (componentTheme(*this, neon)) {
        case Theme::neon: return juce::Colour(0xff63ceff);
        case Theme::spectral: return juce::Colour(0xffb8a8f3);
        case Theme::grass: return juce::Colour(0xff9bd974);
        case Theme::meadow: return juce::Colour(0xffa4bfce);
        case Theme::device: return juce::Colour(0xffafc5a1);
        }
        return juce::Colours::grey;
    }

    juce::String nodeLabel(const RoutingNode& n) const {
        if (n.type == NodeType::sidechain) return sidechainLabel();
        if (n.type == NodeType::output) return n.id == 16 ? "OUT 2" : n.id == 17 ? "OUT 3" : "MAIN OUT";
        if (const auto alias = names.find(n.id); alias != names.end() && !isWetBoundary(n.type)) return alias->second;
        switch (n.type) {
        case NodeType::harmonics: return "HARMONICS " + juce::String(routingFxSlot(n.id));
        case NodeType::spectralMorph: return "SPECTRAL MORPH " + juce::String(routingFxSlot(n.id));
        case NodeType::lead: return "LEAD";
        case NodeType::sidechain: return sidechainLabel();
        case NodeType::sidechainBlend: return "Sidechain Blend";
        case NodeType::voice: return "VOICE " + juce::String(n.voiceSlot + 1);
        case NodeType::chorale: return n.mainControls ? "CHORALE / MAIN" : "CHORALE " + juce::String(int(n.id) - 98);
        case NodeType::wetInput: return "Wet Out";
        case NodeType::wetOutput: return "Wet Return";
        case NodeType::sum: return {}; // Legacy nodes are stripped by the processor.
        case NodeType::mix: return n.mainControls ? "LEAD / STACK" : "DRY / WET MIX";
        case NodeType::output: return "OUTPUT";
        case NodeType::splitter: return "Splitter";
        case NodeType::waveshaper: return "WAVESHAPER " + juce::String(routingFxSlot(n.id));
        case NodeType::equalizer: return "EQ8 " + juce::String(routingFxSlot(n.id));
        case NodeType::spatialEq: return "3D EQ " + juce::String(routingFxSlot(n.id));
        case NodeType::crossover: return "MULTIBAND " + juce::String(routingFxSlot(n.id));
        case NodeType::gain:
        case NodeType::stereo:
        case NodeType::gate:
        case NodeType::xpFilter:
        case NodeType::synthFilter:
        case NodeType::autoLevel:
            return UtilityEffectPanel::effectName(utilityKind(n.type)).toUpperCase() + " " + juce::String(routingFxSlot(n.id));
        case NodeType::delay:
        case NodeType::reverb:
        case NodeType::compressor:
        case NodeType::bitcrusher:
        case NodeType::granular:
        case NodeType::convolution:
        case NodeType::saturator:
        case NodeType::tune: case NodeType::vocalGlitch:
            return CreativeEffectPanel::effectName(creativeKind(n.type)).toUpperCase() + " " + juce::String(routingFxSlot(n.id));
        }
        return {};
    }
    static bool isEffect(NodeType type) {
        return type == NodeType::chorale || type == NodeType::waveshaper
            || type == NodeType::equalizer || type == NodeType::spatialEq || type == NodeType::crossover || isCreativeEffect(type) || isUtilityEffect(type) || type == NodeType::spectralMorph || type == NodeType::harmonics;
    }
    static bool canOwnWetPocket(const RoutingNode& n) {
        return !n.wetOwner && routingSupportsWetPocket(n.type);
    }
    static int inputs(const RoutingNode& n) {
        return routingInputCount(n.type);
    }
    int outputPins(const RoutingNode& n) const {
        if (n.type == NodeType::wetOutput || n.type == NodeType::output || n.type == NodeType::sum) return 0;
        if (n.type == NodeType::splitter) return 2;
        if (n.type != NodeType::crossover) return 1;
        const int slot = fxSlot(n);
        return (slot > 0 ? toneui::value(owner, toneParameterId(size_t(slot), "BandCount"), float(n.bandCount))
                         : float(n.bandCount)) >= 2.5f ? 3 : 2;
    }
    bool effectEnabled(const RoutingNode& n) const {
        const int slot = fxSlot(n);
        return slot >= 0 ? toneui::value(owner, fxParameterId(size_t(slot), "On"), n.enabled ? 1.0f : 0.0f) >= 0.5f : n.enabled;
    }
    bool inactiveSource(const RoutingLink& link) const {
        for (const auto& n : graph.nodes) if (n.id == link.source)
            return link.sourcePin >= outputPins(n) || (n.type == NodeType::sidechain && !sidechainAvailable())
                || (n.type == NodeType::crossover && !effectEnabled(n) && link.sourcePin != 0);
        return false;
    }
    bool hasStoredPort(const RoutingNode& n) const {
        return n.type == NodeType::crossover && outputPins(n) == 2
            && std::any_of(graph.links.begin(), graph.links.end(), [&n](const auto& l) { return l.source == n.id && l.sourcePin == 2; });
    }
    juce::String outputName(const RoutingNode& n, int pin) const {
        if (n.type == NodeType::splitter) return pin == 0 ? "A" : "B";
        if (n.type != NodeType::crossover) return "Out";
        if (pin >= outputPins(n)) return "Stored #2 | silent";
        if (!effectEnabled(n)) return pin == 0 ? "Dry / full-band" : "Silent / bypass";
        return pin == 0 ? "Low" : outputPins(n) == 3 && pin == 1 ? "Mid" : "High";
    }
    RoutingNode* node(std::uint32_t id) {
        for (auto& n : graph.nodes) if (n.id == id) return &n;
        return nullptr;
    }
    const RoutingNode* node(std::uint32_t id) const {
        for (const auto& n : graph.nodes) if (n.id == id) return &n;
        return nullptr;
    }
    static constexpr float inactiveVoiceAlpha = .55f;
    bool doublesOn() const { return toneui::value(owner, "doubleOn", 1.f) >= .5f; }
    bool voicePresent(int slot) const {
        if (slot < 0 || slot >= 8) return false;
        if (owner.isVoiceReal(size_t(slot))) return true;
        if (toneui::value(owner, "advancedOn", 0) < 0.5f)
            return basicVoiceSettings(0).at(size_t(slot)).present;
        return toneui::value(owner, voicePresentParameterId(size_t(slot)), slot < 2 ? 1.0f : 0.0f) >= 0.5f;
    }
    bool nodeVisible(const RoutingNode& n) const {
        return n.type != NodeType::sum && !isWetBoundary(n.type)
            && (n.type != NodeType::voice || voicePresent(n.voiceSlot));
    }
    static constexpr int wetPin = -1;
    struct VisualPin {
        uint32_t id = 0;
        int pin = 0;
        explicit operator bool() const { return id != 0; }
        bool operator==(const VisualPin& other) const { return id == other.id && pin == other.pin; }
    };
    VisualPin visualPin(uint32_t id, int pin) const {
        if (const auto* n = node(id); n && isWetBoundary(n->type)) return {n->wetOwner, wetPin};
        return {id, pin};
    }
    struct DisplayLink { RoutingLink link; int index; };
    bool displayLink(int index, DisplayLink& result) const {
        if (index < 0 || index >= int(graph.links.size())) return false;
        const auto& link = graph.links[size_t(index)];
        const auto* a = node(visualPin(link.source, link.sourcePin).id);
        const auto* b = node(visualPin(link.destination, link.inputPin).id);
        if (!a || !b || !nodeVisible(*a) || !nodeVisible(*b)) return false;
        result = {link, index};
        return true;
    }
    std::vector<DisplayLink> displayLinks() const {
        std::vector<DisplayLink> result;
        for (int i = 0; i < int(graph.links.size()); ++i) {
            DisplayLink item;
            if (displayLink(i, item)) result.push_back(item);
        }
        return result;
    }
    static void eraseDisplayedLink(Graph& target, const DisplayLink& item) {
        target.links.erase(target.links.begin() + item.index);
    }
    static void clearOutput(Graph& target, uint32_t source, int pin) {
        target.links.erase(std::remove_if(target.links.begin(), target.links.end(), [source, pin](const auto& l) {
            return l.source == source && l.sourcePin == pin;
        }), target.links.end());
    }
    void disconnectSelection() {
        DisplayLink item;
        if (!displayLink(selectedLink, item)) return;
        remember(); eraseDisplayedLink(graph, item); selectedLink = -1;
        publish(); rebuildInspector();
    }
    void validateSelection() {
        if (const auto* n = node(selectedNode); !n || !nodeVisible(*n)) selectedNode = 0;
        DisplayLink item;
        if (!displayLink(selectedLink, item)) selectedLink = -1;
    }
    int fxSlot(const RoutingNode& n) const {
        return isEffect(n.type) ? routingFxSlot(n.id) : -1;
    }
    static void cancelControlGestures(juce::Component& component) {
        // Post-order: hiding a slider's TextEditor may delete that child.
        for (auto* child : component.getChildren()) cancelControlGestures(*child);
        const bool slider = dynamic_cast<juce::Slider*>(&component) != nullptr;
        const bool handles = dynamic_cast<toneui::EqGraph*>(&component) != nullptr
            || component.getComponentID() == "utilityVisual";
        if (!slider && !handles) return;
        if (auto* control = dynamic_cast<juce::Slider*>(&component)) control->hideTextBox(true);
        const auto now = juce::Time::getCurrentTime();
        // No click, no modifiers, outside every plot: finish captures without
        // creating EQ bands, clicking toggles, or changing the current value.
        const juce::MouseEvent release{juce::Desktop::getInstance().getMainMouseSource(),
            {-1, -1}, juce::ModifierKeys{}, 1, 0, 0, 0, 0, &component, &component,
            now, {-1, -1}, now, 0, true};
        component.mouseUp(release);
    }
    template <typename Panel>
    void bindCardEdits(Panel& panel, int slot, bool utility, bool& editing) {
        panel.onBeginEdit = [this, slot, utility, &editing](const juce::String& id) {
            if (!editing) remember();
            editing = true;
            auto& saved = undoStates.back(); saved.parameterEdit = true;
            if (id == fxParameterId(size_t(slot), "Mix")) saved.fxMixUndoMask |= 1u << unsigned(slot);
            else if (utility) {
                for (size_t field = 0; field < utilityParameterCount; ++field)
                    if (id == utilityParameterId(size_t(slot), field)) saved.utilityUndoMasks[size_t(slot - 1)] |= std::uint64_t(1) << field;
            } else {
                for (size_t field = 0; field < creativeParameterCount; ++field)
                    if (id == parameterIds[creativeParameterIndex(size_t(slot), field)]) saved.creativeUndoMasks[size_t(slot - 1)].set(field);
            }
            inspectorDragging = true; updateButtons();
        };
        panel.onValueChanged = [this] { graph = readCanvasGraph(); lastSignature = signature(graph); };
        panel.onEndEdit = [this, &editing] {
            if (!editing) return;
            editing = false;
            inspectorDragging = false; graph = readCanvasGraph(); lastSignature = signature(graph); updateButtons();
        };
    }
    bool expandable(const RoutingNode& n) const {
        return n.type == NodeType::lead || n.type == NodeType::voice || n.type == NodeType::mix
            || n.type == NodeType::output || (isEffect(n.type) && fxSlot(n) >= 0);
    }
    bool hasNodeCard(const RoutingNode& n) const { return n.type == NodeType::sidechainBlend || isExpanded(n); }
    bool isExpanded(const RoutingNode& n) const {
        const auto it = expanded.find(n.id);
        return expandable(n) && it != expanded.end() && it->second;
    }
    float bodyTop(const RoutingNode& n) const {
        const int rows = pinRows(n) + int(canOwnWetPocket(n));
        return float(juce::jmax(64, 40 + rows * 22) + (isEffect(n.type) && !effectEnabled(n) ? 18 : 0) + 6);
    }
    static constexpr int blendRowHeight = 58, cardBottomGutter = 16;
    static juce::Point<int> defaultBodySize(const RoutingNode& n) {
        if (n.type == NodeType::voice || n.type == NodeType::lead) return {400, 258};
        if (n.type == NodeType::spectralMorph) return {500, 310};
        if (n.type == NodeType::harmonics) return {500, 470};
        if (isCreativeEffect(n.type)) return {500, 470};
        if (n.type == NodeType::autoLevel) return {560, 470};
        if (n.type == NodeType::gain) return {204, 32 + UtilityEffectPanel::compactGainHeight};
        if (isUtilityEffect(n.type)) {
            const auto kind = utilityKind(n.type);
            int rows = 1; // Dry / Wet plus this effect's actual parameter rows.
            for (const auto& parameter : utilityParameters) if (parameter.kind == kind) ++rows;
            const int visual = kind == UtilityKind::xpFilter || kind == UtilityKind::synthFilter ? 238 : kind == UtilityKind::gate ? 110 : 72;
            return {500, juce::jmin(470, 84 + visual + rows * 48 + 32)};
        }
        if (isEffect(n.type) && n.type != NodeType::chorale) return {400, 430};
        if (n.type == NodeType::chorale) return {204, 32 + 2 * fxui::mixHeight};
        return {174, n.type == NodeType::sidechainBlend ? blendRowHeight : fxui::mixHeight};
    }
    static juce::Point<int> constrainBodySize(const RoutingNode& n, juce::Point<float> size) {
        auto minimum = defaultBodySize(n);
        if (n.type == NodeType::spatialEq) minimum.y = 330; // Keep room for the native plot and its header.
        else if (n.type == NodeType::equalizer || n.type == NodeType::waveshaper || n.type == NodeType::crossover)
            minimum = {360, 250};
        else if (n.type == NodeType::harmonics || (n.type != NodeType::gain && (isUtilityEffect(n.type) || isCreativeEffect(n.type))))
            minimum = {360, 250}; // These bodies have their own scrolling content.
        return {juce::roundToInt(juce::jlimit(float(minimum.x), 1200.0f, size.x)),
                juce::roundToInt(juce::jlimit(float(minimum.y), 900.0f, size.y))};
    }
    juce::Point<int> bodySize(const RoutingNode& n) const {
        if (cardResize && cardResize->id == n.id) return cardResize->size;
        if (const auto it = cardSizes.find(n.id); it != cardSizes.end()) return constrainBodySize(n, it->second.toFloat());
        return defaultBodySize(n);
    }
    static juce::Rectangle<float> resizeGrip(juce::Rectangle<float> bounds) {
        return bounds.removeFromBottom(float(cardBottomGutter)).removeFromRight(24.0f);
    }
    void updateCanvasCursor(juce::Point<float> screen) {
        bool overGrip = bool(cardResize);
        if (!overGrip) {
            const auto world = toWorld(screen);
            for (auto it = graph.nodes.rbegin(); it != graph.nodes.rend(); ++it) {
                if (!nodeVisible(*it)) continue;
                const auto bounds = nodeBounds(*it);
                if (!bounds.contains(world)) continue;
                overGrip = hasNodeCard(*it) && resizeGrip(bounds).contains(world);
                break;
            }
        }
        canvas.setMouseCursor(overGrip ? juce::MouseCursor::BottomRightCornerResizeCursor : juce::MouseCursor::NormalCursor);
    }
    void previewCardResize(juce::Point<float> screen) {
        const auto* n = node(cardResize->id);
        if (!n || !nodeVisible(*n) || !hasNodeCard(*n)) { cancelCardResize(); syncNodeCards(); canvas.repaint(); return; }
        if (screen.getDistanceFrom(dragStart) <= 2 && cardResize->size == cardResize->start) return;
        const auto size = constrainBodySize(*n, cardResize->start.toFloat() + (screen - dragStart) / cardResize->zoom);
        if (size == cardResize->size) return;
        cardResize->size = size;
        syncNodeCards(); canvas.repaint();
    }
    void cancelCardResize() {
        if (!cardResize) return;
       #if JUCE_WINDOWS
        if (const auto it = nodeCards.find(cardResize->id); it != nodeCards.end())
            it->second->setRoutingDragPreview(false);
       #endif
        cardResize.reset();
        canvas.setMouseCursor(juce::MouseCursor::NormalCursor);
    }
    juce::Rectangle<float> expansionButton(const RoutingNode& n) const {
        const auto b = nodeBounds(n);
        return {b.getRight() - 26, b.getY() + 3, 22, 22};
    }
    void rememberLayout() { remember(); undoStates.back().layoutOnly = true; }
    juce::Point<float> packedPosition(juce::Rectangle<float> card,
                                      const std::vector<juce::Rectangle<float>>& obstacles,
                                      float left, float width, juce::Point<float> anchor, bool rows) const {
        constexpr float gap = 12;
        const float right = left + juce::jmax(width, card.getWidth());
        std::vector<float> xs{left, juce::jlimit(left, right - card.getWidth(), anchor.x)};
        std::vector<float> ys{anchor.y};
        float bottom = anchor.y;
        for (const auto& obstacle : obstacles) {
            xs.push_back(obstacle.getRight() + gap);
            xs.push_back(obstacle.getX() - card.getWidth() - gap);
            ys.push_back(obstacle.getBottom() + gap);
            if (!rows) ys.push_back(obstacle.getY() - card.getHeight() - gap);
            bottom = juce::jmax(bottom, obstacle.getBottom() + gap);
        }
        std::sort(xs.begin(), xs.end()); xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
        std::sort(ys.begin(), ys.end()); ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
        // Finite edge candidates, not an iterative push-down loop. The fallback
        // is below every obstacle and therefore always terminates collision-free.
        juce::Point<float> best{left, bottom};
        double bestScore = std::numeric_limits<double>::max();
        for (const float y : ys) for (const float x : xs) {
            if (x < left || x + card.getWidth() > right || (rows && y < anchor.y)) continue;
            card.setPosition(x, y);
            bool blocked = false;
            for (const auto& obstacle : obstacles) if (card.intersects(obstacle.expanded(gap - .01f))) { blocked = true; break; }
            if (blocked) continue;
            const double dx = x - anchor.x, dy = y - anchor.y;
            const double score = rows ? double(y - anchor.y) * (width + 1) + x - left : dx * dx + dy * dy;
            if (score < bestScore) { bestScore = score; best = {x, y}; }
        }
        return best;
    }
    void packExpanded(const std::vector<std::uint32_t>& ids, bool rows) {
        if (ids.empty()) return;
        std::vector<juce::Rectangle<float>> obstacles;
        for (const auto& n : graph.nodes)
            if (nodeVisible(n) && std::find(ids.begin(), ids.end(), n.id) == ids.end()) obstacles.push_back(nodeBounds(n));
        float widest = 0;
        auto anchor = positions.at(ids.front());
        for (auto id : ids) {
            const auto b = nodeBounds(*node(id));
            widest = juce::jmax(widest, b.getWidth());
            if (rows) {
                const auto compact = compactPositions.at(id);
                anchor.x = juce::jmin(anchor.x, compact.x); anchor.y = juce::jmin(anchor.y, compact.y);
            }
        }
        const float viewWidth = float(juce::jmax(100, canvas.getWidth() - 32));
        const float width = juce::jmax(widest, viewWidth / zoom);
        const float left = rows ? anchor.x : juce::jmin(anchor.x, toWorld({16, 16}).x);
        for (auto id : ids) {
            const auto b = nodeBounds(*node(id));
            const auto origin = rows ? anchor : positions.at(id);
            positions[id] = expandedPositions[id] = packedPosition(b, obstacles, left, width, origin, rows);
            obstacles.push_back(nodeBounds(*node(id)));
        }
    }
    void changeExpansion(const RoutingNode& n, bool value) {
        if (!expandable(n) || isExpanded(n) == value) return;
        (isExpanded(n) ? expandedPositions : compactPositions)[n.id] = positions[n.id];
        expanded[n.id] = value;
        auto& target = value ? expandedPositions : compactPositions;
        if (target.count(n.id)) positions[n.id] = target[n.id];
        else if (value) packExpanded({n.id}, false);
        else positions[n.id] = compactPositions[n.id] = positions[n.id];
    }
    void revealExpanded(const RoutingNode& n) {
        const auto b = nodeBounds(n);
        const float fit = juce::jmin(float(juce::jmax(1, canvas.getWidth() - 32)) / b.getWidth(),
                                    float(juce::jmax(1, canvas.getHeight() - 32)) / b.getHeight());
        zoom = juce::jmin(juce::jmax(zoom, .35f), juce::jmax(.35f, fit));
        auto screen = juce::Rectangle<float>(toScreen(b.getTopLeft()), toScreen(b.getBottomRight()));
        const auto view = canvas.getLocalBounds().toFloat().reduced(16);
        if (screen.getWidth() > view.getWidth() || screen.getHeight() > view.getHeight())
            pan = view.getTopLeft() - b.getTopLeft() * zoom;
        else {
            if (screen.getX() < view.getX()) pan.x += view.getX() - screen.getX();
            else if (screen.getRight() > view.getRight()) pan.x -= screen.getRight() - view.getRight();
            if (screen.getY() < view.getY()) pan.y += view.getY() - screen.getY();
            else if (screen.getBottom() > view.getBottom()) pan.y -= screen.getBottom() - view.getBottom();
        }
    }
    void toggleExpanded(const RoutingNode& n) {
        rememberLayout(); changeExpansion(n, !isExpanded(n));
        if (isExpanded(n)) revealExpanded(n);
        saveLayout(); syncNodeCards(); updateButtons(); canvas.repaint();
    }
    void setAllExpanded(bool value) {
        bool changed = inspectorVisible != !value;
        for (const auto& n : graph.nodes) changed |= expandable(n) && isExpanded(n) != value;
        if (!changed) return;
        rememberLayout();
        std::vector<std::uint32_t> automatic;
        for (const auto& n : graph.nodes) if (expandable(n)) {
            if (isExpanded(n) != value) {
                (isExpanded(n) ? expandedPositions : compactPositions)[n.id] = positions[n.id];
                expanded[n.id] = value;
                const auto& target = value ? expandedPositions : compactPositions;
                if (target.count(n.id)) positions[n.id] = target.at(n.id);
            }
            if (value && expandedPositions.count(n.id) == 0) automatic.push_back(n.id);
        }
        std::sort(automatic.begin(), automatic.end());
        // All final sizes are installed before collecting obstacles. Compact
        // versions of these same cards must not obstruct their replacement.
        inspectorVisible = !value;
        rebuildInspector(); resized();
        if (value) {
            packExpanded(automatic, true);
            // Reveal one useful card instead of shrinking a large graph to fit.
            if (!automatic.empty()) revealExpanded(*node(automatic.front()));
        }
        saveLayout(); syncNodeCards(); updateButtons(); canvas.repaint();
    }
    juce::Rectangle<float> cardScreenBounds(const RoutingNode& n) const {
        const auto b = nodeBounds(n);
        const auto size = bodySize(n);
        const auto top = b.getTopLeft() + juce::Point<float>(8, bodyTop(n));
        return {toScreen(top), toScreen(top + juce::Point<float>(float(size.x), float(size.y)))};
    }
    void syncNodeCards() {
        ++workCounters.cardSynchronizations;
        // Geometry is independent of child lifetime. No dormant timer/monitor or
        // response job is retained for a collapsed, hidden or offscreen body.
        const auto view = canvas.getLocalBounds().toFloat();
        for (auto it = nodeCards.begin(); it != nodeCards.end();) {
            const auto* n = node(it->first);
            bool keep = n && positions.count(n->id) && hasNodeCard(*n) && nodeVisible(*n) && isShowing() && it->second->matches(*n);
            if (keep) keep = view.intersects(cardScreenBounds(*n));
            // NodeCard closes captured host gestures and its edit scope before
            // destroying attachments, including hides without a mouseUp event.
            if (!keep) it = nodeCards.erase(it); else ++it;
        }
        if (!isShowing()) return;
        for (const auto& n : graph.nodes) {
            if (!positions.count(n.id) || !hasNodeCard(n) || !nodeVisible(n)) continue;
            const auto b = nodeBounds(n);
            if (!view.intersects(cardScreenBounds(n))) continue;
            auto& card = nodeCards[n.id];
            if (!card) {
                card = std::make_unique<NodeCard>(*this, n); canvas.addAndMakeVisible(*card); card->setNeon(neon);
            }
            card->refresh(n);
            const auto size = bodySize(n);
            const auto screen = toScreen(b.getTopLeft() + juce::Point<float>(8, bodyTop(n)));
           #if JUCE_WINDOWS
            if (n.type == NodeType::spatialEq && ((draggingNode == n.id && positions[n.id] != startNode)
                || (cardResize && cardResize->id == n.id && cardResize->size != cardResize->start)))
                card->setRoutingDragPreview(true);
           #endif
            card->setBounds(0, 0, size.x, size.y);
            card->setTransform(juce::AffineTransform::scale(zoom).translated(screen.x, screen.y));
            // ComboBox::parentHierarchyChanged recreates its internal Label.
            // Apply this after mounting/layout, not only in the card constructor;
            // repeat for retained cards after ancestor/theme hierarchy changes.
            detail::passiveControl(*card);
        }
    }
    juce::Rectangle<float> nodeBounds(const RoutingNode& n) const {
        const auto it = positions.find(n.id);
        const auto p = it == positions.end() ? juce::Point<float>() : it->second;
        if (hasNodeCard(n)) {
            const auto size = bodySize(n);
            return {p.x, p.y, float(size.x + 16), bodyTop(n) + float(size.y + cardBottomGutter)};
        }
        return {p.x, p.y, 190.0f, bodyTop(n) - 6};
    }
    int pinRows(const RoutingNode& n) const {
        return juce::jmax(inputs(n), outputPins(n) + int(hasStoredPort(n)));
    }
    juce::Point<float> pinPoint(const RoutingNode& n, int pin, bool output) const {
        const auto b = nodeBounds(n);
        const int row = pin == wetPin ? pinRows(n) : pin;
        return {output ? b.getRight() : b.getX(), b.getY() + 42 + float(row * 22)};
    }
    juce::Point<float> pinPoint(VisualPin pin, bool output) const {
        return pinPoint(*node(pin.id), pin.pin, output);
    }
    bool pinHit(juce::Point<float> pin, juce::Point<float> point) const {
        // Twice the painted pin at <=100%; cap at 20 screen pixels above
        // that so adjacent port targets remain disjoint at every zoom.
        const float half = 10 * juce::jmin(1.0f, zoom);
        return juce::Rectangle<float>(pin.x - half, pin.y - half, half * 2, half * 2).contains(point);
    }
    VisualPin pinAt(juce::Point<float> point, bool output, bool includeStored = false) const {
        VisualPin nearest;
        float distance = std::numeric_limits<float>::infinity();
        for (auto it = graph.nodes.rbegin(); it != graph.nodes.rend(); ++it) {
            if (!nodeVisible(*it)) continue;
            const auto consider = [&](int pin) {
                const auto centre = toScreen(pinPoint(*it, pin, output));
                if (!pinHit(centre, point)) return;
                const auto d = centre.getDistanceFrom(point);
                if (d < distance) { nearest = {it->id, pin}; distance = d; }
            };
            const int count = output ? outputPins(*it) + int(includeStored && hasStoredPort(*it)) : inputs(*it);
            for (int pin = 0; pin < count; ++pin) consider(pin);
            if (canOwnWetPocket(*it)) consider(wetPin);
        }
        return nearest;
    }
    juce::Point<float> toScreen(juce::Point<float> p) const { return p * zoom + pan; }
    juce::Point<float> toWorld(juce::Point<float> p) const { return (p - pan) / zoom; }
    juce::Path cable(juce::Point<float> a, juce::Point<float> b) const {
        a = toScreen(a); b = toScreen(b);
        juce::Path p;
        p.startNewSubPath(a);
        if (usesRelayLayout() && b.x - a.x > 24.f) {
            const float middle = (a.x + b.x) * .5f;
            p.lineTo(middle, a.y);
            p.lineTo(middle, b.y);
            p.lineTo(b);
            return p.createPathWithRoundedCorners(5.f);
        }
        const float bend = juce::jmax(35.0f, std::abs(b.x - a.x) * 0.45f);
        p.cubicTo(a.x + bend, a.y, b.x - bend, b.y, b.x, b.y);
        return p;
    }
    juce::Path displayedCablePath(const DisplayLink& item) const {
        const auto& l = item.link;
        const auto from = visualPin(l.source, l.sourcePin), to = visualPin(l.destination, l.inputPin);
        const auto a = pinPoint(from, true), b = pinPoint(to, false);
        if (to.pin != wetPin || a.x < b.x) return cable(a, b);
        // Route a backward wet return below the two cards so it remains
        // distinguishable and editable even when it follows the send back.
        const auto start = toScreen(a), end = toScreen(b);
        const float y = toScreen({0.f, juce::jmax(nodeBounds(*node(from.id)).getBottom(),
                                                  nodeBounds(*node(to.id)).getBottom()) + 22.f}).y;
        const float offset = 18 * zoom;
        juce::Path path;
        path.startNewSubPath(start);
        path.cubicTo(start.x + offset * 2.f, start.y, start.x + offset * 2.f, y, start.x + offset, y);
        path.lineTo(end.x - offset, y);
        path.cubicTo(end.x - offset * 2.f, y, end.x - offset * 2.f, end.y, end.x, end.y);
        return path;
    }
    bool cableHit(const DisplayLink& item, juce::Point<float> point) const {
        const auto path = displayedCablePath(item);
        if (!path.getBounds().expanded(routingCableStyle::hit).contains(point)) return false;
        juce::Path hit;
        juce::PathStrokeType(routingCableStyle::hit, juce::PathStrokeType::mitered,
                             juce::PathStrokeType::butt).createStrokedPath(hit, path);
        return hit.contains(point);
    }
    struct SpliceTarget {
        int index = -1;
        bool allowed = false;
    };
    SpliceTarget spliceAt(juce::Point<float> point, Graph* result = nullptr) const {
        const auto* n = node(draggingNode);
        if (!n || !nodeVisible(*n) || !canvas.getLocalBounds().toFloat().contains(point)) return {};
        const bool eligible = inputs(*n) && outputPins(*n)
            && std::none_of(graph.links.begin(), graph.links.end(), [id = n->id](const auto& l) {
                return l.source == id || l.destination == id;
            });
        SpliceTarget rejected;
        for (int i = int(graph.links.size()) - 1; i >= 0; --i) {
            DisplayLink item;
            if (!displayLink(i, item) || !cableHit(item, point)) continue;
            if (!eligible) return {i, false};
            // Preserve valid-target priority where cables overlap.
            if (rejected.index < 0) rejected.index = i;
            const auto& l = item.link;
            auto candidate = graph;
            const RoutingLink in{l.source, n->id, 0, l.sourcePin}, out{n->id, l.destination, l.inputPin, 0};
            if (!prepareWetPinConnection(candidate, in) || !prepareWetPinConnection(candidate, out)) continue;
            eraseDisplayedLink(candidate, item);
            candidate.links.push_back(in);
            candidate.links.push_back(out);
            if (!RoutingExecutor::validate(candidate)) continue;
            if (result) *result = std::move(candidate);
            return {i, true};
        }
        return rejected;
    }
    void paintCanvas(juce::Graphics& g) {
        const auto latency = owner.getLatencyReadout();
        struct PaintMeasurement {
            WorkCounters& counters;
            double start = juce::Time::getMillisecondCounterHiRes();
            ~PaintMeasurement() { ++counters.canvasPaints; counters.canvasPaintMs += juce::Time::getMillisecondCounterHiRes() - start; }
        } measurement{workCounters};
        const auto clip = g.getClipBounds().toFloat();
        const auto paintedLinks = displayLinks();
        const auto inputConnections = [&](uint32_t id, int pin) {
            int count = 0;
            for (const auto& item : paintedLinks)
                if (item.link.destination == id && item.link.inputPin == pin) ++count;
            return count;
        };
        const auto theme = componentTheme(*this, neon);
        const auto palette = themePalette(theme);
        const bool grass = theme == Theme::grass;
        const bool relay = usesRelayLayout();
        const bool hasSidechain = sidechainAvailable();
        const auto sidechainAccent = sidechainColour();
        const juce::Graphics::ScopedSaveState canvasState(g);
        if (relay) {
            juce::Path corners;
            corners.addRoundedRectangle(canvas.getLocalBounds().toFloat(), 7.f);
            g.reduceClipRegion(corners);
        }
        if (themeDescriptor(theme).material == CanvasMaterial::pixelDirt)
            paintPixelDirt(g, canvas.getLocalBounds());
        else
            canvasBackground.paint(g, canvas.getLocalBounds(), grass ? palette.background : palette.inset,
                                   grass ? palette.secondary : palette.accent, fluidAnimationSeconds(canvas));
        const auto accent = palette.accent;
        g.setColour((grass ? palette.secondary : palette.border).withAlpha(.55f));
        const float step = 32 * zoom;
        const float originX = std::fmod(pan.x, step), originY = std::fmod(pan.y, step);
        const float firstX = originX + std::floor((clip.getX() - originX) / step) * step;
        const float firstY = originY + std::floor((clip.getY() - originY) / step) * step;
        if (relay) {
            g.setColour(palette.accent.withAlpha(.10f));
            const float band = 52.0f * zoom;
            const float laneOrigin = std::fmod(pan.y, band);
            for (float y = laneOrigin + std::floor((clip.getY() - laneOrigin) / band) * band; y < clip.getBottom(); y += band)
                g.fillRect(float(clip.getX()), y, float(clip.getWidth()), 1.f);
        } else {
            for (float x = firstX; x < clip.getRight(); x += step)
                for (float y = firstY; y < clip.getBottom(); y += step) g.fillRect(x, y, 1.0f, 1.0f);
        }
        for (const auto& item : paintedLinks) {
            const int i = item.index;
            if (i == rewiringLink) continue;
            const auto& l = item.link;
            auto* a = node(l.source); auto* b = node(l.destination);
            if (!a || !b) continue;
            const bool inactive = inactiveSource(l);
            const auto wireAccent = a->type == NodeType::sidechain ? sidechainAccent : a->wetOwner ? palette.secondary : accent;
            g.setColour(i == selectedLink ? palette.secondary
                : inactive ? (a->type == NodeType::sidechain ? sidechainAccent : palette.muted).withAlpha(.5f)
                           : wireAccent.withAlpha(.7f));
            const auto path = displayedCablePath(item);
            if (!clip.intersects(path.getBounds().expanded(5.0f))) { ++workCounters.cablesCulled; continue; }
            ++workCounters.cablesDrawn;
            const auto stroke = routingCableStyle::stroke(int(i) == selectedLink);
            if (inactive) {
                juce::Path dashed; const float lengths[]{5.0f, 4.0f};
                stroke.createDashedStroke(dashed, path, lengths, 2);
                g.fillPath(dashed);
            } else g.strokePath(path, stroke);
        }
        if (rewiringLink >= 0 && rewiringSource) {
            DisplayLink item;
            if (displayLink(rewiringLink, item)) {
                const auto& link = item.link;
                g.setColour(accent);
                g.strokePath(cable(toWorld(pointer), pinPoint(visualPin(link.destination, link.inputPin), false)), routingCableStyle::stroke());
            }
        } else if (connecting && node(connecting.id)) {
            g.setColour(accent);
            g.strokePath(cable(pinPoint(connecting, true), toWorld(pointer)), routingCableStyle::stroke());
        }
        const bool dimVoices = !doublesOn();
        for (const auto& n : graph.nodes) {
            if (!nodeVisible(n)) continue;
            const auto b = nodeBounds(n);
            const auto screen = juce::Rectangle<float>(toScreen(b.getTopLeft()), toScreen(b.getBottomRight()));
            if (!clip.intersects(screen.expanded(6.0f))) { ++workCounters.nodesCulled; continue; }
            ++workCounters.nodesDrawn;
            const bool sidechain = n.type == NodeType::sidechain;
            const bool blend = n.type == NodeType::sidechainBlend;
            const auto nodeAccent = sidechain || blend ? sidechainAccent : n.type == NodeType::voice
                ? (theme == Theme::device ? VoiceMonitor::voiceColour(size_t(juce::jlimit(0, 7, n.voiceSlot))) : palette.secondary)
                : accent;
            const bool dim = dimVoices && n.type == NodeType::voice && !owner.isVoiceReal(size_t(n.voiceSlot));
            juce::Graphics::ScopedSaveState chrome(g);
            if (dim) {
                g.reduceClipRegion(screen.getSmallestIntegerContainer().expanded(int(std::ceil(6 * zoom))));
                g.beginTransparencyLayer(inactiveVoiceAlpha);
            }
            if (!relay)
                nodeMaterials[n.id].paint(g, screen.toNearestInt(), palette.panel, sidechain || blend ? nodeAccent : accent,
                                          fluidAnimationSeconds(canvas), .65f, 24);
            g.addTransform(juce::AffineTransform::scale(zoom).translated(screen.getX(), screen.getY()));
            const auto face = juce::Rectangle<float>(0, 0, b.getWidth(), b.getHeight());
            if (relay) {
                const bool selected = n.id == selectedNode;
                paintRelaySurface(g, face, palette.panel, selected ? nodeAccent : palette.border, 7.f, selected ? 2.f : 1.f);
                g.setColour((n.type == NodeType::output ? palette.secondary : nodeAccent).withAlpha(.7f));
                g.fillRoundedRectangle(4.f, 8.f, 3.f, 14.f, 1.5f);
            } else {
                g.setColour(nodeAccent.withAlpha(0.14f));
                g.fillRect(face.withHeight(30));
                g.setColour(n.id == selectedNode ? nodeAccent : palette.border);
                g.drawRect(face, n.id == selectedNode ? 3.0f : 2.0f);
            }
            g.setColour((relay ? palette.border : nodeAccent).withAlpha(.55f));
            const float headerInset = relay ? 4.f : 0.f;
            g.fillRect(headerInset, 29.0f, face.getWidth() - 2.f * headerInset, 1.0f);
            g.setFont(themeFont(theme, 14.0f, juce::Font::bold));
            g.setColour(palette.text);
            auto heading = face.toNearestInt().reduced(relay ? 11 : 6, 0).withHeight(30);
            if (expandable(n)) {
                const auto button = expansionButton(n);
                const auto r = button.translated(-b.getX(), -b.getY());
                g.setColour(palette.inset);
                g.fillRect(r);
                g.setColour(nodeAccent);
                g.drawRect(r, 1.0f);
                g.drawText(isExpanded(n) ? "-" : "+", r, juce::Justification::centred);
                heading = heading.withTrimmedRight(24);
            }
            if (latency.showNodeReadouts) {
                const auto lane = heading.removeFromRight(58).reduced(3, 6);
                const int samples = latency.nodeSamples(n.id, n.type);
                const auto time = latency.milliseconds(samples);
                g.setColour(samples > 0 ? palette.text : palette.muted);
                g.setFont(typography::fit(themeFont(theme, 11.5f), time, lane));
                g.drawText(time, lane, juce::Justification::centredRight);
            }
            const auto title = nodeLabel(n);
            g.setFont(typography::fit(themeFont(theme, 14.f, juce::Font::bold), title, heading));
            g.setColour(sidechain ? sidechainAccent : palette.text);
            g.drawText(title, heading, juce::Justification::centredLeft);
            g.setFont(themeFont(theme, 12.5f));
            for (int pin = 0; pin < inputs(n); ++pin) {
                const auto p = pinPoint(n, pin, false) - b.getTopLeft();
                const int count = inputConnections(n.id, pin);
                const bool externalPin = blend && pin == 1;
                g.setColour(externalPin ? sidechainAccent.withAlpha(count > 0 || !hasSidechain ? 1.f : .65f)
                                         : count > 0 ? accent : palette.muted);
                if (relay) g.fillEllipse(p.x - 4.5f, p.y - 4.5f, 9.0f, 9.0f);
                else g.fillRect(p.x - 5, p.y - 5, 10.0f, 10.0f);
                g.setColour(externalPin ? sidechainAccent : palette.muted);
                const juce::String name = blend ? (externalPin ? sidechainLabel() : "Lead") : routingInput(n.type, pin).name;
                g.drawText(name + (count > 1 && !(externalPin && !hasSidechain) ? " x" + juce::String(count) : juce::String()), int(p.x + 9), int(p.y - 9), blend ? 102 : 76, 18, juce::Justification::centredLeft);
            }
            for (int pin = 0; pin < outputPins(n); ++pin) {
                const auto p = pinPoint(n, pin, true) - b.getTopLeft();
                const bool silent = n.type == NodeType::crossover && !effectEnabled(n) && pin > 0;
                g.setColour(silent ? palette.muted : nodeAccent);
                if (relay) g.fillEllipse(p.x - 4.5f, p.y - 4.5f, 9.0f, 9.0f);
                else g.fillRect(p.x - 5, p.y - 5, 10.0f, 10.0f);
                g.setColour(palette.muted);
                g.drawText(outputName(n, pin), int(p.x - 112), int(p.y - 8), 103, 16, juce::Justification::centredRight);
            }
            if (hasStoredPort(n)) {
                const auto p = pinPoint(n, 2, true) - b.getTopLeft();
                g.setColour(palette.muted);
                g.drawText("Stored #2 | silent", int(p.x - 164), int(p.y - 8), 155, 16, juce::Justification::centredRight);
            }
            if (canOwnWetPocket(n)) {
                for (bool output : {false, true}) {
                    const auto p = pinPoint(n, wetPin, output) - b.getTopLeft();
                    g.setColour(palette.secondary);
                    g.fillRect(p.x - 5, p.y - 5, 10.0f, 10.0f);
                    g.drawText(output ? "Wet Out" : "Wet Return", int(p.x + (output ? -87 : 9)), int(p.y - 9), 78, 18,
                               output ? juce::Justification::centredRight : juce::Justification::centredLeft);
                }
            }
            if (isEffect(n.type) && !effectEnabled(n)) {
                // Keep status out of the title lane, even on compact long names.
                const auto badge = juce::Rectangle<float>(face.getWidth() - 86, bodyTop(n) - 23, 80, 15);
                g.setColour(palette.inset); g.fillRect(badge);
                g.setColour(palette.muted); g.drawRect(badge, 1.0f);
                g.setFont(themeFont(theme, 12.0f));
                g.drawText("Bypassed", badge, juce::Justification::centred);
            }
            if (hasNodeCard(n)) {
                g.setColour(cardResize && cardResize->id == n.id ? nodeAccent : palette.muted);
                const auto corner = resizeGrip(face).getBottomRight().translated(-4, -4);
                for (float length : {6.0f, 11.0f})
                    g.drawLine(corner.x - length, corner.y, corner.x, corner.y - length, 1.5f);
            }
            if (dim) g.endTransparencyLayer();
        }
        DisplayLink splice;
        if (displayLink(spliceHighlight.index, splice)) {
            const auto path = displayedCablePath(splice);
            const auto colour = spliceHighlight.allowed ? palette.secondary : juce::Colour(0xffff797e);
            const auto stroke = [&](float width, juce::Colour tint) {
                g.setColour(tint);
                g.strokePath(path, juce::PathStrokeType(width, juce::PathStrokeType::curved,
                                                       juce::PathStrokeType::rounded));
            };
            stroke(15.0f, colour.withAlpha(.10f));
            stroke(12.0f, colour.withAlpha(.22f));
            stroke(9.0f, colour);
            stroke(6.0f, palette.background);
            stroke(3.0f, colour);
        }
    }
    void canvasDown(const juce::MouseEvent& e) {
        pointer = e.position; dragStart = e.position; startPan = pan;
        cancelCanvasGesture();
        const auto world = toWorld(e.position);
        if (e.mods.isMiddleButtonDown() || e.mods.isAltDown()) { panning = true; return; }
        const auto pickEnd = [&](VisualPin pin, bool sourceEnd) {
            if (!pin) return false;
            const auto tryLink = [&](int index) {
                DisplayLink item;
                if (!displayLink(index, item)) return false;
                const auto& link = item.link;
                const auto end = sourceEnd ? visualPin(link.source, link.sourcePin) : visualPin(link.destination, link.inputPin);
                if (!(end == pin)) return false;
                rewiringLink = selectedLink = index; rewiringSource = sourceEnd; selectedNode = 0;
                if (!sourceEnd) connecting = visualPin(link.source, link.sourcePin);
                rebuildInspector(); canvas.repaint(); return true;
            };
            if (tryLink(selectedLink)) return true;
            for (int i = int(graph.links.size()) - 1; i >= 0; --i) if (tryLink(i)) return true;
            return false;
        };
        // Output drags move destinations; Ctrl/Command moves a selected/last source.
        if (!e.mods.isPopupMenu()) {
            if ((e.mods.isCtrlDown() || e.mods.isCommandDown()) && pickEnd(pinAt(e.position, true, true), true)) return;
            const auto input = pinAt(e.position, false), output = pinAt(e.position, true);
            if (input && (!output || toScreen(pinPoint(input, false)).getDistanceFrom(e.position)
                                      <= toScreen(pinPoint(output, true)).getDistanceFrom(e.position))) {
                if (pickEnd(input, false)) return;
            }
            if (output) {
                connecting = output; selectedNode = output.id; selectedLink = -1;
                rebuildInspector(); canvas.repaint(); return;
            }
        }
        for (auto it = graph.nodes.rbegin(); it != graph.nodes.rend(); ++it) {
            if (!nodeVisible(*it)) continue;
            if (!e.mods.isPopupMenu() && expandable(*it) && expansionButton(*it).contains(world)) {
                toggleExpanded(*it); return;
            }
            const auto bounds = nodeBounds(*it);
            if (bounds.contains(world)) {
                if (e.mods.isLeftButtonDown() && !e.mods.isPopupMenu() && hasNodeCard(*it) && resizeGrip(bounds).contains(world)) {
                    const auto size = bodySize(*it);
                    cardResize = CardResize{it->id, size, size, zoom};
                    updateCanvasCursor(e.position); canvas.repaint(); return;
                }
                selectedNode = it->id; selectedLink = -1;
                if (!e.mods.isPopupMenu()) {
                    draggingNode = it->id; startNode = positions[it->id]; dragBefore = state(); dragBefore.layoutOnly = true;
                }
                rebuildInspector(); canvas.repaint();
                if (e.mods.isPopupMenu()) showNodeMenu();
                return;
            }
        }
        selectedNode = 0; selectedLink = -1;
        for (int i = int(graph.links.size()) - 1; i >= 0; --i) {
            DisplayLink item;
            if (displayLink(i, item) && cableHit(item, e.position)) { selectedLink = i; break; }
        }
        panning = selectedLink < 0;
        rebuildInspector(); canvas.repaint();
        if (e.mods.isPopupMenu()) { panning = false; showAddMenu(true); }
    }
    void canvasDrag(const juce::MouseEvent& e) {
        pointer = e.position;
        if (cardResize) { previewCardResize(e.position); return; }
        if (draggingNode) {
            nodeDragMoved |= e.position.getDistanceFrom(dragStart) > 2;
            positions[draggingNode] = startNode + (e.position - dragStart) / zoom;
            spliceHighlight = nodeDragMoved ? spliceAt(pointer) : SpliceTarget{};
        } else if (panning) pan = startPan + e.position - dragStart;
        syncNodeCards(); canvas.repaint();
    }
    // A visual wet pin can exist without any graph endpoints. Map both pins
    // lazily on a candidate graph; never publish a half-created wet path.
    static uint32_t realPinId(Graph& target, VisualPin pin, bool output, bool create) {
        if (pin.pin != wetPin) return pin.id;
        const auto findBoundary = [&](NodeType type) -> uint32_t {
            for (const auto& n : target.nodes) if (n.wetOwner == pin.id && n.type == type) return n.id;
            return 0;
        };
        const auto in = findBoundary(NodeType::wetInput), out = findBoundary(NodeType::wetOutput);
        if (in && out) return output ? in : out;
        if (!create || in || out || target.nodes.size() + 2 > size_t(RoutingExecutor::maxNodes)) return 0;
        // A bounded legacy migration may have left an implicit child in place.
        // Do not overwrite its signal path by creating empty endpoints.
        if (std::any_of(target.nodes.begin(), target.nodes.end(), [&](const auto& n) { return n.wetOwner == pin.id; })) return 0;
        const auto wetOut = wetBoundaryId(pin.id, false), wetReturn = wetBoundaryId(pin.id, true);
        if (std::any_of(target.nodes.begin(), target.nodes.end(), [&](const auto& n) { return n.id == wetOut || n.id == wetReturn; })) return 0;
        RoutingNode send{wetOut, NodeType::wetInput}, receive{wetReturn, NodeType::wetOutput};
        send.wetOwner = receive.wetOwner = pin.id;
        target.nodes.push_back(send); target.nodes.push_back(receive);
        return output ? wetOut : wetReturn;
    }
    void finishCableEdit(juce::Point<float> point) {
        auto candidate = graph;
        DisplayLink old;
        const bool rewire = rewiringLink >= 0;
        if (rewire && !displayLink(rewiringLink, old)) return;
        const auto drop = pinAt(point, rewiringSource);
        const auto source = rewiringSource ? drop : connecting;
        const auto destination = rewiringSource ? visualPin(old.link.destination, old.link.inputPin) : drop;
        if (drop) {
            const RoutingLink link{realPinId(candidate, source, true, true), realPinId(candidate, destination, false, true),
                                   destination.pin == wetPin ? 0 : destination.pin, source.pin == wetPin ? 0 : source.pin};
            if (!link.source || !link.destination) {
                error = "No routing capacity for this wet path's endpoints"; showStatus(); return;
            }
            // Check ownership against existing wiring before removing any links:
            // an edit must not claim a still-connected main chain by replacing its cable.
            const auto prepared = prepareWetPinConnection(candidate, link);
            if (!prepared) { error = juce::String(prepared.message); showStatus(); return; }
            if (rewire) clearOutput(candidate, old.link.source, old.link.sourcePin);
            clearOutput(candidate, link.source, link.sourcePin);
            candidate.links.push_back(link);
        } else if (rewire) {
            eraseDisplayedLink(candidate, old);
        } else {
            const auto realId = realPinId(candidate, source, true, false);
            const int pin = source.pin == wetPin ? 0 : source.pin;
            clearOutput(candidate, realId, pin);
            if (candidate.links.size() == graph.links.size()) return;
        }
        releaseDetachedWetNodes(candidate);
        const auto validation = RoutingExecutor::validate(candidate);
        if (!validation) { error = juce::String(validation.message); showStatus(); return; }
        auto previousRedo = std::move(redoStates);
        remember(); graph = std::move(candidate); selectedLink = -1; rewiringLink = -1;
        if (!publish()) redoStates = std::move(previousRedo);
    }
    void canvasUp(const juce::MouseEvent& e) {
        if (stateRevision() != lastStateRevision) {
            cancelCanvasGesture(); refreshGraphFromOwner(); return;
        }
        if (cardResize) {
            // Do not commit the preview over a host graph/layout change mid-gesture.
            refreshGraphFromOwner();
            if (!cardResize) return;
            previewCardResize(e.position);
            if (cardResize && cardResize->size != cardResize->start) {
                rememberLayout();
                cardSizes[cardResize->id] = cardResize->size;
                saveLayout(); updateButtons();
            }
            cancelCardResize(); updateCanvasCursor(e.position); canvas.repaint(); return;
        }
        const bool cableEdit = bool(connecting) || rewiringLink >= 0;
        if (cableEdit && e.position.getDistanceFrom(dragStart) > 2) finishCableEdit(e.position);
        bool spliced = false;
        bool saveCanvasLayout = !cableEdit;
        if (draggingNode && nodeDragMoved && e.position.getDistanceFrom(dragStart) > 2) {
            positions[draggingNode] = startNode + (e.position - dragStart) / zoom;
            Graph candidate;
            const auto target = spliceAt(e.position, &candidate);
            if (target.allowed) {
                graph = std::move(candidate);
                spliceHighlight = {};
                spliced = publish(false);
            }
            if (target.index < 0 || spliced) {
                if (const auto* n = node(draggingNode); n && isExpanded(*n))
                    expandedPositions[draggingNode] = positions[draggingNode];
                dragBefore.layoutOnly = !spliced;
                undoStates.push_back(std::move(dragBefore)); limitHistory(); redoStates.clear(); updateButtons();
            } else {
                positions[draggingNode] = startNode;
                // Only resave if publication was attempted and persisted the preview position.
                saveCanvasLayout = target.allowed;
            }
        } else if (draggingNode) positions[draggingNode] = startNode;
        if (saveCanvasLayout && !spliced) saveLayout();
        if (draggingNode && !spliced) syncNodeCards();
        cancelCanvasGesture();
        if (cableEdit || spliced) rebuildInspector();
        canvas.repaint();
    }
    void cancelCanvasGesture() {
        cancelCardResize();
       #if JUCE_WINDOWS
        if (const auto it = nodeCards.find(draggingNode); it != nodeCards.end())
            it->second->setRoutingDragPreview(false);
       #endif
        connecting = {}; draggingNode = 0; rewiringLink = -1; rewiringSource = false; panning = false;
        nodeDragMoved = false; spliceHighlight = {};
    }
    void zoomAt(juce::Point<float> point, float factor) {
        if (cardResize) return;
        const auto world = toWorld(point);
        zoom = juce::jlimit(0.35f, 1.8f, zoom * factor);
        pan = point - world * zoom; saveLayout(); syncNodeCards(); canvas.repaint();
    }
    void fitGraph() {
        juce::Rectangle<float> bounds;
        for (const auto& n : graph.nodes) if (nodeVisible(n)) bounds = bounds.getUnion(nodeBounds(n));
        if (bounds.isEmpty()) return;
        zoom = juce::jlimit(0.35f, 1.5f, juce::jmin(float(canvas.getWidth() - 40) / bounds.getWidth(), float(canvas.getHeight() - 40) / bounds.getHeight()));
        pan = canvas.getLocalBounds().getCentre().toFloat() - bounds.getCentre() * zoom;
        saveLayout(); syncNodeCards(); canvas.repaint();
    }
    juce::ValueTree layout() const {
        auto tree = owner.getRoutingLayout().createCopy();
        if (!tree.isValid()) tree = juce::ValueTree("RoutingLayout");
        for (int i = tree.getNumChildren(); --i >= 0;) if (tree.getChild(i).hasType("NODE")) tree.removeChild(i, nullptr);
        tree.setProperty("inspectorVisible", inspectorVisible, nullptr);
        tree.setProperty("inspectorWidth", desiredInspectorWidth, nullptr);
        tree.setProperty("modulationHeight", desiredModulationHeight, nullptr);
        tree.setProperty("modulationVisible", modulationVisible, nullptr);

        tree.setProperty("inlineWetPins", true, nullptr);
        tree.setProperty("selectedNode", int(selectedNode), nullptr);
        tree.setProperty("selectedModulator", int(selectedModulator), nullptr);
        if (const auto* n = node(selectedNode); n && (n->type == NodeType::voice || n->type == NodeType::lead))
            tree.setProperty("selectedVoiceSlot", n->type == NodeType::lead ? -1 : int(n->voiceSlot), nullptr);
        tree.setProperty("zoom", zoom, nullptr);
        tree.setProperty("panX", pan.x, nullptr); tree.setProperty("panY", pan.y, nullptr);
        for (const auto& p : positions) {
            juce::ValueTree child("NODE"); child.setProperty("id", int(p.first), nullptr);
            child.setProperty("x", p.second.x, nullptr); child.setProperty("y", p.second.y, nullptr);
            const auto* n = node(p.first);
            const bool open = n && isExpanded(*n);
            child.setProperty("expanded", open, nullptr);
            if (const auto it = cardSizes.find(p.first); it != cardSizes.end()) {
                child.setProperty("bodyWidth", it->second.x, nullptr);
                child.setProperty("bodyHeight", it->second.y, nullptr);
            }

            const auto writePosition = [&](const auto& saved, const char* x, const char* y, bool active) {
                const auto it = saved.find(p.first);
                if (active || it != saved.end()) {
                    const auto point = active ? p.second : it->second;
                    child.setProperty(x, point.x, nullptr); child.setProperty(y, point.y, nullptr);
                }
            };
            writePosition(compactPositions, "compactX", "compactY", !open);
            writePosition(expandedPositions, "expandedX", "expandedY", open);

                        if (const auto alias = names.find(p.first); alias != names.end()) child.setProperty("name", alias->second, nullptr);
                        tree.addChild(child, -1, nullptr);
        }
        return tree;
    }
    void loadLayout(const juce::ValueTree& tree, bool restorePanelSizes = true) {
        // Divider preferences are independent of graph undo/redo snapshots.
        if (restorePanelSizes) {
            desiredInspectorWidth = juce::jlimit(320, 480, int(tree.getProperty("inspectorWidth", 320)));
            desiredModulationHeight = juce::jlimit(160, 480, int(tree.getProperty("modulationHeight", ModulationPanel::preferredHeight)));
        }
        cancelCardResize();
        positions.clear(); compactPositions.clear(); expandedPositions.clear(); expanded.clear(); cardSizes.clear(); names.clear();
        inspectorVisible = bool(tree.getProperty("inspectorVisible", true));
        modulationVisible = bool(tree.getProperty("modulationVisible", true));
        selectedNode = uint32_t(int(tree.getProperty("selectedNode", 0)));
        selectedModulator = uint32_t(int(tree.getProperty("selectedModulator", 0)));
        const int voice = int(tree.getProperty("selectedVoiceSlot", -2));
        if (voice != lastSelectedVoiceSlot && voice >= -1 && voice < 8) {
            // On reopen retain a saved FX/mixer selection alongside the modulator.
            // A subsequent Stack-card selection still reveals that voice here.
            const bool revealVoice = lastSelectedVoiceSlot != -2 || !node(selectedNode);
            lastSelectedVoiceSlot = voice;
            if (revealVoice) for (const auto& n : graph.nodes)
                if ((voice == -1 && n.type == NodeType::lead) || (n.type == NodeType::voice && int(n.voiceSlot) == voice)) selectedNode = n.id;
        }
        auto savedZoom = juce::jlimit(0.35f, 1.8f, float(tree.getProperty("zoom", 0.72f)));
        juce::Point<float> savedPan {float(tree.getProperty("panX", 20.0f)), float(tree.getProperty("panY", 18.0f))};
        if (!std::isfinite(savedZoom)) savedZoom = 0.72f;
        if (!std::isfinite(savedPan.x) || !std::isfinite(savedPan.y)) savedPan = {20, 18};
        zoom = savedZoom; pan = savedPan;
        const bool inlineWetPins = bool(tree.getProperty("inlineWetPins", false));
        for (const auto& c : tree) {
            if (!c.hasType("NODE")) continue;
            const int id = int(c.getProperty("id"));
            const float x = float(c.getProperty("x")), y = float(c.getProperty("y"));
            if (id > 0 && std::isfinite(x) && std::isfinite(y)) {
                const auto key = std::uint32_t(id);
                const auto* n = node(key);
                if (n && isWetBoundary(n->type)) continue;
                expanded[key] = bool(c.getProperty("expanded", false));
                const float width = float(c.getProperty("bodyWidth", 0)), height = float(c.getProperty("bodyHeight", 0));
                if (n && (expandable(*n) || n->type == NodeType::sidechainBlend)
                    && std::isfinite(width) && std::isfinite(height) && width > 0 && height > 0)
                    cardSizes[key] = constrainBodySize(*n, {width, height});
                const auto alias = c.getProperty("name").toString().trim().substring(0, 48);
                if (alias.isNotEmpty()) names[key] = alias;
                // Old pocket coordinates used a separate origin and can cover main cards.
                if (!inlineWetPins && n && n->wetOwner) continue;
                const auto readPosition = [&](auto& saved, const char* px, const char* py) {
                    const float sx = float(c.getProperty(px)), sy = float(c.getProperty(py));
                    if (c.hasProperty(px) && c.hasProperty(py) && std::isfinite(sx) && std::isfinite(sy)) saved[key] = {sx, sy};
                };
                readPosition(compactPositions, "compactX", "compactY");
                readPosition(expandedPositions, "expandedX", "expandedY");

                auto& active = expanded[key] ? expandedPositions : compactPositions;
                if (active.count(key) == 0) active[key] = {x, y};
                if (compactPositions.count(key) == 0) compactPositions[key] = {x, y};
                positions[key] = active[key];
            }
        }

        resized();
    }

    void ensurePositions() {
        int extra = 0;
        for (const auto& n : graph.nodes) if (!n.wetOwner && positions.count(n.id) == 0) {
            juce::Point<float> p;
            switch (n.type) {
            case NodeType::lead: p = {24, 20}; break;
            case NodeType::sidechain:
            case NodeType::sidechainBlend: continue;
            case NodeType::voice: p = {24, 100.0f + float(n.voiceSlot * 70)}; break;
            case NodeType::wetInput:
            case NodeType::wetOutput: continue;
            case NodeType::sum: p = {}; break;
            case NodeType::mix: p = {490, 30}; break;
            case NodeType::chorale:
            case NodeType::waveshaper:
            case NodeType::equalizer:
            case NodeType::spatialEq:
            case NodeType::crossover:
            case NodeType::delay:
            case NodeType::reverb:
            case NodeType::compressor:
            case NodeType::bitcrusher:
            case NodeType::granular:
            case NodeType::convolution:
            case NodeType::saturator:
            case NodeType::tune: case NodeType::vocalGlitch:
            case NodeType::spectralMorph:
            case NodeType::harmonics:
            case NodeType::gain:
            case NodeType::stereo:
            case NodeType::gate:
            case NodeType::xpFilter:
            case NodeType::autoLevel:
            case NodeType::synthFilter: p = {710, 30}; break;
            case NodeType::splitter: p = {710, 130}; break;
            case NodeType::output: p = {930, n.id == 16 ? 190.0f : n.id == 17 ? 350.0f : 30.0f}; break;
            }
            if (n.id >= 100) p = {270.0f + float(extra % 3) * 220, 460.0f + float(extra / 3) * 140};
            positions[n.id] = compactPositions[n.id] = p; ++extra;
        }
        for (const auto& n : graph.nodes) if (n.wetOwner && !isWetBoundary(n.type) && !positions.count(n.id)) {
            const auto* parent = node(n.wetOwner);
            if (!parent) continue;
            const auto anchor = nodeBounds(*parent).getBottomLeft().translated(0, 24);
            const auto card = nodeBounds(n);
            std::vector<juce::Rectangle<float>> obstacles;
            for (const auto& other : graph.nodes)
                if (nodeVisible(other) && positions.count(other.id)) obstacles.push_back(nodeBounds(other));
            const float left = juce::jmin(0.f, anchor.x);
            auto& saved = isExpanded(n) ? expandedPositions : compactPositions;
            positions[n.id] = saved[n.id] = packedPosition(card, obstacles,
                left, juce::jmax(1200.f, anchor.x - left + card.getWidth()), anchor, false);
            if (!compactPositions.count(n.id)) compactPositions[n.id] = positions[n.id];
        }
        // Older layouts may already place every other machine. Fit only the new
        // sidechain cards around those bounds rather than shifting saved cards.
        for (const auto type : {NodeType::sidechain, NodeType::sidechainBlend}) {
            for (const auto& n : graph.nodes) if (n.type == type && !positions.count(n.id)) {
                std::vector<juce::Rectangle<float>> obstacles;
                juce::Point<float> anchor = type == NodeType::sidechain ? juce::Point<float>{24, 100}
                                                                      : juce::Point<float>{244, 20};
                const auto card = nodeBounds(n);
                float left = anchor.x, right = anchor.x + card.getWidth();
                for (const auto& other : graph.nodes) if (positions.count(other.id) && nodeVisible(other)) {
                    const auto bounds = nodeBounds(other);
                    obstacles.push_back(bounds);
                    left = juce::jmin(left, bounds.getX());
                    right = juce::jmax(right, bounds.getRight());
                    if (type == NodeType::sidechain && other.type == NodeType::voice)
                        anchor.y = juce::jmax(anchor.y, bounds.getBottom() + 6.f);
                }
                positions[n.id] = compactPositions[n.id] = packedPosition(card, obstacles, left, right - left, anchor, false);
            }
        }
    }
    void saveLayout() {
        const auto saved = layout();
        owner.setRoutingLayout(saved);
        lastLayoutSignature = saved.toXmlString();
    }
    uint64_t stateRevision() const {
        const std::lock_guard<std::recursive_mutex> lock(owner.controlMutex);
        return owner.routingStateRevision;
    }
    EditState state() const {
        const std::lock_guard<std::recursive_mutex> lock(owner.controlMutex);
        EditState result{owner.getRoutingGraph(), layout(), {}};
        result.routingStateRevision = owner.routingStateRevision;
        result.modulationAssignments = owner.getModulationState().assignments;
        for (size_t slot = 0; slot < 16; ++slot)
            for (size_t field = 0; field < 3; ++field)
                if (const auto* p = owner.parameters.getRawParameterValue(fxParameterId(slot, field))) result.fxValues[slot][field] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            for (size_t field = 0; field < toneParametersPerSlot; ++field)
                if (const auto* p = owner.parameters.getRawParameterValue(parameterIds[toneParameterIndex(slot, field)]))
                    result.toneValues[slot - 1][field] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            for (size_t field = 0; field < 2; ++field)
                if (const auto* p = owner.parameters.getRawParameterValue(parameterIds[waveExtraParameterStart + (slot - 1) * 2 + field]))
                    result.waveValues[slot - 1][field] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            if (const auto* p = owner.parameters.getRawParameterValue(toneParameterId(slot, "WaveQuality")))
                result.qualityValues[slot - 1] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            if (const auto* p = owner.parameters.getRawParameterValue(toneParameterId(slot, "WaveLevelMatch")))
                result.levelMatchValues[slot - 1] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            for (size_t field = 0; field < creativeParameterCount; ++field)
                if (const auto* p = owner.parameters.getRawParameterValue(parameterIds[creativeParameterIndex(slot, field)]))
                    result.creativeValues[slot - 1][field] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            for (size_t field = 0; field < utilityParameterCount; ++field)
                if (const auto* p = owner.parameters.getRawParameterValue(utilityParameterId(slot, field)))
                    result.utilityValues[slot - 1][field] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            for (size_t field = 0; field < harmonicsParameterCount; ++field)
                if (const auto* p = owner.parameters.getRawParameterValue(harmonicsParameterId(slot, field)))
                    result.harmonicsValues[slot - 1][field] = p->load();
        for (size_t slot = 1; slot < 16; ++slot)
            result.crossoverSlopeValues[slot - 1] = owner.values[crossoverSlopeParameterStart + slot - 1]->load();
        for (const auto& node : result.graph.nodes) if (node.type == NodeType::spatialEq) {
            const auto slot = size_t(routingFxSlot(node.id));
            const auto first = spatialEqParameterIndex(slot, 0, 0);
            for (size_t field = 0; field < spatialEqParametersPerSlot; ++field)
                result.spatialEqValues[first - spatialEqParameterStart + field] = owner.values[first + field]->load();
            for (size_t band = 0; band < SpatialEqSettings::bandCount; ++band) {
                const auto index = spatialEqSlopeParameterIndex(slot, band);
                result.spatialEqSlopeValues[index - spatialEqSlopeParameterStart] = owner.values[index]->load();
                for (size_t field = 0; field < spatialEqDynamicFieldsPerBand; ++field) {
                    const auto dynamicIndex = spatialEqDynamicParameterIndex(slot, band, field);
                    result.spatialEqDynamicValues[dynamicIndex - spatialEqDynamicParameterStart] = owner.values[dynamicIndex]->load();
                }
            }
        }
        return result;
    }
    void limitHistory() { if (undoStates.size() > 80) undoStates.erase(undoStates.begin()); }
    void remember(unsigned fxOnMask = 0) {
        auto saved = state(); saved.fxOnUndoMask = fxOnMask;
        undoStates.push_back(std::move(saved)); limitHistory(); redoStates.clear();
    }
    static bool ownsModulationTarget(const RoutingNode& n, const juce::String& target) {
        if (n.type == NodeType::mix)
            return target == (n.mainControls ? juce::String("double") : localMixParameterId(n.id));
        if (!isEffect(n.type)) return false;
        const int slot = routingFxSlot(n.id);
        if (slot < 0) return false;
        const auto prefix = slot == 0 ? juce::String("chorale") : "fx" + juce::String(slot);
        if (!target.startsWith(prefix)) return false;
        if (slot == 0) return true;
        const auto suffix = target.substring(prefix.length());
        // fx1 must not claim fx10..fx15's assignments.
        return !suffix.isEmpty() && !juce::CharacterFunctions::isDigit(suffix[0]);
    }
    void stepHistory(std::vector<EditState>& from, std::vector<EditState>& to) {
        if (from.empty()) return;
        auto current = state();
        const auto s = from.back();
        if (s.routingStateRevision != current.routingStateRevision) {
            undoStates.clear(); redoStates.clear();
            error = "The patch has been reloaded; its previous Routing history cannot be applied.";
            showStatus(); return;
        }
        auto modulation = owner.getModulationState();
        bool restoreModulation = false;
        if (!s.layoutOnly && !s.parameterEdit) {
            const auto survives = [](const RoutingNode& n, const Graph& other) {
                return std::any_of(other.nodes.begin(), other.nodes.end(), [&](const RoutingNode& candidate) {
                    return candidate.id == n.id && candidate.type == n.type;
                });
            };
            const auto restoredTarget = [&](const juce::String& target) {
                return std::any_of(s.graph.nodes.begin(), s.graph.nodes.end(), [&](const RoutingNode& n) {
                    return !survives(n, current.graph) && ownsModulationTarget(n, target);
                });
            };
            const auto affectedTarget = [&](const juce::String& target) {
                return restoredTarget(target) || std::any_of(current.graph.nodes.begin(), current.graph.nodes.end(), [&](const RoutingNode& n) {
                    return !survives(n, s.graph) && ownsModulationTarget(n, target);
                });
            };
            // Replace mappings only for lifecycle-changing identities, never the
            // entire old modulation state: surviving maps and sources stay live.
            auto& assignments = modulation.assignments;
            assignments.erase(std::remove_if(assignments.begin(), assignments.end(), [&](const Assignment& a) {
                return affectedTarget(a.targetParameterId);
            }), assignments.end());
            restoreModulation = assignments.size() != current.modulationAssignments.size();
            for (const auto& a : s.modulationAssignments) {
                if (!restoredTarget(a.targetParameterId)) continue;
                if (std::none_of(modulation.modulators.begin(), modulation.modulators.end(), [&](const Modulator& m) {
                    return m.id == a.modulatorId;
                })) continue; // Deleting a source independently must not resurrect it.
                assignments.push_back(a); restoreModulation = true;
            }
            if (assignments.size() > ModulationBackend::maxAssignments) {
                error = "Undo/Redo needs more modulation assignment capacity; remove an assignment and retry.";
                showStatus(); return; // Leave graph and both history stacks untouched.
            }
        }
        from.pop_back();
        current.fxOnUndoMask = s.fxOnUndoMask;
        current.fxMixUndoMask = s.fxMixUndoMask;
        current.bandCountUndoMask = s.bandCountUndoMask;
        current.creativeUndoMasks = s.creativeUndoMasks;
        current.utilityUndoMasks = s.utilityUndoMasks;
        current.parameterEdit = s.parameterEdit;
        current.layoutOnly = s.layoutOnly;
        to.push_back(current);
        if (s.layoutOnly) {
            // A layout snapshot must not publish, replay parameters or replace
            // the live graph (which may have advanced through host automation).
            loadLayout(s.layout, false); ensurePositions(); saveLayout();
            rebuildInspector(); syncNodeCards(); updateButtons(); canvas.repaint(); return;
        }
        if (!s.parameterEdit) {
            graph = s.graph; loadLayout(s.layout, false); selectedNode = 0; selectedLink = -1;
            if (!publish(false, &s.routingStateRevision, s.bandCountUndoMask)) { from.push_back(s); to.pop_back(); rebuildInspector(); return; }
        }
        for (size_t slot = 0; slot < 16; ++slot) {
            const auto id = slot == 0 ? 12u : unsigned(slot + 99);
            const auto findFx = [id](const Graph& g) -> const RoutingNode* {
                for (const auto& n : g.nodes) if (n.id == id && isEffect(n.type)) return &n;
                return nullptr;
            };
            const auto* before = findFx(current.graph);
            const auto* after = findFx(s.parameterEdit ? current.graph : s.graph);
            const bool lifecycleChange = (!before != !after) || (before && after && before->type != after->type);
            // Cable/position undo must not rewind unrelated host automation.
            for (size_t field = 0; field < 3; ++field) {
                const bool changed = lifecycleChange || (field == 0 && (s.fxOnUndoMask & (1u << slot)))
                    || (field == 1 && (s.fxMixUndoMask & (1u << slot)));
                if (!changed) continue;
                const auto parameter = fxParameterId(slot, field);
                if (const auto* p = owner.parameters.getRawParameterValue(parameter); p && p->load() != s.fxValues[slot][field])
                    setParameter(parameter, s.fxValues[slot][field]);
            }
            if (slot > 0) {
                for (size_t field = 0; field < creativeParameterCount; ++field)
                    if (lifecycleChange || s.creativeUndoMasks[slot - 1].test(field))
                        setParameter(parameterIds[creativeParameterIndex(slot, field)], s.creativeValues[slot - 1][field]);
                                        for (size_t field = 0; field < utilityParameterCount; ++field)
                                            if (lifecycleChange || (s.utilityUndoMasks[slot - 1] & (std::uint64_t(1) << field)))
                                                setParameter(utilityParameterId(slot, field), s.utilityValues[slot - 1][field]);
            }
            if (slot > 0 && lifecycleChange) {
                for (size_t field = 0; field < harmonicsParameterCount; ++field)
                    setParameter(harmonicsParameterId(slot, field), s.harmonicsValues[slot - 1][field]);
                if (after && after->type == NodeType::crossover)
                    setParameter(crossoverSlopeParameterId(slot), s.crossoverSlopeValues[slot - 1]);
                if (after && after->type == NodeType::spatialEq) {
                    const auto first = spatialEqParameterIndex(slot, 0, 0);
                    for (size_t field = 0; field < spatialEqParametersPerSlot; ++field)
                        setParameter(parameterIds[first + field], s.spatialEqValues[first - spatialEqParameterStart + field]);
                    for (size_t band = 0; band < SpatialEqSettings::bandCount; ++band) {
                        const auto index = spatialEqSlopeParameterIndex(slot, band);
                        setParameter(parameterIds[index], s.spatialEqSlopeValues[index - spatialEqSlopeParameterStart]);
                        for (size_t field = 0; field < spatialEqDynamicFieldsPerBand; ++field) {
                            const auto dynamicIndex = spatialEqDynamicParameterIndex(slot, band, field);
                            setParameter(parameterIds[dynamicIndex], s.spatialEqDynamicValues[dynamicIndex - spatialEqDynamicParameterStart]);
                        }
                    }
                }
                for (size_t field = 0; field < toneParametersPerSlot; ++field)
                    setParameter(parameterIds[toneParameterIndex(slot, field)], s.toneValues[slot - 1][field]);
                for (size_t field = 0; field < 2; ++field)
                    setParameter(parameterIds[waveExtraParameterStart + (slot - 1) * 2 + field], s.waveValues[slot - 1][field]);
                setParameter(toneParameterId(slot, "WaveQuality"), s.qualityValues[slot - 1]);
                setParameter(toneParameterId(slot, "WaveLevelMatch"), s.levelMatchValues[slot - 1]);
            }
        }
        // publish() retires the departing identity's maps. Restore only after
        // graph acceptance, so a replacement cannot inherit the outgoing maps.
        if (restoreModulation && !owner.setModulationState(modulation, error)) showStatus();
        graph = readCanvasGraph(); lastSignature = signature(graph);
        rebuildInspector();
    }

    void showStatus() {
        status.setText(error.isNotEmpty() ? "EDIT REJECTED  /  " + error
                        + (owner.routingRestartPending() ? "  /  APPLYING ROUTING: host reactivation requested."
                                                         : "  /  Visible cables remain the running routing.")
            : owner.routingRestartPending()
                ? "APPLYING ROUTING / Host reactivation requested for latency alignment. Current audio stays active until the host applies it."
                : "LIVE ROUTING  /  Automatic gain compensation at merges. Unconnected inputs and Output are silent.", juce::dontSendNotification);
        status.setTooltip(status.getText());
        status.setColour(juce::Label::textColourId, error.isEmpty() ? themePalette(*this, neon).secondary : themePalette(*this, neon).accent);
        updateButtons();
    }
    bool publish(bool discardUndoOnReject = true, const uint64_t* historyRevision = nullptr, unsigned bandCountEdits = 0) {
        // Parameter-bound mixers follow current base automation on cable edits;
        // stale node copies must never rewind a knob or rebuild while dragging.
        const auto current = owner.getRoutingGraph();
        for (auto& n : graph.nodes)
            for (const auto& old : current.nodes) if (old.id == n.id && old.type == n.type) {
                if (mixUsesHostParameter(n)) n.mix = old.mix;
                if (isEffect(n.type)) {
                    // All effect edits are host-bound (including bypass below).
                    // Topology/history snapshots must not replay old bases into
                    // unchanged machine identities. Lifecycle undo restores its
                    // parameter arrays explicitly after graph acceptance.
                    const auto wetOwner = n.wetOwner;
                    const auto bandCount = n.bandCount;
                    n = old;
                    n.wetOwner = wetOwner;
                    // A rack mode edit swaps cables and band count as one undoable change.
                    if (n.type == NodeType::crossover)
                        if (const int slot = fxSlot(n); slot > 0 && (bandCountEdits & (1u << slot))) n.bandCount = bandCount;
                }
                break;
            }
        juce::String problem;
        const bool accepted = owner.setRoutingGraphImpl(graph, problem, historyRevision);
        error = problem;
        graph = readCanvasGraph();
        ensurePositions();
        validateSelection();
        if (!accepted) {
            selectedLink = -1;
            if (!node(selectedNode)) selectedNode = 0;
            if (discardUndoOnReject && !undoStates.empty()) undoStates.pop_back();
        }
        lastSignature = signature(graph);
        lastPortSignature = portSignature();
        saveLayout(); showStatus(); syncNodeCards(); canvas.repaint();
        return accepted;
    }
    void updateButtons() {
        refreshDeviceCatalog();
        undo.setEnabled(!undoStates.empty()); redo.setEnabled(!redoStates.empty());

        DisplayLink item;
        disconnect.setEnabled(displayLink(selectedLink, item));
        const auto* n = node(selectedNode);
        remove.setEnabled(n && nodeVisible(*n) && canDelete(*n));
        bypass.setEnabled(n && isEffect(n->type));
        bypass.setButtonText(n && isEffect(n->type) && !effectEnabled(*n) ? "Enable FX" : "Bypass FX");
    }
    void deleteSelection() {
        const auto* n = node(selectedNode); if (!n || !nodeVisible(*n) || !canDelete(*n)) return;
        remember(); const auto id = selectedNode;
        const auto removing = [id](const RoutingNode& item) { return item.id == id || item.wetOwner == id; };
        for (const auto& child : graph.nodes) if (removing(child)) {
            positions.erase(child.id); compactPositions.erase(child.id); expandedPositions.erase(child.id);
            expanded.erase(child.id); cardSizes.erase(child.id); names.erase(child.id);
        }
        const auto removesId = [&](uint32_t endpoint) {
            const auto* item = node(endpoint);
            return item && removing(*item);
        };
        graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(), [&](const auto& l) {
            return removesId(l.source) || removesId(l.destination);
        }), graph.links.end());
        graph.nodes.erase(std::remove_if(graph.nodes.begin(), graph.nodes.end(), removing), graph.nodes.end());
        selectedNode = 0; selectedLink = -1; publish(); rebuildInspector();
    }
    void setParameter(const juce::String& id, float value) {
        if (auto* p = owner.parameters.getParameter(id)) {
            p->beginChangeGesture(); p->setValueNotifyingHost(p->convertTo0to1(value)); p->endChangeGesture();
        }
    }
    void toggleBypass() {
        auto* n = node(selectedNode); if (!n || !nodeVisible(*n) || !isEffect(n->type)) return;
        const int slot = fxSlot(*n);
        if (slot < 0) return;
        const auto id = fxParameterId(size_t(slot), size_t(0));
        const auto* p = owner.parameters.getRawParameterValue(id);
        const bool enable = !(p ? p->load() > 0.5f : n->enabled);
        remember(1u << unsigned(slot)); n->enabled = enable;
        if (publish()) setParameter(id, enable ? 1.0f : 0.0f);
        rebuildInspector();
    }
    void duplicateDryWet() {
        // Snapshot the live base, not the potentially stale canvas model or a
        // modulated effective value. Copies are unwired: no implicit fanout or
        // output merge may change the accepted signal path.
        const auto current = readCanvasGraph();
        const auto source = std::find_if(current.nodes.begin(), current.nodes.end(), [this](const auto& n) {
            return n.id == selectedNode && n.type == NodeType::mix && !n.mainControls;
        });
        if (source == current.nodes.end() || current.nodes.size() >= size_t(RoutingExecutor::maxNodes)) return;
        auto copy = *source;
        copy.id = 0;
        for (uint32_t id = 200; id < 248; ++id) if (!node(id)) { copy.id = id; break; }
        if (!copy.id) return;
        remember();
        const auto insertion = positions[selectedNode] + juce::Point<float>(36, 100);
        graph = current;
        graph.nodes.push_back(copy);
        positions[copy.id] = insertion; compactPositions[copy.id] = insertion;
        expandedPositions.erase(copy.id); expanded.erase(copy.id); cardSizes.erase(copy.id);
        names.erase(copy.id);
        selectedNode = copy.id; selectedLink = -1;
        publish(); rebuildInspector();
    }
    static bool isWetBoundary(NodeType type) {
        return type == NodeType::wetInput || type == NodeType::wetOutput;
    }
    static bool canDelete(const RoutingNode& n) {
        return n.type != NodeType::output && !isWetBoundary(n.type);
    }
    struct FxChoice { int id; NodeType type; const char* label; };
    static constexpr FxChoice fxChoices[] = {
        {1, NodeType::chorale, "Chorale"},
        {4, NodeType::waveshaper, "Waveshaper"},
        {5, NodeType::equalizer, "EQ8"},
        {65, NodeType::spatialEq, "3D EQ"},
        {6, NodeType::crossover, "Multiband | 2 / 3 bands"},
        {50, NodeType::delay, "Delay | stereo / tempo sync"},
        {51, NodeType::reverb, "Reverb | space / ducking"},
        {55, NodeType::convolution, "Convolution | synthetic IR spaces"},
        {52, NodeType::compressor, "Compressor | stereo dynamics"},
        {53, NodeType::bitcrusher, "Bitcrusher | digital texture"},
        {54, NodeType::granular, "Granular | capture / pitch"},
        {67, NodeType::tune, "Tune | pitch correction"},
        {58, NodeType::vocalGlitch, "Vocal Glitch | grab / fire"},
        {57, NodeType::spectralMorph, "Spectral Morph | MAIN / DONOR"},
        {68, NodeType::harmonics, "Harmonics | additive harmonics"},

        {56, NodeType::saturator, "Saturator | warm / 2x ADAA"},
        {60, NodeType::gain, "Gain | level / mute"},
        {61, NodeType::stereo, "Stereo | width / balance / polarity"},
        {62, NodeType::gate, "Gate | downward expansion"},
        {66, NodeType::autoLevel, "Auto Level | active RMS gain staging"},
        {63, NodeType::xpFilter, "XP Filter | cascaded SVF"},
        {64, NodeType::synthFilter, "Synth Filter | ladder / comb / formant"},
    };
    int effectCount() const {
        return int(std::count_if(graph.nodes.begin(), graph.nodes.end(), [](const auto& n) { return isEffect(n.type); }));
    }
    void showNodeMenu() {
        juce::PopupMenu menu; menu.setLookAndFeel(&getLookAndFeel());
        const auto* n = node(selectedNode);
        menu.addItem(1, "Delete node", n && canDelete(*n));
        menu.addItem(2, "Toggle FX bypass", n && isEffect(n->type));
        menu.addItem(3, "Duplicate Dry / Wet", n && n->type == NodeType::mix && !n->mainControls
                     && graph.nodes.size() < size_t(RoutingExecutor::maxNodes));
        juce::Component::SafePointer<RoutingPanel> safe(this);
        const auto target = selectedNode;
        const auto revision = stateRevision();
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&canvas).withMousePosition(), [safe, target, revision](int result) {
            if (!safe || safe->selectedNode != target || safe->stateRevision() != revision) return;
            if (result == 1) safe->deleteSelection(); else if (result == 2) safe->toggleBypass();
            else if (result == 3) safe->duplicateDryWet();
        });
    }
    struct CatalogEntry {
        int id = 0;
        juce::String label;
        bool enabled = false;
        bool operator==(const CatalogEntry&) const = default;
    };
    std::vector<CatalogEntry> addCatalog() const {
        const int effects = effectCount();
        const bool room = graph.nodes.size() < size_t(RoutingExecutor::maxNodes);
        const bool freeFxSlot = nextFxNodeId() != 0;
        std::vector<CatalogEntry> entries{{0, freeFxSlot ? "Independent FX | 15 automation slots"
                                                        : "No unused FX slots | deleted slots cannot be reused"}};
        for (const auto& choice : fxChoices) {
            if (choice.type == NodeType::delay || choice.type == NodeType::gain) entries.emplace_back();
            if (choice.type == NodeType::gain) entries.push_back({0, "Utilities / filters"});
            entries.push_back({choice.id, choice.label, room && effects < 16 && freeFxSlot});
        }
        entries.push_back({0, "Routing"});
        entries.push_back({3, "Dry / Wet Mix", room});
        entries.push_back({300, "Splitter | full-level A / B duplicates", room});
        entries.push_back({0, "Sources and main path"});
        entries.push_back({10, "Restore Lead source", room && !hasSource(-1)});
        entries.push_back({41, "Sidechain | external host input (unwired)", room && !node(sidechainNodeId)});
        const auto* blend = node(sidechainBlendNodeId);
        if (blend && blend->type == NodeType::sidechainBlend) {
            entries.push_back({42, "Show Sidechain Blend", true});
        } else {
            entries.push_back({42, "Insert Sidechain Blend on main Lead path", room && !blend});
            entries.push_back({43, "Add Sidechain Blend (unwired)", room && !blend});
        }
        for (int i = 0; i < 8; ++i) if (voicePresent(i))
            entries.push_back({20 + i, "Restore Voice " + juce::String(i + 1) + " source", room && !hasSource(i)});
        entries.push_back({40, "Restore main Chorale", room && !node(12) && effects < 16});
        return entries;
    }
    juce::PopupMenu makeAddMenu() {
        juce::PopupMenu menu; menu.setLookAndFeel(&getLookAndFeel());
        for (const auto& item : addCatalog()) {
            if (item.id != 0) menu.addItem(item.id, item.label, item.enabled);
            else if (item.label.isEmpty() || item.label == "Routing" || item.label == "Sources and main path")
                menu.addSeparator();
            else menu.addSectionHeader(item.label);
        }
        return menu;
    }
    class DeviceCatalog final : public juce::ListBoxModel {
    public:
        explicit DeviceCatalog(RoutingPanel& panel) : panel(panel), list("Device library", this) {}
        ~DeviceCatalog() override { list.setModel(nullptr); }

        void refresh(const juce::String& filter) {
            std::vector<CatalogEntry> next;
            CatalogEntry heading;
            for (const auto& entry : panel.addCatalog()) {
                if (entry.id == 0) {
                    if (entry.label.isNotEmpty()) heading = entry;
                    continue;
                }
                if (!entry.label.containsIgnoreCase(filter)) continue;
                if (heading.label.isNotEmpty()) {
                    next.push_back(heading);
                    heading = {};
                }
                next.push_back(entry);
            }
            if (next == rows) return;
            rows = std::move(next);
            list.updateContent();
            detail::passiveControl(list);
            list.repaint();
        }
        int getNumRows() override { return int(rows.size()); }
        void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override {
            if (!juce::isPositiveAndBelow(row, getNumRows())) return;
            const auto& item = rows[size_t(row)];
            const auto p = themePalette(panel);
            const auto area = juce::Rectangle<int>(0, 0, width, height).reduced(6, 0);
            const bool heading = item.id == 0;
            if (!heading)
                paintRelaySurface(g, juce::Rectangle<int>(0, 0, width, height).reduced(2, 2).toFloat(),
                                  selected && item.enabled ? p.panel.interpolatedWith(p.accent, .14f) : p.inset,
                                  selected && item.enabled ? p.accent : p.border.withAlpha(.65f), 5.f);
            g.setColour(heading ? p.accent : item.enabled ? p.text : p.muted.withAlpha(.6f));
            const auto name = item.label.upToFirstOccurrenceOf(" | ", false, false);
            g.setFont(typography::fit(themeFont(panel, 12.f, heading ? juce::Font::bold : juce::Font::plain), name, area));
            g.drawText(name, area, juce::Justification::centredLeft);
        }
        juce::String getTooltipForRow(int row) override {
            return juce::isPositiveAndBelow(row, getNumRows()) ? rows[size_t(row)].label : juce::String{};
        }
        void listBoxItemClicked(int row, const juce::MouseEvent& event) override {
            if (event.mods.isPopupMenu() || event.getNumberOfClicks() > 1 || !juce::isPositiveAndBelow(row, getNumRows())) return;
            const auto entry = rows[size_t(row)];
            if (entry.id == 0 || !entry.enabled) return;
            panel.deviceFilter.giveAwayKeyboardFocus();
            panel.refreshGraphFromOwner();
            // Validate again against the live graph before handing off to the existing add action.
            for (const auto& current : panel.addCatalog()) {
                if (current.id != entry.id || !current.enabled) continue;
                panel.addNode(entry.id, panel.toWorld(panel.canvas.getLocalBounds().getCentre().toFloat()));
                break;
            }
        }
    private:
        RoutingPanel& panel;
        std::vector<CatalogEntry> rows;
    public:
        juce::ListBox list;
    };
    void refreshDeviceCatalog() {
        if (deviceCatalog.list.isVisible()) deviceCatalog.refresh(deviceFilter.getText().trim());
    }
    void showAddMenu(bool atCursor) {
        refreshGraphFromOwner();
        const auto insertion = toWorld(atCursor ? pointer : canvas.getLocalBounds().getCentre().toFloat());
        juce::Component::SafePointer<RoutingPanel> safe(this);
        const auto revision = stateRevision();
        auto* target = atCursor ? static_cast<juce::Component*>(&canvas) : &add;
        const auto options = juce::PopupMenu::Options().withTargetComponent(target);
        makeAddMenu().showMenuAsync(options.withMousePosition(),
            [safe, insertion, revision](int result) {
                if (!safe || !result || safe->stateRevision() != revision) return;
                safe->refreshGraphFromOwner();
                safe->addNode(result, insertion);
            });
    }
    bool hasSource(int slot) const {
        for (const auto& n : graph.nodes)
            if ((slot < 0 && n.type == NodeType::lead) || (slot >= 0 && n.type == NodeType::voice && n.voiceSlot == slot)) return true;
        return false;
    }
    std::uint32_t nextFxNodeId() const {
        const auto spent = owner.spentFxSlots();
        for (unsigned slot = 1; slot <= 15; ++slot)
            if (!(spent & (1u << slot)) && !node(slot + 99)) return slot + 99;
        return 0;
    }
    void addSidechainBlend(bool unwired) {
        if (selectSidechainBlend()) return;
        if (unwired) {
            auto candidate = graph;
            candidate.nodes.push_back({sidechainBlendNodeId, NodeType::sidechainBlend});
            juce::String rejection;
            if (!commitExternalGraphEdit(candidate, rejection)) return;
        } else {
            auto before = state();
            if (!owner.ensureSidechainBlend(error)) { showStatus(); return; }
            undoStates.push_back(std::move(before)); limitHistory(); redoStates.clear();
            graph = readCanvasGraph();
            lastSignature = signature(graph);
            lastPortSignature = portSignature();
            ensurePositions(); showStatus();
        }
        selectSidechainBlend();
    }
    static float newFxMix(NodeType type) { return type == NodeType::chorale ? .25f : 1.f; }
    void addNode(int kind, juce::Point<float> insertion) {
        const auto* choice = std::find_if(std::begin(fxChoices), std::end(fxChoices), [kind](const auto& fx) { return fx.id == kind; });
        if (kind == 42 || kind == 43) { addSidechainBlend(kind == 43); return; }
        if (graph.nodes.size() >= size_t(RoutingExecutor::maxNodes)) return;
        RoutingNode n;
        if (choice != std::end(fxChoices)) {
            n.type = choice->type;
            n.id = nextFxNodeId();
            if (!n.id) {
                error = "No unused FX automation slots remain. Deleting FX does not free their slots; Undo can restore an original FX.";
                showStatus(); return;
            }
            if (effectCount() >= 16) return;

            n.mix = newFxMix(n.type);
        } else if (kind == 41) {
            for (const auto& existing : graph.nodes) if (existing.type == NodeType::sidechain) return;
            if (node(sidechainNodeId)) return;
            n.id = sidechainNodeId; n.type = NodeType::sidechain;
        } else if (kind == 3) {
            n.type = NodeType::mix;
            for (std::uint32_t id = 200; id < 248; ++id) if (!node(id)) { n.id = id; break; }
            if (!n.id) return;
        } else if (kind == 300) {
            n.type = NodeType::splitter;
            for (std::uint32_t id = 300; id < 300 + std::uint32_t(RoutingExecutor::maxNodes); ++id)
                if (!node(id)) { n.id = id; break; }
            if (!n.id) return;
        } else if (kind == 10) { n.id = 1; n.type = NodeType::lead; }
        else if (kind >= 20 && kind < 28) {
            if (!voicePresent(kind - 20)) return;
            n.id = std::uint32_t(kind - 18); n.type = NodeType::voice; n.voiceSlot = kind - 20;
        }
        else if (kind == 40) {
            if (node(12) || std::count_if(graph.nodes.begin(), graph.nodes.end(), [](const auto& item) { return isEffect(item.type); }) >= 16) return;
            n.id = 12; n.type = NodeType::chorale; n.mainControls = true;
        }
        else return;
        if (node(n.id)) return;
        uint32_t automaticDonor = 0;
        bool createDonor = false;
        if (n.type == NodeType::spectralMorph) {
            for (const auto& source : graph.nodes) if (source.type == NodeType::sidechain) automaticDonor = source.id;
            createDonor = automaticDonor == 0;
            if (createDonor) automaticDonor = 14;
            if ((createDonor && (node(14) || graph.nodes.size() + 2 > size_t(RoutingExecutor::maxNodes)))
                || graph.links.size() >= size_t(RoutingExecutor::maxLinks)) {
                error = "No routing capacity for Morph's automatic SIDECHAIN donor"; showStatus(); return;
            }
            for (const auto& wire : graph.links) if (wire.source == automaticDonor) {
                error = "SIDECHAIN already has a destination. Use a Splitter in Routing to share it."; showStatus(); return;
            }
        }
        remember();
        positions[n.id] = insertion; compactPositions[n.id] = insertion;
        expandedPositions.erase(n.id); expanded.erase(n.id); cardSizes.erase(n.id);
        graph.nodes.push_back(n); selectedNode = n.id; selectedLink = -1;

        if (createDonor) {
            graph.nodes.push_back({automaticDonor, NodeType::sidechain});
            positions[automaticDonor] = insertion.translated(-230, 100);
        }
        if (automaticDonor) graph.links.push_back({automaticDonor, n.id, 1, 0});
        if (publish() && isEffect(n.type) && n.id >= 100 && n.id <= 114) {
            // Initialize a new machine only after its graph is accepted.
            const auto slot = size_t(routingFxSlot(n.id));
            setParameter(fxParameterId(slot, "On"), 1);
            setParameter(fxParameterId(slot, "Mix"), n.mix * 100.0f);
            setParameter(fxParameterId(slot, "Motion"), 35);
            for (size_t field = 0; field < creativeParameterCount; ++field)
                setParameter(parameterIds[creativeParameterIndex(slot, field)], n.creative.values[field]);
                            for (size_t field = 0; field < utilityParameterCount; ++field)
                                setParameter(utilityParameterId(slot, field), n.utility.values[field]);
            if (n.type == NodeType::harmonics)
                for (size_t field = 0; field < harmonicsParameterCount; ++field)
                    setParameter(harmonicsParameterId(slot, field), harmonicsParameters[field].defaultValue);
            for (size_t field = 0; field < toneParametersPerSlot; ++field) {
                const auto id = parameterIds[toneParameterIndex(slot, field)];
                if (const auto* parameter = owner.parameters.getParameter(id))
                    setParameter(id, parameter->convertFrom0to1(parameter->getDefaultValue()));
            }
        }
        rebuildInspector();
    }
    static juce::String routingInspectorHelp() {
        return "Select a machine to edit its controls.\n\nInputs accept multiple voices with automatic merge compensation. Each output (each Multiband band) has one outgoing cable. Dragging it to another input replaces its existing links; dropping on empty space disconnects them. Saved fanout remains until that output is edited. A click without dragging leaves wiring unchanged. Drop a disconnected node on a highlighted cable to splice it in. A red highlight rejects the drop.\n\nDrag an occupied input end to reconnect; drop it on empty space to disconnect that cable. Ctrl/Command-drag an output to move a cable's source. Wheel zooms at the cursor; Alt/middle-drag pans.\n\nWet Out and Wet Return patch the owner's wet signal before its Mix. Connect a disconnected FX chain to either pin to put it on that wet path. Main and wet routing may not be joined. Absent voices are hidden; muted voices stay visible. Unconnected inputs receive silence; rejected edits retain accepted routing.";
    }
    void rebuildInspector() {
        validateSelection();
        updateModulationPanel();
        const auto* n = node(selectedNode);
        inspectorTitle.setEditable(false, n && n->type != NodeType::sidechain && !isWetBoundary(n->type), false);
        toneViewport.setViewedComponent(nullptr, false);
        volumeMatch.reset(); tonePanel.reset(); spectralPanel.reset(); harmonicsPanel.reset(); creativePanel.reset(); utilityPanel.reset(); voiceControls.reset(); mixControl.reset(); fields.clear(); nodeValueLink.reset(); inspector.removeAllChildren();

        inspector.addAndMakeVisible(inspectorTitle); inspector.addAndMakeVisible(inspectorInfo);
        nodeValue.onValueChange = nullptr; nodeValue.onDragStart = nullptr; nodeValue.onDragEnd = nullptr;
        nodeValue.setLookAndFeel(&nodeStyle);
        configureCrossfadeDisplay(nodeValue);
        if (n && (n->type == NodeType::voice || n->type == NodeType::lead)) {
            const int slot = n->type == NodeType::lead ? -1 : int(n->voiceSlot);
            if (slot != lastSelectedVoiceSlot) {
                lastSelectedVoiceSlot = slot;
                auto saved = owner.getRoutingLayout().createCopy(); saved.setProperty("selectedVoiceSlot", slot, nullptr);
                owner.setRoutingLayout(saved); lastLayoutSignature = saved.toXmlString();
                if (onSelectVoice) onSelectVoice(slot);
            }
        }
        if (!inspectorVisible) {
            // Hidden really means dormant; selecting a node cannot reopen it.
            updateButtons(); return;
        }
        inspectorTitle.setText(n ? nodeLabel(*n) : selectedLink >= 0 ? "AUDIO CONNECTION" : "ROUTING INSPECTOR", juce::dontSendNotification);
        auto info = routingInspectorHelp();
        if (n) {
            info = "Node ID " + juce::String(n->id);

            if (n->type == NodeType::sidechain)
                info += "\nOptional host auxiliary input. Mono duplicates; stereo preserves L/R. Configured channels do not prove a host cable is connected: connectivity is unknown. Missing input is silence, never main audio. Connect this source explicitly; no FX slot or level normalization.";
            if (n->type == NodeType::splitter)
                info += "\nOne input is duplicated at full level to outputs A and B. No dry/wet blend, band split or FX slot. Each port has its own outgoing cable; rewiring one leaves the other intact.";
            if (isEffect(n->type)) {
                const int slot = fxSlot(*n);
                info += "\nIndependent FX slot " + juce::String(slot);
                if (slot >= 0) {
                    volumeMatch = std::make_unique<VolumeMatchControls>(owner, slot);
                    inspector.addAndMakeVisible(*volumeMatch);
                    fxOn.setModulationOwner(owner);
                                        fxOn.setButtonText("FX enabled"); fxOn.setClickingTogglesState(true); inspector.addAndMakeVisible(fxOn);
                    fxOn.setTooltip("Enable this FX slot; disable for latency-aligned dry bypass.");
                    fxOn.setComponentID(fxParameterId(size_t(slot), size_t(0)));
                    const auto* on = owner.parameters.getRawParameterValue(fxParameterId(size_t(slot), size_t(0)));
                    fxOn.setToggleState(on ? on->load() > 0.5f : n->enabled, juce::dontSendNotification);
                    fxOn.onClick = [this] { toggleBypass(); };
                    if (n->type == NodeType::chorale) {
                        for (int f = 1; f <= 2; ++f) {
                            fields.push_back(std::make_unique<ParameterKnob>(owner, fxParameterId(size_t(slot), f), f == 1 ? "Mix" : "Motion", "%"));
                            fields.back()->setLinear(true);
                            inspector.addAndMakeVisible(*fields.back());
                        }
                        info += "\nOne independent machine; routing chooses its input.\nNew Chorale slots start On / 25% Mix / 35% Motion.";
                    } else if (slot > 0 && n->type == NodeType::harmonics) {
                        harmonicsPanel = std::make_unique<HarmonicsPanel>(owner, size_t(slot));
                        harmonicsPanel->setInspectorLayout(true);
                        inspector.addAndMakeVisible(*harmonicsPanel);
                        info = "Slot " + juce::String(slot) + " | independent host automation";
                    } else if (slot > 0 && n->type == NodeType::spectralMorph) {
                        spectralPanel = std::make_unique<SpectralMorphPanel>(owner, size_t(slot));
                        spectralPanel->onOpenRouting = [this] { fitIfUnpositioned(); };
                        inspector.addAndMakeVisible(*spectralPanel);
                        if (!n->wetOwner)
                            info += "\nMAIN and DONOR are independent. Unwired donor is silence. External configuration is not a host connection detector.";
                    } else if (slot > 0 && isCreativeEffect(n->type)) {
                        creativePanel = std::make_unique<CreativeEffectPanel>(owner, size_t(slot), creativeKind(n->type));
                        creativePanel->setInspectorLayout(true);
                        creativePanel->onBeginEdit = [this, slot](const juce::String& id) {
                            if (!inspectorDragging) remember();
                            undoStates.back().parameterEdit = true;
                            if (id == fxParameterId(size_t(slot), "Mix"))
                                undoStates.back().fxMixUndoMask |= 1u << unsigned(slot);
                            else for (size_t field = 0; field < creativeParameterCount; ++field)
                                if (id == parameterIds[creativeParameterIndex(size_t(slot), field)])
                                    undoStates.back().creativeUndoMasks[size_t(slot - 1)].set(field);
                            inspectorDragging = true;
                            updateButtons();
                        };
                        creativePanel->onValueChanged = [this] {
                            graph = readCanvasGraph(); lastSignature = signature(graph);
                        };
                        creativePanel->onEndEdit = [this] {
                            inspectorDragging = false;
                            graph = readCanvasGraph(); lastSignature = signature(graph);
                            updateButtons();
                        };
                        inspector.addAndMakeVisible(*creativePanel);
                        info = "Slot " + juce::String(slot) + " | host automation / modulation";
                        fxOn.setTooltip(CreativeEffectPanel::description(creativeKind(n->type)));
                    } else if (slot > 0 && isUtilityEffect(n->type)) {
                        utilityPanel = std::make_unique<UtilityEffectPanel>(owner, size_t(slot), utilityKind(n->type));
                        if (n->type == NodeType::autoLevel) utilityPanel->setInspectorLayout(true);
                        if (n->type == NodeType::stereo) utilityPanel->bindMonoAuditionParameter(stereoMonoParameterId(size_t(slot)));
                        utilityPanel->onBeginEdit = [this, slot](const juce::String& id) {
                            if (!inspectorDragging) remember();
                            auto& saved = undoStates.back(); saved.parameterEdit = true;
                            if (id == fxParameterId(size_t(slot), "Mix")) saved.fxMixUndoMask |= 1u << unsigned(slot);
                            else for (size_t field = 0; field < utilityParameterCount; ++field)
                                if (id == utilityParameterId(size_t(slot), field))
                                    saved.utilityUndoMasks[size_t(slot - 1)] |= std::uint64_t(1) << field;
                            inspectorDragging = true; updateButtons();
                        };
                        utilityPanel->onValueChanged = [this] {
                            graph = readCanvasGraph(); lastSignature = signature(graph);
                        };
                        utilityPanel->onEndEdit = [this] {
                            inspectorDragging = false;
                            graph = readCanvasGraph(); lastSignature = signature(graph); updateButtons();
                        };
                        inspector.addAndMakeVisible(*utilityPanel);
                        info = "Slot " + juce::String(slot) + " | host automation / modulation";
                        fxOn.setTooltip(UtilityEffectPanel::description(utilityKind(n->type)));
                    } else if (slot > 0) {
                        tonePanel = std::make_unique<ToneEffectPanel>(owner, size_t(slot), n->type, true);
                                                tonePanel->setInspectorLayout(true);
                        toneViewport.setScrollBarsShown(true, false);
                        toneViewport.setViewedComponent(tonePanel.get(), false);
                        inspector.addAndMakeVisible(toneViewport);
                        info = "Slot " + juce::String(slot) + " | independent host automation";
                        if (n->type == NodeType::crossover && !n->wetOwner)
                            info += "\n2 bands: #0 Low / #1 High. 3 bands: #0 Low / #1 Mid / #2 High.\nStored #2 cables are silent in 2-band mode; #1 becomes High.\nBypass: full-band on #0 only; all other outputs silent.";
                    }
                } else info += "\nNo matching host automation slot.";
            } else if (n->type == NodeType::mix) {
                inspector.addAndMakeVisible(nodeValue);
                nodeValue.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
                nodeValue.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 100, 24);
                nodeValue.setScrollWheelEnabled(false);
                if (n->type == NodeType::mix && n->mainControls) {
                    inspector.removeChildComponent(&nodeValue);
                    mixControl = std::make_unique<ParameterKnob>(owner, "double", "Dry / Wet", "%");
                    mixControl->setLinear(true);
                    configureCrossfadeDisplay(mixControl->slider);
                    inspector.addAndMakeVisible(*mixControl);
                    info += "\nLead / Stack balance\nLead pin 0 / Stack pin 1";
                } else if (localMixParameterId(n->id).isNotEmpty()) {
                    inspector.removeChildComponent(&nodeValue);
                    mixControl = std::make_unique<ParameterKnob>(owner, localMixParameterId(n->id), "Dry / Wet", "%");
                    mixControl->setLinear(true);
                    mixControl->slider.setTooltip("Blend Dry and Wet inputs: 0% Dry, 100% Wet; 50% is half of each.");
                    inspector.addAndMakeVisible(*mixControl);
                    info += "\nDry pin 0 / Wet pin 1. Linear blend: 0% Dry, 100% Wet, 50% half of each. Unconnected inputs are silent.\nIndependent automation; no FX slot. Right-click to duplicate without cables.";
                } else {
                    nodeValue.setDoubleClickReturnValue(true, 50);
                    nodeValue.setVelocityModeParameters(1.0, 1, 0.0, true,
                        static_cast<juce::ModifierKeys::Flags>(juce::ModifierKeys::shiftModifier | juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::commandModifier));
                    nodeValue.setRange(0, 100, 0.1);
                    nodeValue.setTooltip("Graph-local mix; not a host parameter or modulation target. Main Lead / Stack is modulatable.");
                    nodeValue.setValue(n->mix * 100, juce::dontSendNotification);
                    info += "\nMix (%)\nDry pin 0 / Wet pin 1. Each pin accepts multiple sources.";
                    nodeValue.onDragStart = [this] { remember(); inspectorDragging = true; };
                    nodeValue.onDragEnd = [this] { inspectorDragging = false; };
                    nodeValue.onValueChange = [this] {
                        if (!inspectorDragging) remember();
                        if (auto* current = node(selectedNode)) {
                            current->mix = float(nodeValue.getValue() / 100);
                            publish();
                        }
                    };
                }
            } else if (n->type == NodeType::voice || n->type == NodeType::lead) {
                            voiceControls = std::make_unique<VoiceControls>(owner, n->type == NodeType::lead ? -1 : int(n->voiceSlot));
                            toneViewport.setViewedComponent(voiceControls.get(), false); toneViewport.setScrollBarsShown(true, false);
                            inspector.addAndMakeVisible(toneViewport);
                            info += "\nShared Stack controls / stable host parameters";
                        }
            else if (n->type == NodeType::output) {
                            mixControl = std::make_unique<ParameterKnob>(owner, "outputGain", "Output trim", "dB");
                                                        mixControl->slider.getProperties().set("vocalstackInspectorRotary", true);
                            inspector.addAndMakeVisible(*mixControl);
                            info += "\nOutput trim applies to all output buses. Out 2 and Out 3 can be selected in your DAW as separate stereo outputs.";
                        }
            else if (n->type == NodeType::sidechainBlend)
                info += "\nUse the canvas knob to set the host-automatable blend: 0% Lead, 100% Sidechain. If the sidechain is unavailable or unwired, Lead passes through. Bus configuration does not indicate whether the host has connected a signal.";
            else if (n->type != NodeType::splitter && n->type != NodeType::sidechain)
                info += "\nProcessed lead source. Connecting this output elsewhere moves its cable; inputs accept multiple sources.";
            if (canOwnWetPocket(*n))
                info += "\n\nWet Out sends this machine's wet signal. Wet Return feeds the result into its Mix. Once patched, an unwired Wet Return is silent.";
            else if (n->wetOwner)
                if (const auto* parent = node(n->wetOwner)) info += "\n\nWet path of " + nodeLabel(*parent) + ".";
        } else if (selectedLink >= 0 && selectedLink < int(graph.links.size())) {
            DisplayLink item;
            if (!displayLink(selectedLink, item)) return;
            inspector.addAndMakeVisible(disconnect);
            const auto& l = item.link;
            const auto* source = node(l.source);
            const auto* destination = node(l.destination);
            const auto endpointLabel = [&](const RoutingNode* n, uint32_t id, int pin, bool output) -> juce::String {
                if (!n) return juce::String(id);
                if (isWetBoundary(n->type)) {
                    if (const auto* parent = node(n->wetOwner)) return nodeLabel(*parent) + " / " + nodeLabel(*n);
                    return nodeLabel(*n);
                }
                return nodeLabel(*n) + " / " + (output ? outputName(*n, pin) : juce::String(routingInput(n->type, pin).name));
            };
            info = endpointLabel(source, l.source, l.sourcePin, true) + " -> "
                + endpointLabel(destination, l.destination, l.inputPin, false)
                + "\nOutput #" + juce::String(l.sourcePin) + " -> Input #" + juce::String(l.inputPin)
                + "\n\nDrag the input end to reconnect or disconnect this cable. Drag the output to move its destination or drop on empty space to disconnect all its links. Ctrl/Command-drag the output to move this cable's source. Clicks leave wiring unchanged.";
            if (source && source->type == NodeType::sidechain)
                info += "\n\nThis cable remains stored when the host sidechain is disabled. No external signal is supplied in that state.";
            else if (inactiveSource(l))
                info += "\n\nINACTIVE / SILENT: this cable remains stored. Re-enable Multiband or return to 3 bands to restore its source port.";
        }
        inspectorInfo.setText(info, juce::dontSendNotification);
        inspectorInfo.setJustificationType(juce::Justification::topLeft);
        setNeon(neon); layoutInspector(); updateButtons(); detail::passiveControl(inspector);
    }
    void layoutInspector() {
        inspectorTitle.setBounds(0, 0, inspector.getWidth(), 30);
        if (usesRelayLayout() && selectedNode == 0 && selectedLink < 0) {
            inspectorTitle.setBounds(4, 4, inspector.getWidth() - 8, 24);
            inspectorInfo.setBounds(4, 30, inspector.getWidth() - 8, 43);
            return;
        }
                if (voiceControls) {
                    const int top = 36;
                    toneViewport.setBounds(0, top, inspector.getWidth(), juce::jmax(0, inspector.getHeight() - top));
                    auto* content = voiceControls.get();
                    content->setSize(juce::jmax(1, inspector.getWidth() - toneViewport.getScrollBarThickness()),
                                     390);
                    return;
                }
        fxOn.setBounds(4, 34, 80, 26);
        if (volumeMatch) {
            inspectorTitle.setBounds(0, 0, juce::jmax(0, inspector.getWidth() - 84), 30);
            fxOn.setBounds(inspector.getWidth() - 80, 2, 80, 26);
            volumeMatch->setBounds(4, 34, juce::jmax(0, inspector.getWidth() - 8), VolumeMatchControls::rowHeight);
        }
        disconnect.setBounds(4, 34, 130, 28);
        if (creativePanel || utilityPanel || spectralPanel || harmonicsPanel) {
            const int available = juce::jmax(0, inspector.getHeight() - 96);
            if (spectralPanel) spectralPanel->setBounds(0, 68, inspector.getWidth(), available);
            if (harmonicsPanel) harmonicsPanel->setBounds(0, 68, inspector.getWidth(), available);
            if (creativePanel) creativePanel->setBounds(0, 68, inspector.getWidth(), available);
            if (utilityPanel) utilityPanel->setBounds(0, 68, inspector.getWidth(), available);
            inspectorInfo.setBounds(0, 72 + available, inspector.getWidth(), 24);
            return;
        }
        if (tonePanel) {
            const bool crossover = node(selectedNode) && node(selectedNode)->type == NodeType::crossover;
            const int footerHeight = crossover ? 79 : 28;
            const int available = juce::jmax(0, inspector.getHeight() - 68 - footerHeight);
            toneViewport.setBounds(0, 68, inspector.getWidth(), available);
            const int width = juce::jmax(1, inspector.getWidth() - toneViewport.getScrollBarThickness());
                        tonePanel->setBounds(0, 0, width, juce::jmax(available, tonePanel->preferredContentHeight(width)));
            inspectorInfo.setBounds(0, 68 + available + 4, inspector.getWidth(), footerHeight - 4);
            return;
        }
        int y = 76;
        const int columns = juce::jmax(1, inspector.getWidth() / 82);
        const int fieldWidth = 82;
        const bool sparseFx = node(selectedNode) && node(selectedNode)->type == NodeType::chorale;
        for (size_t i = 0; i < fields.size(); ++i)
            if (sparseFx) fields[i]->setBounds(0, y + int(i) * 46, inspector.getWidth(), 44);
            else fields[i]->setBounds(int(i % size_t(columns)) * fieldWidth, y + int(i / size_t(columns)) * 104, juce::jmax(0, fieldWidth - 4), 100);
        if (!fields.empty()) y += sparseFx ? int(fields.size()) * 46 : int((fields.size() + size_t(columns) - 1) / size_t(columns)) * 104;
        nodeValue.setBounds(0, 40, 140, 110);
        if (mixControl) {
            const auto* selected = node(selectedNode);
            const bool dryWet = selected && selected->type == NodeType::mix && !selected->mainControls;
            const bool output = selected && selected->type == NodeType::output;
            mixControl->setBounds(0, 40, output ? juce::jmin(110, inspector.getWidth()) : dryWet || (selected && selected->type == NodeType::mix) ? inspector.getWidth() : 140, output ? 138 : selected && selected->type == NodeType::mix ? 44 : 110);
        }
        const int infoY = fields.empty() ? (nodeValue.getParentComponent() == &inspector || mixControl ? 160 : selectedLink >= 0 ? 76 : 40) : y + 12;
        inspectorInfo.setBounds(0, infoY, inspector.getWidth(), juce::jmax(20, inspector.getHeight() - infoY));
    }
    juce::String portSignature() const {
        juce::String result;
        for (const auto& n : graph.nodes)
            result += juce::String(n.id) + ":" + juce::String(outputPins(n)) + ":"
                + juce::String(int(nodeVisible(n))) + ":" + juce::String(int(isEffect(n.type) && effectEnabled(n))) + ";";
        return result;
    }
    Graph readCanvasGraph() const {
        auto latest = owner.getRoutingGraph();
        expandLegacyWetPockets(latest);
        return latest;
    }
    void refreshGraphFromOwner() {
        auto latest = readCanvasGraph();
        const auto next = signature(latest);
        const auto savedLayout = owner.getRoutingLayout();
        const auto layoutSignature = savedLayout.toXmlString();
        const auto revision = stateRevision();
        if (next == lastSignature && layoutSignature == lastLayoutSignature && revision == lastStateRevision) return;
        cancelCanvasGesture();
        lastStateRevision = revision;
        graph = std::move(latest); lastSignature = next;
        undoStates.clear(); redoStates.clear(); selectedLink = -1;
        loadLayout(savedLayout); lastLayoutSignature = layoutSignature;
        ensurePositions(); error.clear(); showStatus(); rebuildInspector();
        lastPortSignature = portSignature();
        syncNodeCards(); canvas.repaint();
    }
    void timerCallback() override {
        ++workCounters.timerTicks;
        if (!isShowing()) return;
        const auto materialFrame = std::floor(fluidAnimationSeconds(canvas) * 10.0);
        if (materialFrame != lastMaterialFrame) {
            lastMaterialFrame = materialFrame;
            canvas.repaint();
        }
        const auto latency = owner.getLatencyReadout();
        if (latency != latencyReadout) {
            const bool pendingChanged = latency.pending != latencyReadout.pending;
            latencyReadout = latency;
            if (pendingChanged) showStatus();
            canvas.repaint();
        }
        const bool hasSidechain = sidechainAvailable();
        if (lastSidechainAvailable != hasSidechain) {
            lastSidechainAvailable = hasSidechain;
            if (const auto* selected = node(selectedNode); selected && selected->type == NodeType::sidechain) {
                inspectorTitle.setText(sidechainLabel(), juce::dontSendNotification);
                inspectorTitle.setColour(juce::Label::textColourId, sidechainColour());
            }
            syncNodeCards(); canvas.repaint();
        }
        const bool doubleOn = doublesOn();
        if (lastDoubleOn != doubleOn) {
            lastDoubleOn = doubleOn;
            syncNodeCards(); canvas.repaint();
        }
        routingStyle.setDecorativePhase(fluidAnimationSeconds(*this));
        refreshAssignmentBanner();
        // A divider gesture changes bounds only; defer external rebuilds until release.
        if (resizingInspector || resizingModulation) return;
        rebuildModulatorStripIfChanged();
        const auto modulators = owner.getModulationState().modulators;
        const auto snapshot = owner.getModulationSnapshot();
        for (size_t i = 0; i < modulatorButtons.size() && i < modulators.size(); ++i) {
            auto& tile = *modulatorButtons[i];
            tile.model = modulators[i];
            tile.refreshWaveform();
            tile.setToggleState(tile.model.id == selectedModulationId(), juce::dontSendNotification);
            if (snapshot.consistent) for (const auto& m : snapshot.modulators) if (m.id == tile.model.id) {
                tile.phase = m.phase;
                tile.history.push_back(m.output);
                if (tile.history.size() > 64) tile.history.erase(tile.history.begin());
            }
            tile.repaint();
        }
        modulationui::refreshWithSelection(inspector, owner, owner.getModulationSnapshot(), owner.getModulationState(), owner.modulationAssignmentId());
        // Host presence, bank, band-count and On changes apply even during a
        // cable gesture. Cancel it rather than dropping onto a now-hidden pin.
        const auto ports = portSignature();
        if (ports != lastPortSignature) {
            lastPortSignature = ports;
            connecting = {}; rewiringLink = -1; rewiringSource = false;
            const auto previousNode = selectedNode;
            const int previousLink = selectedLink;
            validateSelection();
            if (draggingNode && (!node(draggingNode) || !nodeVisible(*node(draggingNode)))) {
                positions[draggingNode] = startNode;
                cancelCanvasGesture();
            }
            spliceHighlight = nodeDragMoved ? spliceAt(pointer) : SpliceTarget{};
            if (previousNode != selectedNode || previousLink != selectedLink || selectedLink >= 0)
                rebuildInspector();
            updateButtons(); canvas.repaint();
        }
        modulationui::refreshWithSelection(canvas, owner, snapshot, owner.getModulationState(), owner.modulationAssignmentId());
        if (draggingNode || connecting || rewiringLink >= 0 || inspectorDragging) { syncNodeCards(); return; }
        refreshGraphFromOwner();
        if (const auto* n = node(selectedNode); n && isEffect(n->type) && fxSlot(*n) >= 0) {
            const auto* on = owner.parameters.getRawParameterValue(fxParameterId(size_t(fxSlot(*n)), size_t(0)));
            fxOn.setToggleState(on ? on->load() > 0.5f : n->enabled, juce::dontSendNotification);
        }
        validateSelection();
        syncNodeCards();
        const int cardTheme = int(componentTheme(*this, neon));
        if (cardTheme != lastCardTheme) { lastCardTheme = cardTheme; setNeon(neon); }
        updateButtons();
        // Port/bypass changes and material frame advances invalidate above;
        // unchanged Motion=0 ticks do not repaint the entire expanded canvas.
    }
public:
    struct WorkCounters {
        uint64_t timerTicks = 0, cardSynchronizations = 0, canvasPaints = 0;
        uint64_t nodesDrawn = 0, nodesCulled = 0, cablesDrawn = 0, cablesCulled = 0;
        double canvasPaintMs = 0;
    };
    // Canvas-local coordinates for the painted pin centres (output = Wet Out).
    std::optional<juce::Point<float>> wetPinCanvasPosition(uint32_t ownerId, bool output) const {
        if (const auto* n = node(ownerId); n && canOwnWetPocket(*n) && nodeVisible(*n))
            return toScreen(pinPoint(*n, wetPin, output));
        return std::nullopt;
    }
    WorkCounters routingWorkCounters() const { return workCounters; }
    void resetRoutingWorkCounters() { workCounters = {}; }
private:
    WorkCounters workCounters;
    double lastMaterialFrame = -1;
    Processor::LatencyReadout latencyReadout;
    bool lastSidechainAvailable = false;
    Processor& owner;
    FluidBackground background, canvasBackground, inspectorBackground;
    std::map<std::uint32_t, FluidBackground> nodeMaterials;
    Graph graph;
    std::map<std::uint32_t, juce::Point<float>> positions, compactPositions, expandedPositions;
    std::map<std::uint32_t, bool> expanded;
    std::map<std::uint32_t, juce::Point<int>> cardSizes;
    struct CardResize {
        std::uint32_t id;
        juce::Point<int> start, size;
        float zoom;
    };
    std::optional<CardResize> cardResize;
    std::map<std::uint32_t, std::unique_ptr<NodeCard>> nodeCards;
    bool inspectorVisible = true, modulationVisible = true;
    int lastCardTheme = -1;
    std::map<std::uint32_t, juce::String> names;
    float zoom = 0.72f;
    juce::Point<float> pan{20, 18}, pointer, dragStart, startPan, startNode;
    std::uint32_t selectedNode = 0, draggingNode = 0;
    VisualPin connecting;
    int selectedLink = -1, rewiringLink = -1;
    SpliceTarget spliceHighlight;
    bool nodeDragMoved = false;
    bool rewiringSource = false;
    bool neon = false, panning = false, inspectorDragging = false;
    bool lastDoubleOn = true;
    juce::String error, lastSignature, lastLayoutSignature, lastPortSignature;
    uint64_t lastStateRevision = 0;
    std::vector<EditState> undoStates, redoStates;
    EditState dragBefore;
    FooterActionButton add, undo, redo, remove, bypass, fit, zoomOut, zoomIn, expandAll, collapseAll, inspectorToggle;
    juce::TextEditor deviceFilter;
    DeviceCatalog deviceCatalog{*this};
    juce::Rectangle<int> relayToolbar, relayRail, relayGraphHeading, relayInspector;
    juce::TextButton disconnect;
        modulationui::Button fxOn;
        std::unique_ptr<VolumeMatchControls> volumeMatch;
    juce::Component inspector;
    InspectorDivider inspectorDivider;
    int desiredInspectorWidth = 320;
    bool resizingInspector = false;
    juce::Label inspectorTitle, inspectorInfo, status;
    ParameterKnob::Style nodeStyle;
    juce::Slider nodeValue;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> nodeValueLink;

    std::vector<std::unique_ptr<ParameterKnob>> fields;
        std::unique_ptr<ParameterKnob> mixControl;
        std::unique_ptr<VoiceControls> voiceControls;
        ModulationPanel modulationPanel;
        ModulationDivider modulationDivider;
        int desiredModulationHeight = ModulationPanel::preferredHeight;
        bool resizingModulation = false;
        uint32_t selectedModulator = 0;
            int lastSelectedVoiceSlot = -2;
        juce::String modulatorSignature;
        juce::Component modulatorStrip;
        juce::Viewport modulatorViewport;
        juce::TextButton addModulator, assignmentBanner, modulationToggle;
            juce::BubbleMessageComponent revealBubble;
        std::vector<std::unique_ptr<ModulatorTile>> modulatorButtons;
    std::unique_ptr<ToneEffectPanel> tonePanel;
    std::unique_ptr<SpectralMorphPanel> spectralPanel;
    std::unique_ptr<HarmonicsPanel> harmonicsPanel;
    std::unique_ptr<CreativeEffectPanel> creativePanel;
    std::unique_ptr<UtilityEffectPanel> utilityPanel;
    juce::Viewport toneViewport;
};

class RoutingWindow final : public juce::DocumentWindow {
public:
    explicit RoutingWindow(Processor& owner)
        : DocumentWindow("Vocal Stack / Routing", juce::Colour(0xff171d25), juce::DocumentWindow::closeButton), panel(owner) {
        setUsingNativeTitleBar(true);
        setContentNonOwned(&panel, true);
        setResizable(true, false);
        setResizeLimits(1000, 740, 1800, 1200);
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);
        centreWithSize(1280, 800);
    }
    ~RoutingWindow() override { clearContentComponent(); }
    void closeButtonPressed() override { setVisible(false); }
    void setNeon(bool value) { panel.setNeon(value); }
private:
    RoutingPanel panel;
    juce::TooltipWindow tips{this, 530};
};
} // namespace vocalstack
