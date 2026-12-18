#include "VisualTheme.h"
#pragma once

#include "VolumeMatchControls.h"

#include "MainBusFxRack.h"
#include "ToneEffectPanel.h"
#include "FilterMotionPanel.h"
#include "CreativeEffectPanel.h"
#include "UtilityEffectPanel.h"
#include "SpectralMorphVisual.h"
#include "HarmonicsPanel.h"

namespace vocalstack {

// Host-bound tabs over the processor's graph. No private graph/FX-slot pool.
class MainBusFxRackPanel final : public juce::Component, private juce::Timer {
public:
    explicit MainBusFxRackPanel(Processor& processor, uint32_t crossover = 0, int band = -1)
        : owner(processor), crossoverId(crossover), bandIndex(band) {
        setName(crossover ? "Multiband FX rack" : "Main Bus FX rack");
        setComponentID(crossover ? "multibandFxRack" + juce::String(band) : juce::String("mainBusFxRack"));
        setLookAndFeel(&panelStyle);
        add.setButtonText("Add FX"); add.setComponentID("mainBusAddFx");
        add.onClick = [this] {
            if (openRoutingInstead) { if (onOpenRouting) onOpenRouting(crossoverId); }
            else showAddMenu();
        };
        addAndMakeVisible(add); addAndMakeVisible(status); addAndMakeVisible(viewport);
        viewport.setComponentID("mainBusFxRowViewport");
        content.setComponentID("mainBusFxRow");
        viewport.setViewedComponent(&content, false); viewport.setScrollBarsShown(false, true);
        status.setFont(juce::Font(pixelFontOptions(11.f)));

        detail::passiveControl(*this);
        if (!crossoverId) { sync(); startTimerHz(12); }
    }
    ~MainBusFxRackPanel() override {
        stopTimer(); viewport.setViewedComponent(nullptr, false); setLookAndFeel(nullptr);
    }
    static constexpr int tabGap = 2, emptyHeight = 46;
    // Only unusually tall inspectors keep an inner vertical scroll range.
    static constexpr int maxInspectorHeight = 720;
    int preferredHeightForWidth(int width) {
        for (auto& card : cards) if (card->model.id == selectedId)
            return 2 * rackInset + tabStripHeight + statusHeight
                + juce::jmin(maxInspectorHeight, card->preferredHeightForWidth(width - 2 * rackInset));
        return emptyHeight;
    }
    std::function<void()> onPreferredHeightChanged;
    // The editor supplies RoutingPanel's validated, one-step graph undo path.
    std::function<bool(const Graph&, juce::String&)> commitGraph;
    std::function<void(uint32_t)> onOpenRouting;
    void setNeon(bool value) {
        neon = value;
        const auto p = themePalette(*this, neon);
        panelStyle.setPalette(p);
        status.setColour(juce::Label::textColourId, p.secondary);
        add.setColour(juce::TextButton::buttonColourId, p.inset);
        add.setColour(juce::TextButton::textColourOffId, p.text);
        for (auto& card : cards) card->setNeon(value);
        resized(); repaint();
    }
    void sync() {
        const auto graph = owner.getRoutingGraph(); const auto segment = discover(graph);
        juce::String signature;
        for (auto id : segment.effects) if (const auto* node = mainBusFx::find(graph, id))
            signature += juce::String(id) + ":" + juce::String(int(node->type)) + ";";
        if (signature != cardSignature) {
            const auto oldSelection = selectedId;
            std::vector<uint32_t> previousIds;
            for (auto& card : cards) previousIds.push_back(card->model.id);
            size_t oldIndex = 0;
            for (size_t i = 0; i < cards.size(); ++i) if (cards[i]->model.id == selectedId) oldIndex = i;
            auto previous = std::move(cards); cards.clear();
            for (auto id : segment.effects) if (const auto* node = mainBusFx::find(graph, id)) {
                std::unique_ptr<Card> card;
                for (auto& old : previous) if (old && old->model.id == id && old->model.type == node->type) { card = std::move(old); break; }
                if (!card) card = std::make_unique<Card>(*this, *node);
                content.addAndMakeVisible(card->tab);
                addChildComponent(*card);
                cards.push_back(std::move(card));
            }
            // Keep selection by node identity, including on external reorder/Undo.
            selectedId = 0;
            for (auto& card : cards) if (card->model.id == oldSelection) selectedId = oldSelection;
            // An insertion (including one made in Routing) opens the new instance.
            // Initial discovery opens the first tab rather than jumping to the far end.
            if (previousIds.empty()) {
                if (!cards.empty()) selectedId = cards.front()->model.id;
            } else for (auto& card : cards)
                if (std::find(previousIds.begin(), previousIds.end(), card->model.id) == previousIds.end())
                    selectedId = card->model.id;
            if (selectedId == 0 && !cards.empty()) selectedId = cards[juce::jmin(oldIndex, cards.size() - 1)]->model.id;
            for (auto& old : previous) if (old) old->cancelEditing();
            cardSignature = signature; updateSelection(); resized(); setNeon(neon);
        }
        const auto capacity = mainBusFx::capacityProblem(graph, owner.spentFxSlots());
        const auto reason = !segment.editable() ? segment.unavailable : !commitGraph
            ? std::string("Shared Routing Undo bridge unavailable; parameter editing remains active.") : capacity;
        const bool openInstead = crossoverId && !segment.editable();
        const bool addLayoutChanged = openRoutingInstead != openInstead;
        openRoutingInstead = openInstead;
        add.setButtonText(openRoutingInstead ? "Edit in Routing" : "Add FX");
        add.setEnabled(openRoutingInstead ? bool(onOpenRouting) : segment.editable() && capacity.empty() && bool(commitGraph));
        add.setTooltip(juce::String(reason));
        const auto latency = owner.getLatencyReadout();
        const bool latencyLayoutChanged = showLatency != latency.showNodeReadouts;
        showLatency = latency.showNodeReadouts;
        for (auto& card : cards) {
            const int samples = latency.nodeSamples(card->model.id, card->model.type);
            const auto time = latency.milliseconds(samples);
            card->handle.setLatency(time);
            card->remove.setEnabled(segment.editable() && bool(commitGraph));
            card->canReorder = segment.editable() && bool(commitGraph);
            card->syncTabState();
            if (card->isVisible()) {
                card->syncBands(graph);
                card->syncMotion();
            }
            card->remove.setTooltip(segment.editable() ? "Remove this routing node (Undo in Routing)" : juce::String(segment.unavailable));
            const auto operation = card->canReorder ? juce::String("Select FX; drag to reorder") : juce::String(reason);
            card->handle.setTooltip(!showLatency ? operation : (samples < 0 ? juce::String("Not active") : time + " of node latency")
                + " | " + operation);
        }
        status.setText(openRoutingInstead
            ? juce::String(std::array{"Low", "Mid", "High"}[size_t(bandIndex)]) + " band: " + juce::String(reason)
            : lastError.isNotEmpty()
                    ? (latency.pending ? "APPLYING ROUTING / Host reactivation requested. " : juce::String()) + lastError
                    : latency.pending
            ? "APPLYING ROUTING / Host reactivation requested; current audio stays active until applied."
            : reason.empty() ? (crossoverId ? "BAND FX / same nodes as Routing" : "MAIN BUS FX  /  same nodes as Routing  /  before Output trim")
            : juce::String(reason), juce::dontSendNotification);
        status.setTooltip(status.getText());
        if (addLayoutChanged || latencyLayoutChanged) resized();
        notifyPreferredHeightChanged();
    }
    void resized() override {
        auto area = getLocalBounds().reduced(rackInset);
        const int addWidth = openRoutingInstead ? 138 : 76;
        viewport.setVisible(!cards.empty());
        if (cards.empty()) {
            add.setBounds(area.removeFromLeft(addWidth).reduced(2, 2));
            area.removeFromLeft(6);
            status.setBounds(area);
            viewport.setBounds(juce::Rectangle<int>{});
            content.setSize(0, 0);
            return;
        }
        status.setBounds(area.removeFromBottom(statusHeight));
        auto header = area.removeFromTop(tabStripHeight);
        add.setBounds(header.removeFromRight(addWidth).reduced(2, 4));
        header.removeFromRight(4);
        viewport.setBounds(header);
        int total = 0;
                for (auto& card : cards) total += card->preferredTabWidth() + tabGap;
                total = juce::jmax(0, total - tabGap);
        const int height = juce::jmax(0, header.getHeight() - viewport.getScrollBarThickness());
        content.setSize(juce::jmax(header.getWidth(), total), height);
        int x = 0;
        for (auto& card : cards) {
            const int width = card->preferredTabWidth();
            card->tab.setBounds(x, 0, width, height);
            card->setBounds(area);
            card->resized(); // Tab width can change without changing the inspector body bounds.
            x += width + tabGap;
        }
        revealSelection();
    }
    void paint(juce::Graphics& g) override {
        const auto p = themePalette(*this, neon);
                background.paint(g, getLocalBounds(), p.panel, p.accent, fluidAnimationSeconds(*this));
        g.setColour(p.border); g.drawRect(getLocalBounds());
    }
private:
    static constexpr int rackInset = 6, tabStripHeight = 42, statusHeight = 18;
    mainBusFx::Segment discover(const Graph& graph) const {
        return crossoverId ? mainBusFx::discover(graph, crossoverId, bandIndex) : mainBusFx::discover(graph);
    }
    void removeEffect(uint32_t id) {
        const auto graph = owner.getRoutingGraph();
        apply(crossoverId ? mainBusFx::remove(graph, id, crossoverId, bandIndex) : mainBusFx::remove(graph, id));
    }
    void moveEffect(uint32_t id, size_t index) {
        const auto graph = owner.getRoutingGraph();
        apply(crossoverId ? mainBusFx::move(graph, id, index, crossoverId, bandIndex) : mainBusFx::move(graph, id, index));
    }
    static juce::String name(NodeType type) {
        if (type == NodeType::crossover) return "Multiband";
        if (type == NodeType::spectralMorph) return "Spectral Morph";
        if (type == NodeType::harmonics) return "Harmonics";
        if (isCreativeEffect(type)) return CreativeEffectPanel::effectName(creativeKind(type));
        if (isUtilityEffect(type)) return UtilityEffectPanel::effectName(utilityKind(type));
        if (type == NodeType::chorale) return "Chorale";
        if (type == NodeType::spatialEq) return "3D EQ";
        return type == NodeType::equalizer ? "EQ8" : "Waveshaper";
    }
    class Card final : public juce::Component {
        class Handle final : public juce::TextButton {
        public:
            explicit Handle(Card& c) : card(c) {
                setComponentID("mainBusFxDrag");
                setTriggeredOnMouseDown(false);
                onClick = [this] { card.rack.select(card.model.id); };
            }
            void paintButton(juce::Graphics& g, bool hover, bool down) override {
                auto& style = getLookAndFeel();
                style.drawButtonBackground(g, *this, findColour(juce::TextButton::buttonColourId), hover, down);
                auto area = getLocalBounds().reduced(4, 0);
                if (card.rack.showLatency) {
                    const auto lane = area.removeFromRight(latencyWidth).withTrimmedLeft(4);
                    g.setColour(juce::Colours::white);
                    g.setFont(typography::fit(themeFont(*this, 10.5f), latencyText, lane));
                    g.drawText(latencyText, lane, juce::Justification::centred);
                }
                const auto text = findColour(getToggleState() ? juce::TextButton::textColourOnId
                                                             : juce::TextButton::textColourOffId);

                g.setColour(text);
                g.setFont(typography::fit(style.getTextButtonFont(*this, getHeight()), getButtonText(), area));
                g.drawText(getButtonText(), area, juce::Justification::centredLeft);
            }
            static constexpr int latencyWidth = 56;
            void setLatency(const juce::String& value) {
                if (latencyText != value) { latencyText = value; repaint(); }
            }
            void mouseDown(const juce::MouseEvent& e) override {
                if (!e.mods.isLeftButtonDown()) return;
                card.rack.select(card.model.id);
                started = card.canReorder;
                if (!started) return;
                startX = e.getEventRelativeTo(&card.rack.content).x;
                signature = card.rack.cardSignature;
                order = card.rack.discover(card.rack.owner.getRoutingGraph()).effects;
                card.rack.dragTarget = int(std::find_if(card.rack.cards.begin(), card.rack.cards.end(),
                    [this](const auto& c) { return c.get() == &card; }) - card.rack.cards.begin());
            }
            void mouseDrag(const juce::MouseEvent& e) override {
                auto& rack = card.rack;
                if (!started || !card.canReorder || signature != rack.cardSignature) return;
                const auto point = e.getEventRelativeTo(&rack.viewport).position;
                rack.viewport.autoScroll(int(point.x), int(point.y), 24, 16);
                const int x = e.getEventRelativeTo(&rack.content).x;
                rack.dragTarget = int(rack.cards.size()) - 1;
                                for (size_t i = 0; i < rack.cards.size(); ++i)
                                    if (x < rack.cards[i]->tab.getRight() + tabGap / 2) {
                                        rack.dragTarget = int(i); break;
                                    }
            }
            void mouseUp(const juce::MouseEvent& e) override {
                const bool valid = started && card.canReorder && signature == card.rack.cardSignature
                    && order == card.rack.discover(card.rack.owner.getRoutingGraph()).effects;
                started = false;
                if (!valid || std::abs(e.getEventRelativeTo(&card.rack.content).x - startX) < 5) return;
                const auto id = card.model.id; auto* rack = &card.rack;
                const auto index = rack->dragTarget;
                juce::Component::SafePointer<MainBusFxRackPanel> safe(rack);
                const auto expectedOrder = order;
                juce::MessageManager::callAsync([safe, id, index, expectedOrder] {
                    if (safe && safe->discover(safe->owner.getRoutingGraph()).effects == expectedOrder)
                        safe->moveEffect(id, size_t(index));
                });
            }
        private:
            Card& card;
            juce::String latencyText{"-"};
            int startX = 0;
            bool started = false;
            juce::String signature;
            std::vector<uint32_t> order;
        };
    public:
        Card(MainBusFxRackPanel& panel, const RoutingNode& node) : model(node), handle(*this), rack(panel) {
            setName(name(model.type) + " node " + juce::String(model.id));
            setComponentID("mainBusFx" + juce::String(model.id));
            tab.setComponentID("mainBusFxTab" + juce::String(model.id));
            tab.setName(getName());
            tab.addAndMakeVisible(handle); tab.addAndMakeVisible(enabled);
            tab.addChildComponent(remove);
            remove.setVisible(mainBusFx::eligible(model.type));
            remove.setComponentID("mainBusFxRemove");
            handle.setButtonText(name(model.type) + " #" + juce::String(model.id));
            enabled.setButtonText("On"); enabled.setClickingTogglesState(true);
            enabled.setTooltip("Enable/bypass this instance (does not select the tab)");
            remove.setButtonText("x");
            const int slot = routingFxSlot(model.id);
            if (slot >= 0) {
                volumeMatch = std::make_unique<VolumeMatchControls>(rack.owner, slot);
                addAndMakeVisible(*volumeMatch);
                enabled.setModulationOwner(rack.owner); enabled.setComponentID(fxParameterId(size_t(slot), "On"));
                enabledValue = rack.owner.parameters.getRawParameterValue(enabled.getComponentID());
                enabledLink = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(rack.owner.parameters, fxParameterId(size_t(slot), "On"), enabled);
                if (model.type == NodeType::chorale) {
                    controls.setComponentID("mainBusChoraleControls");
                    bodyViewport.setComponentID("mainBusFxBodyViewport");
                    addAndMakeVisible(bodyViewport);
                    bodyViewport.setViewedComponent(&controls, false);
                    bodyViewport.setScrollBarsShown(true, false);
                    addKnob(fxParameterId(size_t(slot), "Mix"), "Mix", "%", true);
                    addKnob(fxParameterId(size_t(slot), "Motion"), "Motion", "%", true);
                } else if (slot > 0) {
                    if (model.type == NodeType::harmonics)
                        fullPanel = std::make_unique<HarmonicsPanel>(rack.owner, size_t(slot));
                    else if (model.type == NodeType::spectralMorph) {
                        auto spectral = std::make_unique<SpectralMorphPanel>(rack.owner, size_t(slot));
                        spectral->setInspectorLayout(false);
                        spectral->onOpenRouting = [this] { if (rack.onOpenRouting) rack.onOpenRouting(model.id); };
                        fullPanel = std::move(spectral);
                    }
                    else if (isCreativeEffect(model.type)) fullPanel = std::make_unique<CreativeEffectPanel>(rack.owner, size_t(slot), creativeKind(model.type));
                    else if (isUtilityEffect(model.type)) {
                        auto panel = std::make_unique<UtilityEffectPanel>(rack.owner, size_t(slot), utilityKind(model.type));
                        if (model.type == NodeType::stereo) panel->bindMonoAuditionParameter(stereoMonoParameterId(size_t(slot)));
                        fullPanel = std::move(panel);
                    }
                    else fullPanel = std::make_unique<ToneEffectPanel>(rack.owner, size_t(slot), model.type, true);
                    fullPanel->setComponentID("mainBusFxFullPanel");
                    if (FilterMotionPanel::supports(model.type)) {
                        // Both pages share the inspector's existing scroll surface.
                        addAndMakeVisible(*fullPanel);
                        setupMotion(size_t(slot));
                    } else if (dynamic_cast<ToneEffectPanel*>(fullPanel.get())) {
                        bodyViewport.setComponentID("mainBusFxBodyViewport");
                        addAndMakeVisible(bodyViewport);
                        bodyViewport.setViewedComponent(&controls, false);
                        bodyViewport.setScrollBarsShown(true, false);
                        controls.addAndMakeVisible(*fullPanel);
                    } else addAndMakeVisible(*fullPanel);
                }
            } else {
                enabled.setEnabled(false);
                enabled.setTooltip("Unmapped routing instance: edit its settings in Routing");
            }
            remove.onClick = [this] {
                const auto id = model.id; juce::Component::SafePointer<MainBusFxRackPanel> safe(&rack);
                juce::MessageManager::callAsync([safe, id] { if (safe) safe->removeEffect(id); });
            };
            if (model.type == NodeType::crossover) setupBands();
            detail::passiveControl(*this);
            detail::passiveControl(tab);
        }
        ~Card() override { cancelEditing(); bodyViewport.setViewedComponent(nullptr, false); }
                int preferredTabWidth() {
                    const auto font = themeFont(Theme::neon, 12.f, juce::Font::bold);
                    const int controlsWidth = remove.isVisible() ? 62 : 40;
                    return int(std::ceil(juce::GlyphArrangement::getStringWidth(font, handle.getButtonText()))) + controlsWidth + (rack.showLatency ? Handle::latencyWidth : 0);
                }
        int preferredHeightForWidth(int cardWidth) {
            const int width = juce::jmax(1, cardWidth - 2 * cardInset);
            if (motionPanel) {
                if (auto* tone = dynamic_cast<ToneEffectPanel*>(fullPanel.get()))
                    return 2 * cardInset + tone->preferredRackHeightForWidth(width);
                return 2 * cardInset + static_cast<UtilityEffectPanel&>(*fullPanel).preferredRackHeightForWidth(width);
            }
            if (auto* tone = dynamic_cast<ToneEffectPanel*>(fullPanel.get()))
                return 2 * cardInset + matchHeight() + toneContentHeight(*tone, width);
            if (auto* harmonics = dynamic_cast<HarmonicsPanel*>(fullPanel.get()))
                return 2 * cardInset + matchHeight() + harmonics->preferredRackHeightForWidth(width);
            if (!fullPanel)
                return 2 * cardInset + matchHeight() + (knobs.empty() ? 0 : 16 + 2 * mixHeight + controlGap);

            // These panels compute their own wrapped rows and captions. Their
            // laid-out content is floored at the viewport height, so measure
            // with a short viewport and restore the live size and scroll position.
            auto* body = firstViewport(*fullPanel);
            if (!body || !body->getViewedComponent()) return 2 * cardInset;
            auto& content = *body->getViewedComponent();
            int visibleChildren = 0;
            for (auto* child : content.getChildren()) if (child->isVisible()) ++visibleChildren;
            if (measuredWidth != width || measuredVisibleChildren != visibleChildren) {
                const auto size = fullPanel->getBounds();
                const auto position = body->getViewPosition();
                fullPanel->setSize(width, 1);
                measuredContentHeight = content.getHeight();
                if (auto* spectral = dynamic_cast<SpectralMorphPanel*>(fullPanel.get())) {
                    // Preserve a readable spectrum and both axis lanes. The
                    // remaining height is the measured rotary grid, not a guess.
                    constexpr int frameHeight = 2 * 6 + 24 + 28, spectrumHeight = 220;
                    measuredContentHeight = frameHeight + (spectral->usesSideBySideLayout()
                        ? juce::jmax(spectrumHeight - 28, measuredContentHeight)
                        : spectrumHeight + measuredContentHeight);
                }
                fullPanel->setBounds(size);
                body->setViewPosition(position);
                measuredWidth = width;
                measuredVisibleChildren = visibleChildren;
            }
            return 2 * cardInset + matchHeight() + measuredContentHeight;
        }
        void resized() override {
            auto area = getLocalBounds().reduced(cardInset);
            auto header = tab.getLocalBounds().reduced(1);
            if (remove.isVisible()) remove.setBounds(header.removeFromRight(22));
            enabled.setBounds(header.removeFromRight(30));
            handle.setBounds(header);
            if (motionPanel) {
                fullPanel->setBounds(area);
                return;
            }
            if (volumeMatch) volumeMatch->setBounds(area.removeFromTop(matchHeight()).withWidth(juce::jmin(320, area.getWidth())));
            if (fullPanel && !dynamic_cast<ToneEffectPanel*>(fullPanel.get())) fullPanel->setBounds(area);
            else {
                bodyViewport.setBounds(area);
                auto* tonePanel = dynamic_cast<ToneEffectPanel*>(fullPanel.get());
                const int required = tonePanel ? toneContentHeight(*tonePanel, area.getWidth())
                    : knobs.empty() ? 0 : 16 + 2 * mixHeight + controlGap;
                const int width = juce::jmax(1, area.getWidth()
                    - (required > area.getHeight() ? bodyViewport.getScrollBarThickness() : 0));
                if (tonePanel) {
                    const int panelHeight = tonePanel->preferredContentHeight(width);
                    controls.setSize(width, juce::jmax(area.getHeight(), toneContentHeight(*tonePanel, width)));
                    fullPanel->setBounds(0, 0, width, panelHeight);
                    if (bandRacks[0]) {
                        auto tabs = juce::Rectangle<int>(8, panelHeight, juce::jmax(0, width - 16), bandTabsHeight);
                        for (auto& button : bandButtons) if (button.isVisible())
                            button.setBounds(tabs.removeFromLeft(76).reduced(1, 2));
                        const int bodyWidth = juce::jmax(1, width - 16);
                        auto& band = *bandRacks[size_t(selectedBand)];
                        band.setBounds(8, panelHeight + bandTabsHeight, bodyWidth, bandBodyHeight(bodyWidth));
                    }
                } else if (model.type == NodeType::chorale && knobs.size() == 2) {
                    const int barWidth = juce::jmax(1, width - 16);
                    controls.setSize(width, juce::jmax(area.getHeight(), 16 + 2 * mixHeight + controlGap));
                    knobs[0]->setBounds(8, 8, barWidth, mixHeight);
                    knobs[1]->setBounds(8, 8 + mixHeight + controlGap, barWidth, mixHeight);
                } else controls.setSize(width, area.getHeight());
            }
        }
        void setNeon(bool value) {
            measuredWidth = 0;
            neon = value; const auto p = themePalette(*this, neon);
            for (auto* button : std::initializer_list<juce::TextButton*>{&handle, &remove, &enabled}) {
                button->setColour(juce::TextButton::buttonColourId, p.inset);
                button->setColour(juce::TextButton::textColourOffId, p.text);
                button->setColour(juce::TextButton::buttonOnColourId, p.accent);
                button->setColour(juce::TextButton::textColourOnId, p.accent.contrasting());
            }
            syncTabState();
            if (volumeMatch) volumeMatch->refreshTheme();
            for (auto& knob : knobs) knob->setNeon(neon);
            if (auto* spectral = dynamic_cast<SpectralMorphPanel*>(fullPanel.get())) spectral->setNeon(value);
            if (auto* harmonics = dynamic_cast<HarmonicsPanel*>(fullPanel.get())) harmonics->setNeon(value);
            if (auto* panel = dynamic_cast<CreativeEffectPanel*>(fullPanel.get())) panel->setNeon(neon);
            if (auto* panel = dynamic_cast<UtilityEffectPanel*>(fullPanel.get())) panel->setNeon(neon);
            if (auto* panel = dynamic_cast<ToneEffectPanel*>(fullPanel.get())) panel->setNeon(neon);
            if (motionPanel) {
                modulationui::styleButton(effectTab, p);
                modulationui::styleButton(motionTab, p);
                motionPanel->setNeon(neon);
                resized();
            }
            if (bandRacks[0]) {
                for (auto& button : bandButtons) {
                    button.setColour(juce::TextButton::buttonColourId, p.inset);
                    button.setColour(juce::TextButton::textColourOffId, p.text);
                    button.setColour(juce::TextButton::buttonOnColourId, p.accent);
                    button.setColour(juce::TextButton::textColourOnId, p.accent.contrasting());
                }
                for (auto& band : bandRacks) band->setNeon(neon);
            }
            repaint();
        }
        void paint(juce::Graphics& g) override {
            const auto p = themePalette(*this, neon);
                        background.paint(g, getLocalBounds(), p.inset, p.accent, fluidAnimationSeconds(*this));
            g.setColour(p.border); g.drawRect(getLocalBounds().toFloat().reduced(.5f), 1);
        }
        void syncTabState() {
            const auto p = themePalette(*this, neon);
            const bool active = enabled.isEnabled() && enabledValue && enabledValue->load() > .5f;
            const auto selectedText = p.accent.contrasting();
            handle.setColour(juce::TextButton::textColourOffId,
                             active ? p.text : p.text.interpolatedWith(p.inset, .45f));
            handle.setColour(juce::TextButton::textColourOnId,
                             active ? selectedText : selectedText.interpolatedWith(p.accent, .25f));
        }
        void cancelEditing() { cancelGestures(*this); }
        void syncBands(const Graph& graph) {
            if (!bandRacks[0]) return;
            const auto* node = mainBusFx::find(graph, model.id);
            if (!node) return;
            const bool three = node->bandCount != 2;
            if (!three && selectedBand == 1) selectedBand = 0;
            static_cast<ToneEffectPanel&>(*fullPanel).setRackBandCountEditable(
                bool(rack.commitGraph) && mainBusFx::discover(graph, model.id, 2).editable());
            bool layoutChanged = bandButtons[1].isVisible() != three;
            for (size_t i = 0; i < bandRacks.size(); ++i) {
                const bool active = int(i) == selectedBand;
                auto& band = *bandRacks[i];
                if (band.isVisible() && !active) band.cancelRackEditing();
                layoutChanged |= band.isVisible() != active;
                band.setVisible(active);
                bandButtons[i].setVisible(i != 1 || three);
                bandButtons[i].setToggleState(active, juce::dontSendNotification);
            }
            bandRacks[size_t(selectedBand)]->sync();
            if (layoutChanged) resized();
        }
        void showSelected(bool selected) {
            if (!selected && isVisible()) cancelEditing();
            setVisible(selected);
            if (volumeMatch) volumeMatch->setVisible(selected && !showMotion);
            if (selected) syncMotion();
            handle.setToggleState(selected, juce::dontSendNotification);
            tab.repaint();
        }
        void syncMotion() {
            if (showMotion) motionPanel->sync();
        }
        RoutingNode model;
        bool canReorder = false;
        juce::Component tab;
        Handle handle;
        juce::TextButton remove;
    private:
        static juce::Viewport* firstViewport(juce::Component& component) {
            for (auto* child : component.getChildren())
                if (auto* viewport = dynamic_cast<juce::Viewport*>(child)) return viewport;
            return nullptr;
        }
        static constexpr int bandTabsHeight = 32, pageTabsHeight = 30;
        void setupMotion(size_t slot) {
            motionPanel = std::make_unique<FilterMotionPanel>(rack.owner, slot, model.type);
            motionPanel->onPreferredHeightChanged = [this] {
                fullPanel->resized();
                rack.notifyPreferredHeightChanged();
            };
            parameterPages.addChildComponent(*motionPanel);
            if (volumeMatch) parameterPages.addAndMakeVisible(*volumeMatch);
            effectTab.setButtonText("Effect");
            effectTab.setComponentID("mainBusFxEffectTab");
            motionTab.setButtonText("Keytrack / Envelope");
            motionTab.setComponentID("mainBusFxFilterMotionTab");
            effectTab.setToggleable(true);
            motionTab.setToggleable(true);
            effectTab.setToggleState(true, juce::dontSendNotification);
            effectTab.onClick = [this] { selectPage(false); };
            motionTab.onClick = [this] { selectPage(true); };
            parameterPages.addAndMakeVisible(effectTab);
            parameterPages.addAndMakeVisible(motionTab);
            parameterPages.setInterceptsMouseClicks(false, true);
            detail::passiveControl(parameterPages);
            const auto height = [this](int width) {
                return pageTabsHeight + (showMotion ? motionPanel->preferredHeightForWidth(width) : matchHeight());
            };
            if (auto* tone = dynamic_cast<ToneEffectPanel*>(fullPanel.get())) {
                tone->useRackPages(parameterPages, [this, height](int width, ToneEffectPanel::RackPageColumns columns, bool place) {
                    const int keyTop = juce::jmax(0, columns.keytrackTop - pageTabsHeight);
                    if (place && (columns.splitX != motionColumnX || keyTop != motionKeyTop)) {
                        motionColumnX = columns.splitX;
                        motionKeyTop = keyTop;
                        layoutPages(parameterPages.getLocalBounds());
                    }
                    return showMotion && columns.splitX > 0
                        ? pageTabsHeight + motionPanel->preferredHeightForWidth(width, columns.splitX, keyTop) : height(width);
                });
                if (model.type == NodeType::spatialEq)
                    tone->onRackSpatialBandSelected([this](size_t band) { motionPanel->setSelectedBand(band); });
            } else static_cast<UtilityEffectPanel&>(*fullPanel).useRackPages(parameterPages, height);
        }
        void layoutPages(juce::Rectangle<int> area) {
            auto tabs = area.removeFromTop(pageTabsHeight).reduced(0, 2);
            tabs.removeFromLeft(motionColumnX);
            effectTab.setBounds(tabs.removeFromLeft(juce::jmin(84, tabs.getWidth() / 3)));
            tabs.removeFromLeft(tabGap);
            motionTab.setBounds(tabs.removeFromLeft(182));
            if (showMotion) motionPanel->setPageBounds(area, motionColumnX, motionKeyTop);
            else if (volumeMatch) volumeMatch->setBounds(area.withWidth(juce::jmin(320, area.getWidth())));
        }
        void selectPage(bool motion) {
            if (showMotion == motion) return;
            cancelEditing();
            showMotion = motion;
            effectTab.setToggleState(!motion, juce::dontSendNotification);
            motionTab.setToggleState(motion, juce::dontSendNotification);
            if (volumeMatch) volumeMatch->setVisible(!motion);
            motionPanel->setVisible(motion);
            if (auto* tone = dynamic_cast<ToneEffectPanel*>(fullPanel.get())) tone->setRackMotionPageVisible(motion);
            else static_cast<UtilityEffectPanel&>(*fullPanel).setRackMotionPageVisible(motion);
            syncMotion();
            layoutPages(parameterPages.getLocalBounds());
            rack.notifyPreferredHeightChanged();
        }
        int bandBodyHeight(int width) const {
            return bandRacks[size_t(selectedBand)]->preferredHeightForWidth(width);
        }
        int toneContentHeight(const ToneEffectPanel& tone, int width) const {
            return tone.preferredContentHeight(juce::jmax(1, width)) + (knobs.empty() ? 0 : mixHeight + controlGap)
                + (bandRacks[0] ? bandTabsHeight + bandBodyHeight(juce::jmax(1, width - 16)) + 8 : 0);
        }
        void setupBands() {
            auto& tone = static_cast<ToneEffectPanel&>(*fullPanel);
            tone.useRackBandCount([this](int count) {
                rack.apply(mainBusFx::setBandCount(rack.owner.getRoutingGraph(), model.id, count));
            });
            constexpr std::array names{"Low", "Mid", "High"};
            for (size_t i = 0; i < bandRacks.size(); ++i) {
                auto& button = bandButtons[i];
                button.setButtonText(names[i]);
                button.setComponentID("multibandBand" + juce::String(int(i)));
                button.onClick = [this, i] {
                    selectedBand = int(i);
                    syncBands(rack.owner.getRoutingGraph());
                    resized();
                    rack.notifyPreferredHeightChanged();
                };
                controls.addAndMakeVisible(button);
                auto band = std::make_unique<MainBusFxRackPanel>(rack.owner, model.id, int(i));
                band->commitGraph = [this](const Graph& graph, juce::String& error) {
                    return rack.commitGraph && rack.commitGraph(graph, error);
                };
                band->onOpenRouting = [this](uint32_t id) { if (rack.onOpenRouting) rack.onOpenRouting(id); };
                band->onPreferredHeightChanged = [this] { resized(); rack.notifyPreferredHeightChanged(); };
                controls.addChildComponent(*band);
                bandRacks[i] = std::move(band);
            }
        }
        static void cancelGestures(juce::Component& component) {
            for (auto* child : component.getChildren()) cancelGestures(*child);
            if (auto* slider = dynamic_cast<juce::Slider*>(&component)) slider->hideTextBox(true);
            else if (!dynamic_cast<toneui::EqGraph*>(&component) && component.getComponentID() != "utilityVisual") return;
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent release{juce::Desktop::getInstance().getMainMouseSource(),
                {-1, -1}, juce::ModifierKeys{}, 1, 0, 0, 0, 0, &component, &component,
                now, {-1, -1}, now, 0, true};
            component.mouseUp(release);
        }
        void addKnob(const juce::String& id, const juce::String& label, const char* unit, bool linear = false) {
            if (!rack.owner.parameters.getParameter(id)) return;
            auto knob = std::make_unique<ParameterKnob>(rack.owner, id, label, unit);
            knob->setLinear(linear);
            controls.addAndMakeVisible(*knob); knobs.push_back(std::move(knob));
        }
        MainBusFxRackPanel& rack;
        FluidBackground background;
        bool neon = false;
        // Mix overlays its name and editable value inside the textured track.
        std::unique_ptr<VolumeMatchControls> volumeMatch;
        int matchHeight() const noexcept { return volumeMatch ? VolumeMatchControls::rowHeight : 0; }
        static constexpr int mixHeight = fxui::mixHeight, controlGap = fxui::gap, cardInset = 4;
        int measuredWidth = 0, measuredVisibleChildren = -1, measuredContentHeight = 0;
        modulationui::Button enabled;
        std::atomic<float>* enabledValue = nullptr;
        juce::Component controls;
        PassiveViewport bodyViewport;

