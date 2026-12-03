#pragma once

// Included after ProcessorUiRegressionTests.h inside EditorTests.cpp's test namespace.
namespace routingPolish {
using vocalstack::Graph;
using vocalstack::NodeType;
using vocalstack::toneUiTests::click;
using vocalstack::toneUiTests::drag;

void pumpTimers() {
    juce::Thread::sleep(80);
    juce::Timer::callPendingTimersSynchronously();
}

void action(juce::Component& root, const char* text) {
    auto* button = findButton(root, text);
    expect(button && button->isShowing() && button->isEnabled() && bool(button->onClick),
           "Unavailable polishing action: " + juce::String(text));
    button->onClick();
}

bool labelIs(juce::Component& root, const juce::String& text) {
    return vocalstack::toneUiTests::find<juce::Label>(root, [&](auto& label) {
        return label.isVisible() && label.getText() == text;
    }) != nullptr;
}

struct Fixture {
    std::unique_ptr<Processor> ownerStorage = std::make_unique<Processor>();
    Processor& owner = *ownerStorage;
    std::unique_ptr<vocalstack::RoutingPanel> panel;
    explicit Fixture(const Graph& graph, bool neon, bool fitNativeDisplay = false) {
        owner.setFlash(neon);
        juce::String error;
        expect(owner.setRoutingGraph(graph, error), "Polishing fixture rejected: " + error);
        juce::ValueTree layout("RoutingLayout");
        layout.setProperty("zoom", 1.0f, nullptr);
        layout.setProperty("panX", 0.0f, nullptr);
        layout.setProperty("panY", 0.0f, nullptr);
        for (const auto& n : graph.nodes) {
            juce::Point<float> p;
            if (n.type == NodeType::voice) p = {20, 20.0f + n.voiceSlot * 70.0f};
            else if (n.id == 1) p = {20, 600};
            else if (n.id == 11) p = {240, 20};
            else if (n.id == 13) p = {640, 20};
            else p = {440, 180};
            juce::ValueTree child("NODE");
            child.setProperty("id", int(n.id), nullptr);
            child.setProperty("x", p.x, nullptr);
            child.setProperty("y", p.y, nullptr);
            layout.addChild(child, -1, nullptr);
        }
        owner.setRoutingLayout(layout);
        panel = std::make_unique<vocalstack::RoutingPanel>(owner);
        vocalstack::guiTestDisplay::enumerate();
        if (fitNativeDisplay)
            panel->setSize(std::min(panel->getWidth(), vocalstack::guiTestDisplay::selected().userArea.getWidth()), panel->getHeight());
        vocalstack::guiTestDisplay::attach(*panel);
    }
    juce::Component& canvas() { return *panel->getChildComponent(0); }
    juce::Point<float> point(std::uint32_t id, float dx, float dy) {
        const auto layout = owner.getRoutingLayout();
        const auto n = layout.getChildWithProperty("id", int(id));
        expect(n.isValid(), "Missing fixture node position");
        const float zoom = float(layout.getProperty("zoom"));
        return {(float(n.getProperty("x")) + dx) * zoom + float(layout.getProperty("panX")),
                (float(n.getProperty("y")) + dy) * zoom + float(layout.getProperty("panY"))};
    }
    juce::Point<float> pin(std::uint32_t id, bool output, int port = 0) {
        // RoutingPanel: 190-wide nodes, first port at y+42, 22 pixels per port.
        return point(id, output ? 190.0f : 0.0f, 42.0f + port * 22.0f);
    }
    void selected(std::uint32_t id, const juce::String& title, bool visible) {
        click(canvas(), point(id, 20, 15));
        expect(labelIs(*panel, title) == visible, "Unexpected routing visibility: " + title);
    }
    void expectGraph(const Graph& expected, const juce::String& reason) {
        expect(owner.getRoutingError().isEmpty(), reason + ": rejected edit");
        expect(graphText(owner.getRoutingGraph()) == graphText(expected), reason);
        expectSavedGraph(savedProcessorState(owner), "ActiveRoutingGraph", expected);
    }
};

void outputGestures() {
    for (const bool neon : {false, true}) {
        Graph graph{{{1, NodeType::lead}, {100, NodeType::chorale},
                     {11, NodeType::mix}, {13, NodeType::output}},
                    {{1, 100, 0}, {1, 11, 0}, {100, 13, 0}, {11, 13, 0}}};
        Fixture f(graph, neon);
        click(f.canvas(), f.pin(1, true));
        f.expectGraph(graph, "Output click changed saved fanout");
        auto* undo = findButton(*f.panel, "Undo");
        expect(undo && !undo->isEnabled(), "Output selection created undo history");

        auto disconnected = graph;
        disconnected.links.erase(disconnected.links.begin(), disconnected.links.begin() + 2);
        drag(f.canvas(), f.pin(1, true), {760, 500});
        f.expectGraph(disconnected, "Empty output drop did not clear ALL previous links");
        action(*f.panel, "Undo");
        f.expectGraph(graph, "Output disconnect undo lost saved fanout");
        action(*f.panel, "Redo");
        f.expectGraph(disconnected, "Output disconnect redo lost edit");
        action(*f.panel, "Undo");

        auto replaced = disconnected;
        replaced.links.push_back({1, 11, 1});
        drag(f.canvas(), f.pin(1, true), f.pin(11, false, 1));
        f.expectGraph(replaced, "Output drag did not replace every old destination");
        action(*f.panel, "Undo");
        f.expectGraph(graph, "Replacement undo did not restore original fanout");

        // The equal-height cubic's midpoint selects the wire body, not a node or pin.
        click(f.canvas(), (f.pin(11, true) + f.pin(13, false)) * 0.5f);
        expect(labelIs(*f.panel, "AUDIO CONNECTION"), "Cable selection did not show inspector");
        action(*f.panel, "Disconnect");
        auto oneRemoved = graph;
        oneRemoved.links.pop_back();
        f.expectGraph(oneRemoved, "Inspector Disconnect changed unrelated fanout");
        action(*f.panel, "Undo");
        f.expectGraph(graph, "Inspector disconnect undo lost cable");

        const juce::Point<float> cursor{315, 315};
        const auto before = f.owner.getRoutingLayout();
        juce::MouseWheelDetails wheel{};
        wheel.deltaY = 0.5f;
        const auto event = vocalstack::toneUiTests::mouse(f.canvas(), cursor, cursor, false, 0);
        f.canvas().mouseWheelMove(event, wheel);
        const auto after = f.owner.getRoutingLayout();
        const float z0 = float(before.getProperty("zoom")), z1 = float(after.getProperty("zoom"));
        expect(z1 > z0, "Wheel without modifiers did not zoom");
        expectNear((cursor.x - float(after.getProperty("panX"))) / z1,
                   (cursor.x - float(before.getProperty("panX"))) / z0, "Zoom moved cursor world X");
        expectNear((cursor.y - float(after.getProperty("panY"))) / z1,
                   (cursor.y - float(before.getProperty("panY"))) / z0, "Zoom moved cursor world Y");
        f.expectGraph(graph, "Wheel zoom changed routing");
    }
}

void splitterOutputs() {
    for (int skin = 0; skin < 3; ++skin) {
        Graph graph{{{1, NodeType::lead}, {300, NodeType::splitter},
                     {11, NodeType::mix}, {13, NodeType::output}},
                    {{1, 300, 0}, {300, 11, 0, 0}, {300, 13, 0, 1}}};
        Fixture f(graph, skin == 1);
        f.owner.setSkin(skin);
        vocalstack::updateUiTests::inheritTheme(*f.panel, skin); f.panel->setNeon(skin == 1);
        f.selected(300, "Splitter", true);
        auto* bypass = findButton(*f.panel, "Bypass FX");
        expect(bypass && !bypass->isEnabled(), "Splitter incorrectly consumes an FX bypass control");
        auto* info = vocalstack::toneUiTests::find<juce::Label>(*f.panel, [](auto& label) {
            return label.getText().contains("outputs A and B") && label.getText().contains("full level");
        });
        expect(info != nullptr, "Splitter inspector must explain full-level duplicate outputs");
        click(f.canvas(), f.pin(300, true, 0));
        click(f.canvas(), f.pin(300, true, 1));
        f.expectGraph(graph, "Splitter output clicks changed wiring");
        auto* undo = findButton(*f.panel, "Undo");
        expect(undo && !undo->isEnabled(), "Splitter output selection created undo history");

        auto movedA = graph;
        const auto editedA = movedA.links[1];
        movedA.links.erase(movedA.links.begin() + 1);
        movedA.links.push_back(editedA); movedA.links.back().inputPin = 1;
        drag(f.canvas(), f.pin(300, true, 0), f.pin(11, false, 1));
        f.expectGraph(movedA, "Rewiring Splitter A changed independent B cable");
        action(*f.panel, "Undo"); f.expectGraph(graph, "Splitter A undo lost a port");
        action(*f.panel, "Redo"); f.expectGraph(movedA, "Splitter A redo lost a port");
        action(*f.panel, "Undo");

        auto disconnectedB = graph; disconnectedB.links.pop_back();
        drag(f.canvas(), f.pin(300, true, 1), {760, 500});
        f.expectGraph(disconnectedB, "Disconnecting Splitter B changed A or its input");
        action(*f.panel, "Undo"); f.expectGraph(graph, "Splitter B disconnect undo lost a port");

        auto movedInput = graph;
        const auto editedInput = movedInput.links[1];
        movedInput.links.erase(movedInput.links.begin() + 1);
        movedInput.links.push_back(editedInput); movedInput.links.back().destination = 13;
        drag(f.canvas(), f.pin(11, false), f.pin(13, false));
        f.expectGraph(movedInput, "Occupied input-end Splitter rewire changed its other output");
        action(*f.panel, "Undo"); f.expectGraph(graph, "Splitter input-end undo lost wiring");
        drag(f.canvas(), f.pin(300, true, 1), f.pin(300, false));
        expect(graphText(f.owner.getRoutingGraph()) == graphText(graph), "Rejected Splitter cycle replaced accepted wiring");
        expectSavedGraph(savedProcessorState(f.owner), "ActiveRoutingGraph", graph);
        expect(!findButton(*f.panel, "Undo")->isEnabled(), "Rejected Splitter cycle left a phantom undo step");
        expectPassiveControls(*f.panel);
    }
}

void multibandOutputs() {
    for (const bool neon : {false, true}) {
        Graph graph{{{1, NodeType::lead}, {100, NodeType::crossover},
                     {11, NodeType::mix}, {13, NodeType::output}},
                    {{1, 100, 0}, {100, 11, 0, 0}, {100, 11, 1, 1},
                     {100, 13, 0, 1}, {100, 13, 0, 2}, {11, 13, 0}}};
        Fixture f(graph, neon);
        setParameter(f.owner, vocalstack::toneParameterId(1, "BandCount"), 3);
        pumpTimers();
        click(f.canvas(), f.pin(100, true, 1));
        f.expectGraph(graph, "Multiband output click changed cables");
        auto expected = graph;
        expected.links.erase(expected.links.begin() + 2, expected.links.begin() + 4);
        drag(f.canvas(), f.pin(100, true, 1), {760, 500});
        f.expectGraph(expected, "Clearing Mid changed Low/High or retained Mid fanout");
        action(*f.panel, "Undo");
        f.expectGraph(graph, "Multiband clear undo lost independent ports");
        expected.links.push_back({100, 11, 1, 1});
        drag(f.canvas(), f.pin(100, true, 1), f.pin(11, false, 1));
        f.expectGraph(expected, "Mid replacement changed another band's links");
        action(*f.panel, "Undo");
        f.expectGraph(graph, "Multiband replacement undo lost independent ports");
    }
}

void voiceVisibility() {
    for (const bool neon : {false, true}) {
        const auto graph = vocalstack::defaultGraph();
        Fixture f(graph, neon);
        // Basic ignores dormant Advanced presence and always exposes exactly two voices.
        for (size_t slot = 0; slot < 8; ++slot)
            setParameter(f.owner, vocalstack::voicePresentParameterId(slot), slot >= 2 ? 1 : 0);
        setParameter(f.owner, "advancedOn", 0);
        pumpTimers();
        for (int slot = 0; slot < 8; ++slot)
            f.selected(std::uint32_t(slot + 2), "VOICE " + juce::String(slot + 1), slot < 2);
        f.expectGraph(graph, "Basic visibility changed stored voice routing");

        setParameter(f.owner, "advancedOn", 1);
        setParameter(f.owner, "voice3On", 0);
        pumpTimers();
        for (int slot = 0; slot < 8; ++slot)
            f.selected(std::uint32_t(slot + 2), "VOICE " + juce::String(slot + 1), slot >= 2);
        f.selected(4, "VOICE 3", true);
        setParameter(f.owner, vocalstack::voicePresentParameterId(2), 0);
        pumpTimers();
        expect(!labelIs(*f.panel, "VOICE 3"), "Host absence left a hidden voice selected");
        f.selected(4, "VOICE 3", false);
        setParameter(f.owner, vocalstack::voicePresentParameterId(2), 1);
        pumpTimers();
        f.selected(4, "VOICE 3", true);
        expectNear(parameterValue(f.owner, "voice3On"), 0, "Showing muted voice unmuted it");
        f.expectGraph(graph, "Presence/mute display edits changed dormant routing");
    }
}

// Keep the existing EditorTests registration for the former fold behavior.
void foldedMainChorale() {
    for (const bool neon : {false, true}) {
        const auto graph = vocalstack::defaultGraph();
        Fixture f(graph, neon);
        setParameter(f.owner, vocalstack::fxParameterId(0, "On"), 0);
        pumpTimers();
        f.selected(12, "CHORALE / MAIN", true);
        auto* enabled = findButton(*f.panel, "FX enabled");
        expect(enabled && !enabled->getToggleState(), "Bypassed Main Chorale did not show its inspector");
        f.expectGraph(graph, "Bypass changed the stored canonical chain");

        auto disconnected = graph;
        disconnected.links.erase(std::remove_if(disconnected.links.begin(), disconnected.links.end(), [](const auto& link) {
            return link.source == 12 && link.destination == 13;
        }), disconnected.links.end());
        drag(f.canvas(), f.pin(12, true), {760, 500});
        f.expectGraph(disconnected, "Dragging bypassed Chorale's output did not remove only its outgoing link");
        action(*f.panel, "Undo");
        f.expectGraph(graph, "Undo did not restore the real Chorale cable");

        f.selected(12, "CHORALE / MAIN", true);
        setParameter(f.owner, vocalstack::fxParameterId(0, "On"), 1);
        pumpTimers();
        enabled = findButton(*f.panel, "FX enabled");
        expect(enabled && enabled->getToggleState(), "Main Chorale inspector did not follow host enable");
        setParameter(f.owner, vocalstack::fxParameterId(0, "On"), 0);
        pumpTimers();
        enabled = findButton(*f.panel, "FX enabled");
        expect(labelIs(*f.panel, "CHORALE / MAIN") && enabled && !enabled->getToggleState(),
               "Host bypass hid the selected Main Chorale or left its switch on");
        f.expectGraph(graph, "Host bypass changed the stored canonical chain");

        Fixture custom(serialFxGraph(), neon);
        setParameter(custom.owner, "fx1On", 0);
        pumpTimers();
        custom.selected(100, "CHORALE 2", true);
        auto* customEnabled = findButton(*custom.panel, "FX enabled");
        expect(customEnabled && !customEnabled->getToggleState(), "Custom bypass was hidden or ignored");
        custom.expectGraph(serialFxGraph(), "Custom bypass changed saved routing");

        auto altered = graph;

        altered.links[altered.links.size() - 2] = {1, 12, 0};
        Fixture noncanonical(altered, neon);
        setParameter(noncanonical.owner, vocalstack::fxParameterId(0, "On"), 0);
        pumpTimers();
        noncanonical.selected(12, "CHORALE / MAIN", true);
        noncanonical.expectGraph(altered, "Noncanonical bypass changed saved routing");
    }
}

void toolbarLayout() {
    auto owner = std::make_unique<Processor>();
    std::unique_ptr<juce::AudioProcessorEditor> editor(owner->createEditor());
    auto* presets = vocalstack::toneUiTests::find<vocalstack::PresetBar>(*editor, [](auto&) { return true; });
    auto* routing = vocalstack::toneUiTests::find<vocalstack::RoutingPanel>(*editor, [](auto&) { return true; });
    expect(presets && routing, "Editor is missing the preset footer or Routing panel");
    auto& panel = *routing;

    const auto button = [](juce::Component& parent, const char* text) -> juce::TextButton& {
        for (auto* child : parent.getChildren())
            if (auto* result = dynamic_cast<juce::TextButton*>(child); result && result->getButtonText() == text)
                return *result;
        throw std::runtime_error(("Missing toolbar test button: " + juce::String(text)).toStdString());
    };
    const auto fontOf = [](juce::TextButton& action) {
        return action.getLookAndFeel().getTextButtonFont(action, action.getHeight());
    };
    auto& refresh = button(*presets, "Refresh");
    auto& folder = button(*presets, "Folder...");
    auto& save = button(*presets, "Save...");
    auto& first = button(panel, "+ Node");
    auto& last = button(panel, "Collapse all");
    auto& mod = button(panel, "+ Mod");
    auto& canvas = *panel.getChildComponent(0);
    for (int skin = 0; skin < 4; ++skin) {
        panel.setSize(1280, 500);
        vocalstack::updateUiTests::inheritTheme(*editor, skin);
        presets->applyTheme();
        panel.setNeon(skin == 1);
        const auto font = fontOf(refresh);
        expect(fontOf(folder) == font && fontOf(save) == font, "Preset footer action fonts differ");
        auto& toggle = button(panel, bool(owner->getRoutingLayout().getProperty("inspectorVisible", true)) ? ">" : "<");
        const auto verifyButtons = [&] {
            for (auto* text : {"+ Node", "Undo", "Redo", "Delete node", "Bypass FX", "Fit",
                               "-", "+", "Expand all", "Collapse all"}) {
                auto& action = button(panel, text);
                expect(fontOf(action) == font,
                       "Routing toolbar font differs from the preset footer: " + action.getButtonText());
                expect(juce::GlyphArrangement::getStringWidth(font, action.getButtonText()) + 8 <= action.getWidth()
                           && panel.getLocalBounds().contains(action.getBounds())
                           && !action.getBounds().intersects(toggle.getBounds()),
                       "Routing toolbar action is clipped or overlaps the inspector toggle: " + action.getButtonText());
            }
        };
        const int singleRowCanvasTop = canvas.getY();
        const int gap = button(panel, "Undo").getX() - first.getRight();
        const int singleRowWidth = last.getRight() + gap + panel.getWidth() - toggle.getX();
        panel.setSize(singleRowWidth, 500);
        verifyButtons();
        expect(first.getY() == last.getY() && canvas.getY() == singleRowCanvasTop,
               "Routing toolbar wrapped despite having room on one row");
        panel.setSize(singleRowWidth - 1, 500);
        verifyButtons();
        const int rowStride = first.getHeight() + gap;
        expect(last.getY() == first.getY() + rowStride && canvas.getY() == singleRowCanvasTop + rowStride
                   && mod.getY() > last.getBottom() && mod.getY() >= canvas.getY() && !canvas.getBounds().isEmpty(),
               "Wrapped Routing toolbar did not leave room for the hint, + Mod and canvas");
    }
}

void embeddedTabs() {
    for (const bool neon : {false, true}) {
        std::unique_ptr<Processor> ownerStorage = std::make_unique<Processor>();
        Processor& owner = *ownerStorage;
        owner.setFlash(neon);
        owner.setAdvancedEnabled(true);
        setParameter(owner, vocalstack::voicePitchParameterId(0), 7.25f);
        setParameter(owner, "voice1Gain", -9);
        setParameter(owner, "voice1On", 0);
        for (const bool expanded : {false, true}) {
            for (const bool active : {false, true}) {
                owner.setAdvancedVisible(expanded);
                setParameter(owner, "advancedOn", active ? 1 : 0);
                std::unique_ptr<juce::AudioProcessorEditor> editor(owner.createEditor());
                editor->addToDesktop(0);
                editor->setVisible(true);
                auto* routing = vocalstack::toneUiTests::find<vocalstack::RoutingPanel>(*editor, [](auto&) { return true; });
                auto* advanced = vocalstack::toneUiTests::find<vocalstack::DoublerPanel>(*editor, [](auto&) { return true; });
                expect(routing && advanced, "Editor must own its embedded routing and stack panels");
                const auto before = graphText(owner.getRoutingGraph());
                const auto windowBounds = editor->getLocalBounds();
                const auto floatingWindows = [] {
                    int count = 0;
                    auto& desktop = juce::Desktop::getInstance();
                    for (int i = 0; i < desktop.getNumComponents(); ++i)
                        if (dynamic_cast<juce::DocumentWindow*>(desktop.getComponent(i))) ++count;
                    return count;
                };
                const int windows = floatingWindows();
                juce::String firstLayout;
                for (int repeat = 0; repeat < 2; ++repeat) {
                    action(*editor, "Routing");
                    pumpTimers();
                    expect(routing->isShowing() && routing->getParentComponent() == editor.get()
                               && !routing->isOnDesktop() && routing->getPeer() == editor->getPeer(),
                           "Routing opened outside its editor");
                    expect(editor->getLocalBounds() == windowBounds
                               && routing->getBounds() == editor->getLocalBounds()
                                   .withTrimmedBottom(vocalstack::editorLayout::presetFooterHeight).reduced(18).withTrimmedTop(82),
                           "Embedded routing must use available space above the preset footer without resizing the window");
                    if (repeat == 0) firstLayout = owner.getRoutingLayout().toXmlString();
                    else expect(firstLayout == owner.getRoutingLayout().toXmlString(), "Tab switch refitted saved routing layout");
                    if (!expanded && !active && repeat == 0)
                        saveSnapshot(*editor, neon ? "editor-routing-neon.png" : "editor-routing-device.png");
                    expect(!advanced->isVisible(), "Routing tab left Advanced panel visible");
                    expect(floatingWindows() == windows, "Routing spawned a floating window");
                    expect(findButton(*editor, "Routing")->getToggleState()
                               && !findButton(*editor, "Stack")->getToggleState(), "Routing tab selection not reflected");
                    action(*editor, "Stack");
                    pumpTimers();
                    expect(!routing->isVisible() && advanced->isVisible(), "Stack must stay visible regardless of legacy drawer state");
                    expect(editor->getLocalBounds() == windowBounds, "Stack tab changed host window dimensions");
                    expect(findButton(*editor, "Stack")->getToggleState()
                               && !findButton(*editor, "Routing")->getToggleState(), "Stack tab selection not reflected");
                    expect(owner.isAdvancedVisible() == expanded && owner.settings().advanced == active,
                           "Tab switch changed Advanced visibility or activation");
                    expectNear(parameterValue(owner, vocalstack::voicePitchParameterId(0)), 7.25f, "Tabs erased dormant pitch");
                    expectNear(parameterValue(owner, "voice1Gain"), -9, "Tabs erased dormant gain");
                    expectNear(parameterValue(owner, "voice1On"), 0, "Tabs unmuted dormant voice");
                    expect(graphText(owner.getRoutingGraph()) == before, "Tabs changed routing graph");
                    expectPassiveControls(*editor);
                }
                editor->setSize(940, 560);
                const auto minimumBounds = editor->getLocalBounds();
                const auto footerBounds = juce::Rectangle<int>(18,
                    560 - vocalstack::editorLayout::presetFooterHeight + 4, 904,
                    vocalstack::PresetBar::preferredHeight);
                auto* presets = vocalstack::toneUiTests::find<vocalstack::PresetBar>(*editor, [](auto&) { return true; });
                expect(presets && presets->getBounds() == footerBounds,
                       "Minimum editor must reserve the full preset control and status rows");
                for (auto* child : presets->getChildren())
                    expect(presets->getLocalBounds().contains(child->getBounds()),
                           "Preset controls or status text extend outside the minimum footer");
                action(*editor, "Routing");
                pumpTimers();
                expect(editor->getLocalBounds() == minimumBounds
                           && routing->getBounds() == minimumBounds
                               .withTrimmedBottom(vocalstack::editorLayout::presetFooterHeight).reduced(18).withTrimmedTop(82)
                           && routing->getBottom() < presets->getY()
                           && presets->getBottom() == 556,
                       "Minimum Routing must fit above the complete footer without resizing the window");
                action(*editor, "Stack");
                pumpTimers();
                expect(editor->getLocalBounds() == minimumBounds && presets->getBounds() == footerBounds
                           && !routing->isVisible() && advanced->isVisible(),
                       "Minimum Stack tab must retain the footer and host window dimensions");
                editor->setSize(windowBounds.getWidth(), windowBounds.getHeight());
            }
        }
    }
}
} // namespace routingPolish