        std::vector<std::unique_ptr<ParameterKnob>> knobs;
        std::unique_ptr<FilterMotionPanel> motionPanel;
        juce::TextButton effectTab, motionTab;
        struct ParameterPages final : juce::Component {
            explicit ParameterPages(Card& c) : card(c) {}
            void resized() override { card.layoutPages(getLocalBounds()); }
            Card& card;
        } parameterPages{*this};
        std::unique_ptr<juce::Component> fullPanel;
        int motionColumnX = 0, motionKeyTop = 0;
        bool showMotion = false;
        int selectedBand = 0;
        std::array<juce::TextButton, 3> bandButtons;
        std::array<std::unique_ptr<MainBusFxRackPanel>, 3> bandRacks;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> enabledLink;
    };
    void select(uint32_t id) {
        if (selectedId != id) {
            selectedId = id;
            updateSelection();
            for (auto& card : cards) if (card->isVisible()) card->syncBands(owner.getRoutingGraph());
            notifyPreferredHeightChanged();
        }
        revealSelection();
    }
    void notifyPreferredHeightChanged() {
        if (onPreferredHeightChanged && getWidth() > 0 && preferredHeightForWidth(getWidth()) != getHeight())
            onPreferredHeightChanged();
    }
    void updateSelection() {
        for (auto& card : cards) card->showSelected(card->model.id == selectedId);
    }
    void revealSelection() {
        for (auto& card : cards) if (card->model.id == selectedId) {
            const auto bounds = card->tab.getBounds();
            const int left = viewport.getViewPositionX(), width = viewport.getViewWidth();
            if (bounds.getX() < left) viewport.setViewPosition(bounds.getX(), 0);
            else if (bounds.getRight() > left + width)
                viewport.setViewPosition(juce::jmax(0, bounds.getRight() - width), 0);
        }
    }
    void cancelRackEditing() { for (auto& card : cards) card->cancelEditing(); }
    void showAddMenu() {
        juce::PopupMenu menu;
        for (auto type : types) if (!crossoverId || mainBusFx::bandEligible(type)) menu.addItem(int(type) + 1, name(type));
        juce::Component::SafePointer<MainBusFxRackPanel> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(add), [safe](int choice) {
            if (!safe || !choice) return;
            const auto graph = safe->owner.getRoutingGraph();
            const auto type = NodeType(choice - 1);
            const auto spent = safe->owner.spentFxSlots();
            safe->apply(safe->crossoverId ? mainBusFx::add(graph, type, spent, safe->crossoverId, safe->bandIndex)
                                          : mainBusFx::add(graph, type, spent));
        });
    }
    void apply(const mainBusFx::Edit& edit) {
        lastError = juce::String(edit.error);
        if (edit.changed) {
            if (!commitGraph) lastError = "Shared Routing undo bridge is unavailable; routing was not changed.";
            else if (!commitGraph(edit.graph, lastError) && lastError.isEmpty())
                lastError = "Routing rejected the rack edit; routing was not changed.";
        }
        sync();
    }
    void timerCallback() override { sync(); }
    inline static constexpr std::array<NodeType, 22> types{NodeType::chorale, NodeType::waveshaper,
        NodeType::bitcrusher, NodeType::compressor, NodeType::delay, NodeType::reverb, NodeType::convolution, NodeType::granular, NodeType::vocalGlitch,
        NodeType::equalizer, NodeType::spatialEq, NodeType::gain, NodeType::stereo, NodeType::gate, NodeType::autoLevel, NodeType::xpFilter, NodeType::synthFilter, NodeType::saturator, NodeType::spectralMorph, NodeType::crossover, NodeType::tune, NodeType::harmonics};

    modulationui::PanelStyle panelStyle;
    FluidBackground background;
    Processor& owner;
    const uint32_t crossoverId;
    const int bandIndex;
    bool neon = false, openRoutingInstead = false, showLatency = true;
    uint32_t selectedId = 0;
    int dragTarget = 0;
    juce::TextButton add;
    juce::Label status;
    juce::Component content;
    PassiveViewport viewport;
    std::vector<std::unique_ptr<Card>> cards;
    juce::String cardSignature, lastError;
};
} // namespace vocalstack
