#include "PluginEditor.h"
#include "GuiTestDisplay.h"
#include "ProcessorRoutingState.h"
#include <iostream>
#include <stdexcept>
#if JUCE_WINDOWS
#include <windows.h>
#endif

namespace {
using namespace vocalstack;
// Fixed-size rack fixtures deliberately exercise nested overflow independently of Stack.
constexpr int constrainedRackHeight = 388;
void expect(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
juce::Component* find(juce::Component& root, const juce::String& id) {
    if (root.getComponentID() == id) return &root;
    for (auto* child : root.getChildren()) if (auto* match = find(*child, id)) return match;
    return nullptr;
}
juce::Component* selectRackNode(juce::Component& root, uint32_t id) {
    auto* tab = find(root, "mainBusFxTab" + juce::String(id));
    expect(tab != nullptr, "routing node has a tab");
    auto* button = dynamic_cast<juce::TextButton*>(find(*tab, "mainBusFxDrag"));
    expect(button && button->onClick, "tab has a selection action");
    const auto focus = juce::Component::getCurrentlyFocusedComponent();
    button->onClick();
    auto* body = find(root, "mainBusFx" + juce::String(id));
    expect(body && body->isVisible() && button->getToggleState(), "selected tab shows its inspector");
    expect(juce::Component::getCurrentlyFocusedComponent() == focus, "tab selection is passive");
    return body;
}
void set(Processor& owner, const juce::String& id, float value) {
    auto* parameter = owner.parameters.getParameter(id); expect(parameter != nullptr, "host parameter exists");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}
void writeSnapshot(juce::Component& component, const juce::File& directory, const juce::String& name) {
    const auto image = component.createComponentSnapshot(component.getLocalBounds());
    expect(image.isValid(), "rack card snapshot is valid");
    const auto file = directory.getChildFile(name + ".png");
    auto stream = file.createOutputStream();
    expect(stream != nullptr && stream->openedOk(), "open rack screenshot output");
    stream->setPosition(0); stream->truncate();
    expect(juce::PNGImageFormat().writeImageToStream(image, *stream), "write rack screenshot PNG");
}
void tuneSnapshots(const juce::File& output) {
    auto owner = std::make_unique<Processor>();
    juce::String error;
    auto graph = mainBusFx::add(defaultGraph(false), NodeType::tune);
    expect(graph.changed && owner->setRoutingGraph(graph.graph, error), "install Tune graph");
    using P = CreativeParameter;
    const auto id = [](P p) { return creativeParameterId(1, size_t(p)); };
    MainBusFxRackPanel rack(*owner);
    rack.setSize(904, 550); rack.sync();
    auto* body = selectRackNode(rack, 100);
    expect(find(*body, id(P::tuneRetune)), "Tune tab binds Retune");
    CreativeEffectPanel panel(*owner, 1, CreativeKind::tune);
    const auto click = [&](const juce::String& name) {
        const auto visit = [&](auto&& recurse, juce::Component& root) -> bool {
            if (auto* b = dynamic_cast<juce::TextButton*>(&root))
                if (b->getButtonText() == name && b->onClick) { b->onClick(); return true; }
            for (auto* child : root.getChildren()) if (recurse(recurse, *child)) return true;
            return false;
        };
        expect(visit(visit, panel), "Tune button present");
    };
    const auto value = [&](P p) { return owner->parameters.getRawParameterValue(id(p))->load(); };
    click("Smooth"); expect(value(P::tuneRetune) == 65, "Smooth sets retune");
    click("Hard"); expect(value(P::tuneRetune) == 0, "Hard sets retune");
    click("Push"); expect(value(P::tuneImpact) == 80, "Push adds accent");
    click("C#"); expect(value(P::tuneScale) == 4 && value(P::tuneMask) == 4093, "custom scale gesture");
    juce::MemoryBlock state; owner->getStateInformation(state);
    click("Hard"); click("C#");
    owner->setStateInformation(state.getData(), int(state.getSize()));
    expect(value(P::tuneImpact) == 80 && value(P::tuneMask) == 4093, "Tune session recall");
    for (int skin = 0; skin < 4; ++skin) {
        owner->setSkin(skin); panel.getProperties().set(vocalstackThemeProperty, skin);
        panel.setNeon(skin == 1);
        for (int width : {300, 880}) {
            panel.setInspectorLayout(width < 400);
            panel.setSize(width, width < 400 ? 920 : 500);
            click(width < 400 ? "Pitch History" : "Accent Shape");
            std::vector<juce::Rectangle<int>> occupied;
            for (size_t p = size_t(P::tuneRetune); p < size_t(P::tuneMask); ++p) {
                auto* control = find(panel, id(P(p)));
                expect(control && !control->getBounds().isEmpty(), "Tune parameter has layout");
                auto bounds = panel.getLocalArea(control, control->getLocalBounds());
                expect(panel.getLocalBounds().contains(bounds), "Tune control fits its viewport");
                for (auto previous : occupied)
                    expect(!bounds.intersects(previous), "Tune controls do not overlap");
                occupied.push_back(bounds);
            }
            writeSnapshot(panel, output, "Tune-" + juce::String(skin) + "-" + juce::String(width));
        }
    }
}
void pump() {
#if JUCE_WINDOWS
    const auto until = juce::Time::getMillisecondCounter() + 40;
    do {
        MSG message;
        while (PeekMessage(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message); DispatchMessage(&message);
        }
        juce::Thread::sleep(1);
    } while (juce::Time::getMillisecondCounter() < until);
#endif
}
void tuneHistorySnapshots(const juce::File& output) {
    constexpr int rate = 48000, blockSize = 480;
    const auto owner = std::make_unique<Processor>();
    const Graph graph{{{1, NodeType::lead}, {100, NodeType::tune}, {13, NodeType::output}},
                      {{1, 100, 0}, {100, 13, 0}}};
    juce::String error;
    expect(owner->setRoutingGraph(graph, error), "publish Tune history fixture");
    using P = CreativeParameter;
    set(*owner, creativeParameterId(1, size_t(P::tuneScale)), 2);
    set(*owner, creativeParameterId(1, size_t(P::tuneImpact)), 80);
    set(*owner, creativeParameterId(1, size_t(P::tuneTail)), 55);
    owner->prepareToPlay(rate, blockSize);
    juce::Component host;
    CreativeEffectPanel panel(*owner, 1, CreativeKind::tune);
    panel.getProperties().set(vocalstackAnimationTimeOverrideProperty, 0.0);
    host.addAndMakeVisible(panel);
    const auto place = [&](int width) {
        host.removeFromDesktop();
        panel.setInspectorLayout(width < 400);
        panel.setSize(width, width < 400 ? 920 : 500);
        const auto work = guiTestDisplay::selected().userArea.reduced(12);
        const float scale = (std::min)({1.f, float(work.getWidth()) / panel.getWidth(), float(work.getHeight()) / panel.getHeight()});
        panel.setTransform(juce::AffineTransform::scale(scale));
        host.setSize(int(std::ceil(panel.getWidth() * scale)), int(std::ceil(panel.getHeight() * scale)));
        guiTestDisplay::attach(host);
        pump();
    };
    auto* history = find(panel, "tuneDisplay");
    expect(history, "production Tune history component exists");
    constexpr float notes[]{57.26f, 59.63f, 61.08f, 0.f, 67.4f, 64.27f};
    juce::AudioBuffer<float> audio(owner->getTotalNumOutputChannels(), blockSize);
    juce::MidiBuffer midi;
    double phase = 0;
    int position = 0;
    const auto feed = [&](int blocks) {
        for (int block = 0; block < blocks; ++block) {
            audio.clear();
            for (int i = 0; i < blockSize; ++i, ++position) {
                const double time = double(position) / rate;
                const int phrase = int(time / .42);
                const float note = notes[phrase % std::size(notes)];
                if (note == 0) continue;
                const double beat = time - phrase * .42;
                const double envelope = (std::min)({1., beat / .015, (.42 - beat) / .025});
                phase += juce::MathConstants<double>::twoPi * 440.0 / rate
                         * std::pow(2., (note - 69 + .18 * std::sin(34 * time)) / 12);
                const float sample = float(envelope * (.40 * std::sin(phase) + .17 * std::sin(2 * phase)));
                audio.setSample(0, i, sample);
                audio.setSample(1, i, sample);
            }
            owner->processBlock(audio, midi);
        }
        pump();
        pump();
    };
    const auto samePixels = [](const juce::Image& a, const juce::Image& b) {
        const juce::Image::BitmapData x(a, juce::Image::BitmapData::readOnly), y(b, juce::Image::BitmapData::readOnly);
        if (x.width != y.width || x.height != y.height || x.pixelStride != y.pixelStride) return false;
        for (int row = 0; row < x.height; ++row)
            if (std::memcmp(x.getLinePointer(row), y.getLinePointer(row), size_t(x.width * x.pixelStride)) != 0) return false;
        return true;
    };
    const auto plot = [&] { return history->createComponentSnapshot(history->getLocalBounds()); };
    place(880);
    // Let the visible component subscribe before producing samples.
    pump();
    for (int pass = 0; pass < 4; ++pass) feed(150);
    const auto published = std::make_unique<FxMonitorFrame>();
    expect(owner->readFxMonitor(1, *published) && published->nodeKind == int(NodeType::tune)
               && published->historySamples > 2 * published->historyBinSamples * published->history.size(),
           "Tune pitch history receives more than two full sweeps");
    expect(std::any_of(published->history.begin(), published->history.end(), [](const auto& bin) { return bin.inputPitch <= 0; })
               && std::any_of(published->history.begin(), published->history.end(), [](const auto& bin) { return bin.inputPitch > 0; }),
           "Tune history contains voiced audio and silence");
    const auto frozen = plot();
    pump(); pump(); pump();
    expect(samePixels(frozen, plot()), "Tune sweep freezes when audio stops");
    set(*owner, creativeParameterId(1, size_t(P::tuneScale)), 0);
    pump(); pump();
    expect(!samePixels(frozen, plot()), "Tune history updates highlighted scale rows without audio");
    set(*owner, creativeParameterId(1, size_t(P::tuneScale)), 2);

    for (int skin = 0; skin < 4; ++skin) {
        owner->setSkin(skin);
        panel.getProperties().set(vocalstackThemeProperty, skin);
        panel.setNeon(skin == 1);
        for (const int width : {300, 880}) {
            place(width);
            writeSnapshot(panel, output, "Tune-History-" + juce::String(skin) + "-" + juce::String(width));
        }
    }
    const auto priorEpoch = published->epoch;
    owner->releaseResources();
    owner->prepareToPlay(rate, blockSize);
    feed(20);
    expect(owner->readFxMonitor(1, *published) && published->epoch != priorEpoch
               && published->historyUsed > 0 && published->historyUsed < published->history.size(),
           "Tune sweep receives a fresh history after a processor reset");
    host.removeFromDesktop();
    owner->releaseResources();
    std::cout << "Tune pitch sweep rendered in all four skins at 300 and 880 px\n";
}
void wheelAt(juce::Component& root, juce::Component& target, float dx, float dy) {
    const auto point = root.getLocalPoint(&target, target.getLocalBounds().getCentre());
    auto* hovered = root.getComponentAt(point);
    expect(hovered != nullptr, "wheel position hits a visible component");
    const auto local = hovered->getLocalPoint(&root, point).toFloat();
    const auto now = juce::Time::getCurrentTime();
    juce::MouseEvent event{juce::Desktop::getInstance().getMainMouseSource(), local, {}, 0, 0, 0, 0, 0,
        hovered, hovered, now, local, now, 0, false};
    juce::MouseWheelDetails wheel; wheel.deltaX = dx; wheel.deltaY = dy;
    hovered->mouseWheelMove(event, wheel);
    pump();
}
juce::Viewport* viewportIn(juce::Component& root) {
    if (auto* viewport = dynamic_cast<juce::Viewport*>(&root)) return viewport;
    for (auto* child : root.getChildren()) if (auto* viewport = viewportIn(*child)) return viewport;
    return nullptr;
}
template <typename T>
T* descendant(juce::Component& root) {
    if (auto* match = dynamic_cast<T*>(&root)) return match;
    for (auto* child : root.getChildren()) if (auto* match = descendant<T>(*child)) return match;
    return nullptr;
}
struct ParameterEditGuard final : juce::AudioProcessorParameter::Listener {
    explicit ParameterEditGuard(Processor& processor) : owner(processor) {
        for (auto* parameter : owner.getParameters()) {
            values.push_back(parameter->getValue());
            parameter->addListener(this);
        }
    }
    ~ParameterEditGuard() override {
        for (auto* parameter : owner.getParameters()) parameter->removeListener(this);
    }
    void parameterValueChanged(int, float) override { ++changes; }
    void parameterGestureChanged(int, bool) override { ++gestures; }
    void check() const {
        expect(changes == 0 && gestures == 0, "UI navigation must not emit host values or gestures");
        size_t index = 0;
        for (auto* parameter : owner.getParameters())
            expect(parameter->getValue() == values[index++], "UI navigation must preserve every parameter");
    }
    Processor& owner;
    std::vector<float> values;
    int changes = 0, gestures = 0;
};
void collectViewports(juce::Component& root, std::vector<juce::Viewport*>& result) {
    if (auto* viewport = dynamic_cast<juce::Viewport*>(&root)) result.push_back(viewport);
    for (auto* child : root.getChildren()) collectViewports(*child, result);
}
void editorHitTestedWheelRegressions() {
    auto storage = std::make_unique<Processor>(); auto& owner = *storage;
    auto graph = defaultGraph();
    const std::array creativeTypes{NodeType::granular, NodeType::reverb, NodeType::delay,
        NodeType::compressor, NodeType::bitcrusher};
    for (auto type : {NodeType::granular, NodeType::reverb, NodeType::delay, NodeType::compressor,
                      NodeType::bitcrusher, NodeType::waveshaper, NodeType::gain, NodeType::stereo}) {
        auto edit = mainBusFx::add(graph, type);
        expect(edit.changed, "add effects for real-editor nested wheel fixture"); graph = std::move(edit.graph);
    }
    juce::String error; expect(owner.setRoutingGraph(graph, error), "accept real-editor wheel graph");
    for (int skin = 0; skin < 4; ++skin) {
        owner.setSkin(skin);
        Editor editor(owner);
        editor.setSize(940, 560);
        editor.setVisible(true);
        auto* stack = dynamic_cast<juce::Viewport*>(find(editor, "stackViewport"));
        auto* row = dynamic_cast<juce::Viewport*>(find(editor, "mainBusFxRowViewport"));
        auto* rack = find(editor, "mainBusFxRack");
        expect(stack && row && rack, "real editor contains Stack and nested FX row");
        expect(stack->getViewedComponent()->getHeight() > stack->getViewHeight(), "Stack ancestor must have vertical overflow");
        expect(row->getViewedComponent()->getWidth() > row->getViewWidth(), "FX row must have horizontal overflow");
        std::vector<juce::Viewport*> viewports; collectViewports(editor, viewports);
        ParameterEditGuard parameters(owner);
        const auto routingBefore = processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString();
        int cases = 0;
        const auto dispatch = [&](juce::Component& target, juce::Point<int> targetPoint, float deltaY,
                                  juce::Viewport* expectedMover, const juce::String& description) {
            const auto require = [&](bool value, const juce::String& reason) {
                if (!value) throw std::runtime_error(("Editor skin " + juce::String(skin) + " / " + description + ": " + reason).toStdString());
            };
            const auto editorPoint = editor.getLocalPoint(&target, targetPoint);
            require(editor.getLocalBounds().contains(editorPoint), "wheel point lies inside editor");
            auto* hit = editor.getComponentAt(editorPoint);
            require(hit == &target, "wheel must hit the intended rendered surface, not a clipped child or parent");
            require(dynamic_cast<juce::Slider*>(hit) == nullptr, "regression must not dispatch directly to a slider");
            std::vector<juce::Point<int>> positions;
            for (auto* viewport : viewports) positions.push_back(viewport->getViewPosition());
            const auto focus = juce::Component::getCurrentlyFocusedComponent();
            const auto layout = owner.getRoutingLayout().toXmlString();
            const auto local = hit->getLocalPoint(&editor, editorPoint).toFloat();
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent event{juce::Desktop::getInstance().getMainMouseSource(), local, {}, 0, 0, 0, 0, 0,
                hit, hit, now, local, now, 0, false};
            juce::MouseWheelDetails wheel; wheel.deltaY = deltaY;
            hit->mouseWheelMove(event, wheel);
            int moved = 0;
            for (size_t i = 0; i < viewports.size(); ++i) {
                const auto after = viewports[i]->getViewPosition();
                require(after.x == positions[i].x, "vertical wheel must not move ANY horizontal axis, including FX rack");
                if (viewports[i] == expectedMover) {
                    require(deltaY < 0 ? after.y > positions[i].y : after.y < positions[i].y,
                            "expected viewport must move in the wheel direction");
                } else require(after == positions[i], "a different viewport moved or one event scrolled two viewports");
                if (after != positions[i]) ++moved;
            }
            require(moved == (expectedMover ? 1 : 0), "exactly the appropriate viewport moves once (none at absolute edge)");
            require(juce::Component::getCurrentlyFocusedComponent() == focus, "hover wheel must not claim focus");
            require(owner.getRoutingLayout().toXmlString() == layout, "hover must not select, reorder or edit layout state");
            require(processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == routingBefore,
                    "hover must not edit routing");
            parameters.check();
            ++cases;
        };
        const auto centre = [&](juce::Component& target, float deltaY, juce::Viewport* expectedMover, const juce::String& description) {
            dispatch(target, target.getLocalBounds().getCentre(), deltaY, expectedMover, description);
        };
        // Exercise Editor::Style's actual numeric labels, not a substitute look-and-feel
        // or Slider::mouseWheelMove. Every point is hit-tested through the whole editor.
        expect(knobParameterIds.size() == 6, "cover all six main knobs");
        for (const auto* id : knobParameterIds) {
            const bool inLead = id == knobParameterIds.front();
            auto* toggle = dynamic_cast<juce::TextButton*>(find(editor, "collapseVoices"));
            if (inLead) {
                expect(toggle && toggle->onClick, "Gain Rider wheel test can open Lead");
                toggle->onClick();
            }
            auto* slider = dynamic_cast<juce::Slider*>(find(editor, id));
            expect(slider != nullptr, "main knob exists in real editor");
            auto* label = descendant<juce::Label>(*slider);
            expect(label && label->isVisible() && !label->getText().isEmpty(), "main knob has rendered numeric value label");
            expect(label->getCurrentTextEditor() == nullptr, "numeric wheel test starts without text entry");
            const int labelY = stack->getViewedComponent()->getLocalPoint(label, label->getLocalBounds().getCentre()).y;
            const int start = inLead ? juce::jmax(0, labelY - stack->getViewHeight() / 2) : 0;
            stack->setViewPosition(0, start);
            centre(*label, -.3f, stack, juce::String(id) + " numeric label scrolls Stack down without click");
            stack->setViewPosition(0, start + 80);
            centre(*label, .3f, stack, juce::String(id) + " numeric label scrolls Stack up without click");
            if (!inLead) {
                stack->setViewPosition(0, 0);
                centre(*label, .3f, nullptr, juce::String(id) + " numeric label at Stack top stays clamped");
            }
            expect(label->getCurrentTextEditor() == nullptr, "wheel never opens numeric text entry");
            if (inLead) toggle->onClick();
        }
        for (size_t effect = 0; effect < creativeTypes.size(); ++effect) {
            auto* card = selectRackNode(editor, uint32_t(100 + effect));
            expect(card != nullptr, "creative card exists in actual editor");
            auto* body = viewportIn(*card);
            auto* visual = descendant<CreativeEffectVisual>(*card);
            expect(body && visual, "creative card has its full visual and inner viewport");
            auto* tab = find(editor, "mainBusFxTab" + juce::String(100 + int(effect)));
            auto* header = find(*tab, "mainBusFxDrag");
            expect(header != nullptr, "creative node has a selectable drag tab");
            const auto prefix = CreativeEffectPanel::effectName(creativeKind(creativeTypes[effect])) + " / ";
            const auto reset = [&] {
                const int maximum = stack->getViewedComponent()->getHeight() - stack->getViewHeight();
                stack->setViewPosition(0, juce::jmin(maximum - 20, rack->getY() - 16));
                row->setViewPosition(juce::jmax(0, tab->getRight() - row->getViewWidth()), 0);
                body->setViewPosition(0, 0);
            };
            const int innerRange = body->getViewedComponent()->getHeight() - body->getViewHeight();
            reset();
            centre(*visual, .3f, stack, prefix + "visual at inner top scrolls Stack up");
            reset();
            centre(*visual, -.3f, innerRange > 0 ? body : stack, prefix + "visual scrolls only the viewport with range");
            reset();
            centre(*header, -.3f, stack, prefix + "tab scrolls Stack, not the row");
            reset();
            dispatch(*card, {2, 16}, -.3f, stack, prefix + "card border scrolls Stack");
            reset();
            dispatch(*rack, {2, 16}, .3f, stack, prefix + "rack background scrolls Stack");
            if (innerRange > 0) {
                reset();
                body->setViewPosition(0, 1);
                centre(*visual, .3f, body, prefix + "one pixel from inner top consumes wheel without moving Stack");
            }

        }
        parameters.check();
        std::cout << "Editor hit-tested wheel regressions: skin " << skin << ", " << cases << " cases passed" << std::endl;
    }
}
void stackRackGeometry() {
    const auto empty = defaultGraph(false);
    auto graph = defaultGraph();
    const std::array types{NodeType::waveshaper, NodeType::bitcrusher, NodeType::compressor,
        NodeType::delay, NodeType::reverb, NodeType::granular, NodeType::equalizer, NodeType::gain,
        NodeType::stereo, NodeType::gate, NodeType::xpFilter, NodeType::synthFilter,
        NodeType::convolution, NodeType::saturator, NodeType::spectralMorph};
    for (auto type : types) {
        auto edit = mainBusFx::add(graph, type);
        expect(edit.changed, "install every supported rack FX for geometry coverage");
        graph = std::move(edit.graph);
    }
    const auto effects = mainBusFx::discover(graph).effects;
    expect(effects.size() == 16, "geometry coverage includes all 16 FX types");
    std::cout << "OFFSCREEN Stack rack geometry: no physical monitor placement\n";
    for (int skin = 0; skin < 4; ++skin) {
        auto storage = std::make_unique<Processor>(); auto& owner = *storage;
        const auto publish = [&](const Graph& next) {
            juce::String error;
            expect(owner.setRoutingGraph(next, error), "publish Stack rack geometry fixture");
        };
        owner.setSkin(skin);
        Editor editor(owner);
        editor.setSize(editorLayout::editorWidth, 560);
        editor.setVisible(true);
        auto* stack = dynamic_cast<juce::Viewport*>(find(editor, "stackViewport"));
        auto* rack = dynamic_cast<MainBusFxRackPanel*>(find(editor, "mainBusFxRack"));
        auto* routing = descendant<RoutingPanel>(editor);
        auto* voices = descendant<DoublerPanel>(editor);
        auto* banner = find(editor, "stackAssignmentBanner");
        auto* done = find(editor, "stackAssignmentDone");
        auto* add = dynamic_cast<juce::TextButton*>(find(editor, "mainBusAddFx"));
        auto* row = find(editor, "mainBusFxRowViewport");
        expect(stack && rack && routing && voices && banner && done && add && row, "Stack geometry components exist");
        auto* canvas = stack->getViewedComponent();
        const auto checkCanvas = [&] {
            expect(canvas->getHeight() == rack->getBottom() + editorLayout::stackBottomPadding,
                   "outer Stack content tracks rack height exactly");
            expect(rack->getY() > voices->getBottom() && canvas->getLocalBounds().contains(rack->getBounds()),
                   "rack is after the complete voice section and inside the outer canvas");
        };
        if (!owner.settings().voiceSettings[0].present) expect(owner.addVoice(), "Add Voice 1 for the tab fixture");
        voices->sync();
        auto* lead = find(editor, "leadCard");
        auto* voice = find(editor, "voice1Card");
        auto* leadTab = dynamic_cast<juce::TextButton*>(find(editor, "leadCardTab"));
        auto* voiceTab = dynamic_cast<juce::TextButton*>(find(editor, "voice1CardTab"));
        auto* on = dynamic_cast<juce::TextButton*>(find(editor, "leadOn"));
        auto* voiceOn = dynamic_cast<juce::TextButton*>(find(editor, voiceParameterId(0, 0)));
        auto* collapse = dynamic_cast<juce::TextButton*>(find(editor, "collapseVoices"));
        auto* gainRider = find(editor, "gainRiderControls");
        auto* masterMatch = find(editor, "masterGainMatchControls");
        auto* relearn = dynamic_cast<juce::TextButton*>(find(editor, "masterGainMatchRelearn"));
        const auto buttonWithText = [](juce::Component& parent, const juce::String& text) {
            for (auto* child : parent.getChildren())
                if (auto* button = dynamic_cast<juce::TextButton*>(child); button && button->getButtonText() == text)
                    return button;
            return static_cast<juce::TextButton*>(nullptr);
        };
        auto* pasteButton = buttonWithText(*canvas, "Paste");
        auto* stackButton = buttonWithText(*canvas, "Stack");
        auto* routingButton = buttonWithText(*canvas, "Routing");
        auto* resetVoices = buttonWithText(*voices, "Reset to Basic");
        auto* addVoice = buttonWithText(*voices, "+ Add voice");
        auto* monitor = descendant<VoiceMonitor>(*voices);
        auto* tabRow = find(editor, "voiceTabs");
        auto* voiceViewport = dynamic_cast<juce::Viewport*>(find(editor, "voiceTabStrip"));
        expect(tabRow && voiceViewport && lead && voice && leadTab && voiceTab && on && voiceOn && collapse
                   && gainRider && masterMatch && relearn && pasteButton && stackButton && routingButton
                   && resetVoices && addVoice && monitor,
               "Compact voice tabs, advanced header and master controls exist");
        routingButton->onClick();
        routing->selectVoice(VoiceControls::leadSlot);
        stackButton->onClick();
        const auto routingSelection = [&] {
            const auto layout = owner.getRoutingLayout();
            return std::array{int(layout.getProperty("selectedNode", 0)),
                              int(layout.getProperty("selectedVoiceSlot", -99))};
        };
        const auto selectedLead = routingSelection();
        expect(selectedLead[0] != 0 && selectedLead[1] == VoiceControls::leadSlot,
               "Routing has an explicit Lead selection before Stack interactions");
        const auto headerBounds = [&] {
            return std::array{canvas->getLocalArea(monitor, monitor->getLocalBounds()),
                              canvas->getLocalArea(resetVoices, resetVoices->getLocalBounds()),
                              canvas->getLocalArea(addVoice, addVoice->getLocalBounds()),
                              canvas->getLocalArea(collapse, collapse->getLocalBounds())};
        };
        const auto normalHeader = headerBounds();
        expect(std::all_of(normalHeader.begin(), normalHeader.end(), [](auto bounds) { return !bounds.isEmpty(); }),
               "Advanced header actions and monitor have nonempty bounds at the normal width");
        const int normalRackWidth = rack->getWidth();
        const int normalVoiceViewportWidth = voiceViewport->getWidth();
        const auto checkWidths = [&](int width) {
            expect(rack->getWidth() == normalRackWidth && headerBounds() == normalHeader,
                   "FX rack, advanced header actions and monitor keep their normal-width geometry");
            expect(voiceViewport->getWidth() == normalVoiceViewportWidth + width - editorLayout::editorWidth,
                   "Only the voice viewport gains the extra Stack width");
        };
        const auto expectHit = [&](juce::Component& component) {
            // The minimum-height fixture clips even the compact tab strip. Give the
            // hit test enough vertical room without changing horizontal overflow.
            const int height = editor.getHeight();
            const auto stackPosition = stack->getViewPosition();
            const int stripX = voiceViewport->getViewPositionX();
            const int room = editorLayout::presetFooterHeight + voices->getY() + voiceLayout::collapsedHeight
                + scrollbarMetrics::voiceStrip + 8;
            editor.setSize(editor.getWidth(), juce::jmax(height, room));
            stack->setViewPosition(0, 0);
            voiceViewport->setViewPosition(stripX, 0);
            const auto point = editor.getLocalPoint(&component, component.getLocalBounds().getCentre());
            auto* hit = editor.getComponentAt(point);
            if (hit != &component) {
                const auto actual = hit == nullptr ? juce::String("<none>")
                    : hit->getComponentID().isNotEmpty() ? hit->getComponentID() : "<unnamed: " + hit->getName() + ">";
                throw std::runtime_error(("Stack hit target " + component.getComponentID() + " at "
                    + point.toString() + " hit " + actual + " (skin " + juce::String(skin) + ", width "
                    + juce::String(editor.getWidth()) + ")").toStdString());
            }
            editor.setSize(editor.getWidth(), height);
            stack->setViewPosition(stackPosition);
            voiceViewport->setViewPosition(stripX, 0);
        };
        const auto gainRiderShown = [&] {
            for (auto* part = gainRider; part != &editor; part = part->getParentComponent())
                if (part == nullptr || !part->isVisible()) return false;
            return true;
        };
        for (int width : {editorLayout::editorWidth, 1440}) {
            editor.setSize(width, 560);
            checkWidths(width);
            const auto relearnBounds = canvas->getLocalArea(relearn, relearn->getLocalBounds());
            expect(masterMatch->isVisible() && relearn->isVisible() && !relearnBounds.isEmpty()
                       && relearn->getParentComponent() == masterMatch
                       && masterMatch->getBounds().contains(relearnBounds)
                       && masterMatch->getX() > pasteButton->getRight()
                       && masterMatch->getRight() < editorLayout::trueMixCaption.getX(),
                   "Master Gain Match and its nonempty Relearn button fit between Paste and True Mix");
            const auto collapsed = [&] { return tabRow->isVisible() && !lead->isVisible() && !voice->isVisible(); };
            const auto expanded = [&] { return !tabRow->isVisible() && lead->isVisible() && voice->isVisible(); };
            expect(collapsed() && collapse->isEnabled() && collapse->getButtonText() == "Expand Voices",
                   "Stack starts compact and can expand from the header button");
            expect(leadTab->getParentComponent()->getWidth() == voiceLayout::tabWidth,
                   "Tabs keep a compact width at either window size");
            expect(!leadTab->getToggleState() && !voiceTab->getToggleState(),
                   "Routing selection does not highlight either compact Stack tab");
            const auto checkSwitch = [&](juce::TextButton& button, juce::TextButton& other) {
                expectHit(button);
                auto* edited = owner.parameters.getRawParameterValue(button.getComponentID());
                auto* untouched = owner.parameters.getRawParameterValue(other.getComponentID());
                expect(edited && untouched, "Both voice switches have host bindings");
                const float previousOther = untouched->load();
                const bool enabled = button.getToggleState();
                button.setToggleState(!enabled, juce::sendNotificationSync);
                expect(collapsed() && (edited->load() > .5f) == !enabled && untouched->load() == previousOther,
                       "Compact switch edits only its voice without expanding the section");
                button.setToggleState(enabled, juce::sendNotificationSync);
            };
            checkSwitch(*on, *voiceOn);
            checkSwitch(*voiceOn, *on);
            expect(routingSelection() == selectedLead, "Compact switches do not change Routing selection");
            ParameterEditGuard layoutParameters(owner);
            for (auto* trigger : {leadTab, voiceTab, collapse}) {
                expectHit(*trigger);
                const auto routingBefore = owner.getRoutingLayout().toXmlString();
                trigger->onClick();
                expect(owner.getRoutingLayout().toXmlString() == routingBefore,
                       "Expanding Stack voices does not write Routing layout or selection");
                expect(expanded() && collapse->getButtonText() == "Collapse Voices" && gainRiderShown(),
                       "Either tab body or the header button expands every card");
                expect(lead->getWidth() == 282 && lead->getHeight() == 278
                           && voice->getWidth() == 172 && voice->getHeight() == 278
                           && lead->getY() == voice->getY() && voice->getX() == lead->getRight() + 8,
                       "Expanded cards restore the original dimensions and single-row spacing");
                expect(gainRider->getParentComponent() == lead && on->getParentComponent() == lead,
                       "Gain Rider stays inside Lead; the switch moves from tab to card");
                expect(!leadTab->getToggleState() && !voiceTab->getToggleState(),
                       "Opening a tab does not give it a selection highlight");
                checkWidths(width);
                checkCanvas();
                expectHit(*collapse);
                collapse->onClick();
                expect(collapsed() && !gainRiderShown() && collapse->getButtonText() == "Expand Voices"
                           && on->getParentComponent() == leadTab->getParentComponent()
                           && voiceOn->getParentComponent() == voiceTab->getParentComponent(),
                       "Header button replaces the cards with compact tabs and their switches");
            }
            layoutParameters.check();
            expect(stack->getVerticalScrollBar().getRight() == stack->getWidth(), "Stack scrollbar stays against the right edge");
        }
        editor.setSize(editorLayout::editorWidth, 560);
        while (!owner.settings().voiceSettings[7].present)
            expect(owner.addVoice(), "Fill all eight generated voice slots for overflow coverage");
        voices->sync();
        auto* lastTab = dynamic_cast<juce::TextButton*>(find(editor, "voice8CardTab"));
        expect(lastTab && lastTab->onClick && voiceViewport->getHorizontalScrollBar().isVisible(),
               "Compact tabs scroll horizontally when all voices are present");
        voiceViewport->setViewPosition(voiceViewport->getViewedComponent()->getWidth(), 0);
        expectHit(*lastTab);
        const auto routingBeforeLastTab = owner.getRoutingLayout().toXmlString();
        lastTab->onClick();
        expect(!lastTab->getToggleState() && owner.getRoutingLayout().toXmlString() == routingBeforeLastTab,
               "Opening Voice 8 scrolls without selecting it in Stack or Routing");
        expect(voiceViewport->getHorizontalScrollBar().isVisible()
                   && !voiceViewport->getVerticalScrollBar().isVisible(),
               "Full-size voice cards scroll horizontally, not vertically");
        auto* previous = lead;
        for (int slot = 1; slot <= 8; ++slot) {
            auto* card = find(editor, "voice" + juce::String(slot) + "Card");
            expect(card && card->isVisible() && card->getParentComponent() == voiceViewport->getViewedComponent()
                                   && card->getWidth() == 172 && card->getHeight() == 278
                       && card->getY() == lead->getY() && card->getX() == previous->getRight() + 8,
                   "Every generated voice stays on the same full-size row with 8 px gaps");
            previous = card;
        }
        expect(voiceViewport->getViewPositionX() > 0 && voiceViewport->getViewArea().contains(previous->getBounds()),
               "Opening the last tab scrolls far enough to reveal all of Voice 8");
        collapse->onClick();
        checkCanvas();
        const int emptyHeight = rack->getHeight();
        expect(emptyHeight == MainBusFxRackPanel::emptyHeight && emptyHeight <= 50
                   && !row->isVisible() && add->isEnabled() && add->getButtonText() == "Add FX"
                   && rack->getLocalBounds().contains(add->getBounds()),
               "empty rack is a single compact, usable Add FX row");

        ModulationState modulation; modulation.modulators.push_back({1});
        juce::String error;
        expect(owner.setModulationState(modulation, error), "install assignment fixture");
        owner.beginModulationAssignment(1);
        for (int i = 0; i < 4 && !banner->isVisible(); ++i) pump();
        expect(banner->isVisible() && done->isVisible() && banner->getRight() < done->getX()
                   && banner->getBottom() < voices->getY() && done->getBottom() < voices->getY(),
               "active Stack assignment row fits above voices without overlapping Done");
        for (auto* child : canvas->getChildren()) {
            if (!child->isVisible() || child == banner || child == done) continue;
            expect(!child->getBounds().intersects(banner->getBounds())
                       && !child->getBounds().intersects(done->getBounds()),
                   "visible Stack controls do not overlap assignment row");
        }
        owner.endModulationAssignment();

        publish(graph); rack->sync(); checkCanvas();
        const auto shortHeight = rack->getHeight();
        expect(shortHeight > emptyHeight, "first insertion grows the rack");
        int fit = 0, tallest = 0;
        for (auto id : effects) {
            auto* card = selectRackNode(editor, id);
            checkCanvas();
            expect(rack->getHeight() == rack->preferredHeightForWidth(rack->getWidth())
                       && card->getHeight() <= MainBusFxRackPanel::maxInspectorHeight,
                   "selected content controls Stack rack height within the outlier cap");
            tallest = juce::jmax(tallest, rack->getHeight());
            std::vector<juce::Viewport*> viewports; collectViewports(*card, viewports);
            expect(!viewports.empty(), "every FX has mounted controls");
            bool innerOverflow = false;
            for (auto* viewport : viewports) {
                auto* content = viewport->getViewedComponent();
                if (!content || content->getHeight() <= viewport->getViewHeight()) continue;
                innerOverflow = true;
                expect(viewport->getVerticalScrollBar().isVisible(), "capped content remains scrollable");
            }
            if (!innerOverflow) ++fit;
            else expect(card->getHeight() == MainBusFxRackPanel::maxInspectorHeight,
                        "only capped outliers may require inner vertical scrolling");
            stack->setViewPosition(0, canvas->getHeight());
            expect(stack->getViewArea().contains(rack->getBounds().getBottomLeft()),
                   "outer Stack scroll reaches the end of each FX");
        }
        std::cout << "Stack skin " << skin << ": " << fit << '/' << effects.size() << " FX fit without inner scrolling\n";
        expect(size_t(fit) * 10 >= effects.size() * 9, "at least 90% of FX fit without inner scrolling");
        expect(tallest > shortHeight, "different effect content produces different rack heights");
        const auto delayId = *std::find_if(effects.begin(), effects.end(), [&](auto id) {
            return mainBusFx::find(graph, id)->type == NodeType::delay;
        });
        selectRackNode(editor, delayId);
        const auto normalHeight = rack->getHeight();
        const int normalRowWidth = row->getWidth();
        editor.setSize(1440, 560);
        checkWidths(1440);
        expect(rack->getHeight() == normalHeight && row->getWidth() == normalRowWidth,
               "A populated rack keeps its inspector height and FX row width in a wider Stack");
        editor.setSize(editorLayout::editorWidth, 560);
        expect(rack->preferredHeightForWidth(560) > normalHeight && rack->getHeight() == normalHeight,
               "measuring the stacked narrow layout accounts for wrapping without resizing the live rack");
        selectRackNode(editor, effects.front());
        expect(rack->getHeight() == shortHeight, "returning to a short tab shrinks the rack again");
        publish(empty); rack->sync(); checkCanvas();
        expect(rack->getHeight() == emptyHeight && !row->isVisible()
                   && stack->getViewPositionY() + stack->getViewHeight() <= canvas->getHeight(),
               "removing the last FX restores the compact row and clamps outer scroll");
    }
}
void tabSelectionLifecycleRegressions(Processor& owner) {
    auto graph = mainBusFx::add(defaultGraph(), NodeType::granular).graph;
    graph = mainBusFx::add(graph, NodeType::granular).graph;
    juce::String error;
    expect(owner.setRoutingGraph(graph, error), "accept tab lifecycle fixture");
    RoutingPanel routing(owner);
    MainBusFxRackPanel rack(owner);
    rack.commitGraph = [&](const Graph& candidate, juce::String& rejection) {
        return routing.commitExternalGraphEdit(candidate, rejection);
    };
    rack.sync(); rack.setBounds(0, 0, 904, constrainedRackHeight);
    guiTestDisplay::attach(rack); pump();
    auto* first = selectRackNode(rack, 100);
    auto* second = find(rack, "mainBusFx101");
    auto* body = viewportIn(*first);
    body->setViewPosition(0, 80);
    const auto scroll = body->getViewPosition();
    const auto before = processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString();
    selectRackNode(rack, 101); selectRackNode(rack, 100);
    expect(body->getViewPosition() == scroll && find(rack, "mainBusFx101") == second,
           "duplicate tabs preserve independent inspector identity and scroll");
    expect(processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == before,
           "tab clicks never publish topology");
    auto* bypass = dynamic_cast<juce::TextButton*>(find(*find(rack, "mainBusFxTab101"), fxParameterId(2, "On")));
    expect(bypass != nullptr, "duplicate tab has a separate host-bound bypass button");
    bypass->setToggleState(!bypass->getToggleState(), juce::sendNotificationSync);
    expect(first->isVisible() && !second->isVisible(), "bypassing another instance does not select it");
    expect(processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == before,
           "bypass edits parameters without rewriting graph order");

    struct GestureProbe final : juce::AudioProcessorParameter::Listener {
        explicit GestureProbe(juce::RangedAudioParameter& p) : parameter(p) { parameter.addListener(this); }
        ~GestureProbe() override { parameter.removeListener(this); }
        void parameterValueChanged(int, float) override {}
        void parameterGestureChanged(int, bool starting) override { starting ? ++begins : ++ends; }
        juce::RangedAudioParameter& parameter;
        int begins = 0, ends = 0;
    } probe(*owner.parameters.getParameter(creativeParameterId(1, size_t(CreativeParameter::granularPitch))));
    auto* slider = dynamic_cast<juce::Slider*>(find(*first, creativeParameterId(1, size_t(CreativeParameter::granularPitch))));
    expect(slider != nullptr, "selected inspector has its host-bound pitch knob");
    const auto now = juce::Time::getCurrentTime();
    const auto point = slider->getLocalBounds().getCentre().toFloat();
    const juce::MouseEvent down{juce::Desktop::getInstance().getMainMouseSource(), point,
        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 0, 0, 0, 0, 0,
        slider, slider, now, point, now, 1, false};
    slider->mouseDown(down);
    slider->mouseDrag(down.withNewPosition(point.translated(0, -20)));
    expect(probe.begins == 1 && probe.ends == 0, "fixture opens a real host parameter gesture");
    selectRackNode(rack, 101);
    expect(probe.ends == 1, "hiding an inspector closes its active host gesture");
    selectRackNode(rack, 100);
    expect(probe.ends == 1, "returning to an inspector does not emit an extra gesture end");

    auto reordered = mainBusFx::move(owner.getRoutingGraph(), 100, 0);
    expect(owner.setRoutingGraph(reordered.graph, error), "external tab reorder accepted"); rack.sync();
    expect(first->isVisible() && find(rack, "mainBusFx100") == first,
           "external reorder retains the selected node and inspector");
    auto* tab = find(rack, "mainBusFxTab100");
    auto* handle = find(*tab, "mainBusFxDrag");
    const auto start = handle->getLocalBounds().getCentre().toFloat();
    const juce::MouseEvent dragStart{juce::Desktop::getInstance().getMainMouseSource(), start,
        juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 0, 0, 0, 0, 0,
        handle, handle, now, start, now, 1, true};
    handle->mouseDown(dragStart);
    const auto dragEnd = dragStart.withNewPosition(start.translated(float(tab->getWidth() + MainBusFxRackPanel::tabGap), 0));
    handle->mouseDrag(dragEnd);
    auto external = mainBusFx::move(owner.getRoutingGraph(), 101, 0);
    expect(owner.setRoutingGraph(external.graph, error), "external edit during tab drag accepted");
    const auto externalState = processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString();
    handle->mouseUp(dragEnd); pump(); rack.sync();
    expect(processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == externalState,
           "stale tab drag never overwrites externally changed order");
    expect(first->isVisible(), "external order change keeps selection stable");

    const auto removeTab = [&](uint32_t id) {
        auto* nodeTab = find(rack, "mainBusFxTab" + juce::String(id));
        auto* button = dynamic_cast<juce::TextButton*>(find(*nodeTab, "mainBusFxRemove"));
        expect(button && button->isEnabled(), "tab has a separate enabled remove action");
        button->onClick(); pump(); rack.sync();
        expect(!find(rack, "mainBusFx" + juce::String(id)) && !find(rack, "mainBusFxTab" + juce::String(id)),
               "remove deletes both tab and inspector for that real node");
    };
    removeTab(101);
    expect(first->isVisible(), "removing an unselected tab leaves selection unchanged");
    auto inserted = mainBusFx::add(owner.getRoutingGraph(), NodeType::granular);
    expect(inserted.changed && owner.setRoutingGraph(inserted.graph, error), "external duplicate insertion accepted"); rack.sync();
    expect(find(rack, "mainBusFx101")->isVisible() && !first->isVisible(), "new effect automatically selects its own inspector");
    removeTab(101);
    expect(find(rack, "mainBusFx12")->isVisible(), "removing the last selected tab selects its previous neighbor");
    selectRackNode(rack, 100);
    slider->mouseDown(down); slider->mouseDrag(down.withNewPosition(point.translated(0, -20)));
    expect(probe.begins == 2 && probe.ends == 1, "fixture opens a gesture before node destruction");
    removeTab(100);
    expect(probe.ends == 2, "destroying an inspector closes its active host gesture before attachments die");
    expect(find(rack, "mainBusFx12")->isVisible(), "removing the first selected tab selects its next neighbor");
    removeTab(12);
    expect(mainBusFx::discover(owner.getRoutingGraph()).effects.empty(), "last tab can be removed safely");
    expect(find(rack, "mainBusAddFx")->isEnabled(), "empty tab strip still permits adding FX");
}
void tabbedInspectorsAndScreenshots(Processor& owner, const juce::File& output) {
    auto graph = defaultGraph();
    const std::array types{NodeType::granular, NodeType::reverb, NodeType::delay,
        NodeType::compressor, NodeType::bitcrusher, NodeType::waveshaper, NodeType::equalizer,
        NodeType::gain, NodeType::stereo, NodeType::gate, NodeType::xpFilter, NodeType::synthFilter,
        NodeType::spatialEq, NodeType::autoLevel};
    for (const auto type : types) {
        auto edit = mainBusFx::add(graph, type); expect(edit.changed, "add screenshot/test effect"); graph = std::move(edit.graph);
    }
    juce::String error; expect(owner.setRoutingGraph(graph, error), "all ordinary effects in same rack");
    RoutingPanel routing(owner);
    MainBusFxRackPanel rack(owner);
    rack.commitGraph = [&](const Graph& candidate, juce::String& rejection) { return routing.commitExternalGraphEdit(candidate, rejection); };
    rack.sync(); rack.setBounds(0, 0, 904, constrainedRackHeight);
    guiTestDisplay::attach(rack); rack.toFront(false); pump();
    auto* row = dynamic_cast<juce::Viewport*>(find(rack, "mainBusFxRowViewport"));
    expect(row && row->getHorizontalScrollBar().isVisible(), "rack has horizontal overflow");
    expect(row->getHeight() == 42, "tab header includes its overflow scrollbar within 42px");
    const auto before = processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString();
    for (const auto& node : graph.nodes) if (mainBusFx::eligible(node.type)) {
        auto* card = selectRackNode(rack, node.id);
        expect(card->getWidth() == rack.getWidth() - 12, "selected inspector uses the full rack width");
        expect(card->getY() >= row->getBottom(), "selected inspector is below the tab strip");
        for (const auto id : mainBusFx::discover(graph).effects) {
            auto* other = find(rack, "mainBusFx" + juce::String(id));
            expect(other && other->isVisible() == (id == node.id), "only the selected body is rendered");
        }
        auto* tab = find(rack, "mainBusFxTab" + juce::String(node.id));
        expect(row->getViewArea().contains(tab->getBounds()), "selection reveals the entire tab in horizontal overflow");
        expect(find(*card, "mainBusFxDetails") == nullptr, "no Details gate or duplicate primary controls");
        auto* body = viewportIn(*card); expect(body != nullptr, "full card body scrolls vertically");
        const auto checkParameter = [&](const juce::String& id) {
            auto* control = find(*card, id);
            if (!control) throw std::runtime_error((card->getName() + ": missing " + id).toStdString());
            const auto count = [&](auto&& self, juce::Component& parent) -> int {
                int total = parent.getComponentID() == id ? 1 : 0;
                for (auto* child : parent.getChildren()) total += self(self, *child);
                return total;
            };
            expect(count(count, *card) == 1, "each parameter has one card control, not a duplicate primary strip");
            // Inactive Delay time controls share a lane with the active mode.
            if (!control->isShowing()) return;
            const auto bounds = body->getViewedComponent()->getLocalArea(control, control->getLocalBounds());
            body->setViewPosition(0, bounds.getY());
            expect(body->getViewArea().intersects(bounds), ("visible full-panel parameter is reachable: " + id).toRawUTF8());
        };
        const auto slot = size_t(routingFxSlot(node.id));
        if (node.type == NodeType::gain) {
            auto* mix = find(*card, fxParameterId(slot, "Mix"));
            expect(mix && mix->isShowing(), "Gain keeps the shared Mix visible at full Wet");
            set(owner, fxParameterId(slot, "Mix"), 73); pump(); pump();
            expect(mix->isShowing(), "legacy Gain Wet automation reveals its original attachment");
        }
        if (node.type == NodeType::stereo) {
            const auto id = stereoMonoParameterId(slot);
            checkParameter(id);
            auto* mono = dynamic_cast<juce::Button*>(find(*card, id));
            expect(mono && mono->isEnabled(), "Stereo rack Mono Audition is persisted and enabled");
            mono->setToggleState(true, juce::sendNotificationSync);
            expect(owner.parameters.getRawParameterValue(id)->load() == 1, "rack Mono Audition writes its host parameter");
            mono->setToggleState(false, juce::sendNotificationSync);
        }
        if (node.type == NodeType::spatialEq) {
            checkParameter(spatialEqBandParameterId(slot, 0, processorRouting::spatialDepth));
            body->setViewPosition(0, 0);
            continue;
        }
        const auto mixId = fxParameterId(slot, "Mix");
        checkParameter(mixId);
        auto* captionSlider = dynamic_cast<juce::Slider*>(find(*card, fxParameterId(slot, "Mix")));
        expect(captionSlider != nullptr, "rack Mix has a slider");
        if (node.type == NodeType::autoLevel) {
            auto* panel = find(*card, "mainBusFxFullPanel");
            expect(panel && panel->isParentOf(captionSlider)
                       && captionSlider->getParentComponent()->getHeight() == 44
                       && captionSlider->getSliderStyle() == juce::Slider::LinearHorizontal
                       && bool(captionSlider->getProperties()["vocalstackTexturedBar"]),
                   "Auto Level uses the shared Mix row inside its rack inspector");
        }
        if (bool(captionSlider->getProperties()["vocalstackTexturedBar"])) {
            auto* caption = descendant<juce::Label>(*captionSlider);
            expect(caption && !captionSlider->isTextBoxEditable() && !caption->isEditable(),
                   "fat rack Mix caption is display-only");
            const auto savedMix = owner.parameters.getRawParameterValue(mixId)->load();
            set(owner, mixId, 30); pump();
            const auto point = rack.getLocalPoint(caption, caption->getLocalBounds().getCentre());
            auto* hit = rack.getComponentAt(point);
            expect(hit == captionSlider, "rack Mix caption hit passes through to the slider");
            const auto start = hit->getLocalPoint(&rack, point).toFloat();
            const auto layout = captionSlider->getLookAndFeel().getSliderLayout(*captionSlider);
            const auto end = start.translated(layout.sliderBounds.getWidth() * .2f, 0);
            const auto focus = juce::Component::getCurrentlyFocusedComponent();
            const auto now = juce::Time::getCurrentTime();
            const auto mouse = [&](juce::Point<float> position, int modifiers, bool dragged) {
                return juce::MouseEvent{juce::Desktop::getInstance().getMainMouseSource(), position,
                    juce::ModifierKeys(modifiers), 1, 0, 0, 0, 0, hit, hit, now, start, now, 1, dragged};
            };
            hit->mouseDown(mouse(start, juce::ModifierKeys::leftButtonModifier, false));
            expect(std::abs(captionSlider->getValue() - 30) < .01, "rack Mix caption mouseDown does not jump");
            hit->mouseUp(mouse(start, 0, false));
            expect(std::abs(captionSlider->getValue() - 30) < .01, "rack Mix caption click does not jump");
            hit->mouseDown(mouse(start, juce::ModifierKeys::leftButtonModifier, false));
            hit->mouseDrag(mouse(end, juce::ModifierKeys::leftButtonModifier, true));
            hit->mouseUp(mouse(end, 0, true));
            expect(std::abs(captionSlider->valueToProportionOfLength(captionSlider->getValue()) - .5) < .001,
                   "rack Mix caption drag moves 1:1 with the cursor");
            expect(std::abs(owner.parameters.getRawParameterValue(fxParameterId(slot, "Mix"))->load()
                                - captionSlider->getValue()) < .01,
                   "rack Mix caption drag writes its host parameter");
            expect(caption->getCurrentTextEditor() == nullptr
                       && juce::Component::getCurrentlyFocusedComponent() == focus,
                   "rack Mix caption click/drag never opens numeric entry or captures focus");
            set(owner, mixId, savedMix); pump();
        }
        if (node.type == NodeType::chorale) {
            auto* mixSlider = dynamic_cast<juce::Slider*>(find(*card, fxParameterId(slot, "Mix")));
            expect(mixSlider && mixSlider->getSliderStyle() == juce::Slider::LinearHorizontal,
                   "rack-owned Mix uses a standalone linear slider");
            auto* mixControl = dynamic_cast<ParameterKnob*>(mixSlider->getParentComponent());
            expect(mixControl && mixControl->getHeight() == 44 && (node.type == NodeType::chorale
                                ? mixControl->getWidth() == body->getViewedComponent()->getWidth() - 16
                                : mixControl->getWidth() <= 240),
                   "standalone rack Mix uses a 44px textured row");
            for (auto* child : mixControl->getChildren())
                if (auto* title = dynamic_cast<juce::Label*>(child))
                    expect(!title->isVisible(), "standalone rack Mix hides its external title");
            expect(bool(mixSlider->getProperties()["vocalstackTexturedBar"]), "standalone rack Mix opts into textured bar styling");
            const auto mixLayout = mixSlider->getLookAndFeel().getSliderLayout(*mixSlider);
            const auto mixBar = ParameterKnob::Style::texturedBarBounds(mixLayout.sliderBounds.toFloat()).toNearestInt();
            auto* value = descendant<juce::Label>(*mixSlider);
            expect(mixLayout.sliderBounds.getHeight() == mixSlider->getHeight() && mixBar.getHeight() == 25
                       && mixBar.getY() >= 8 && mixBar.contains(mixLayout.textBoxBounds)
                       && value && value->getBounds() == mixLayout.textBoxBounds
                       && !mixSlider->isTextBoxEditable() && !value->isEditable(),
                   "standalone rack Mix retains its lane and display-only caption inside the 25px bar");
            if (node.type == NodeType::chorale) {
                auto* motion = dynamic_cast<juce::Slider*>(find(*card, fxParameterId(slot, "Motion")));
                expect(motion && motion->getSliderStyle() == juce::Slider::LinearHorizontal
                           && motion->getTextBoxPosition() == juce::Slider::TextBoxAbove,
                       "Sparse Chorale Motion uses a thick slider");
                auto* motionControl = motion->getParentComponent();
                expect(motionControl->getWidth() == mixControl->getWidth() && motionControl->getHeight() == 44
                           && motion->getWidth() >= 64 && bool(motion->getProperties()["vocalstackTexturedBar"]),
                       "Chorale Motion and Mix retain equal full-width fat rows");
                expect(mixControl->getX() == motionControl->getX()
                           && motionControl->getY() - mixControl->getBottom() == 2,
                       "Chorale stacks its two fat sliders with a 2px gap");
            } else {
                auto* tone = find(*card, "mainBusFxFullPanel");
                expect(tone && tone->getY() <= VolumeMatchControls::rowHeight + 4 && tone->isParentOf(mixControl),
                       "Tone inspector owns its Mix instead of duplicating it in the card");
                if (auto* effectTab = find(*tone, "mainBusFxEffectTab")) {
                    const auto tabs = tone->getLocalArea(effectTab, effectTab->getLocalBounds());
                    const auto mixRow = tone->getLocalArea(mixControl, mixControl->getLocalBounds());
                    expect(mixRow.getY() >= tabs.getBottom(), "EQ8 Mix is at the top of the Effect parameters below the tabs");
                } else expect(mixControl->getY() < 64, "untabbed Tone Mix is in the shared top row");
                auto* eqGraph = descendant<toneui::EqGraph>(*tone);
                expect(eqGraph && eqGraph->getWidth() > 200, "full-width Tone retains its usable EQ graph");
            }
        }
        if (isCreativeEffect(node.type)) for (size_t i = 0; i < creativeParameterCount; ++i)
            if (creativeParameters[i].kind == creativeKind(node.type)) checkParameter(creativeParameterId(slot, i));
        if (isUtilityEffect(node.type)) for (size_t i = 0; i < utilityParameterCount; ++i)
            if (utilityParameters[i].kind == utilityKind(node.type)) checkParameter(utilityParameterId(slot, i));
        body->setViewPosition(0, 0);
    }
    auto* granular = selectRackNode(rack, 100);
    row->setViewPosition(0, 0);
    auto* body = viewportIn(*granular);
    auto* mix = dynamic_cast<juce::Slider*>(find(*granular, fxParameterId(1, "Mix")));
    expect(mix != nullptr, "granular Mix slider exists");
    auto* mixValue = descendant<juce::Label>(*mix);
    expect(mixValue && !mix->isTextBoxEditable() && !mixValue->isEditable(),
               "granular Mix retains its display-only in-bar caption");
    const auto mixBounds = body->getViewedComponent()->getLocalArea(mix, mix->getLocalBounds());
    body->setViewPosition(0, mixBounds.getY());
    const int previousY = body->getViewPositionY(); const int previousX = row->getViewPositionX();
    const int maximumY = body->getViewedComponent()->getHeight() - body->getViewHeight();
    auto* focus = juce::Component::getCurrentlyFocusedComponent();
    expect(rack.getComponentAt(rack.getLocalPoint(mixValue, mixValue->getLocalBounds().getCentre())) == mix,
           "granular Mix caption wheel hits the slider, not its display-only label");
    wheelAt(rack, *mixValue, 0, -.5f);
    expect(mixValue->getCurrentTextEditor() == nullptr, "hovering the in-bar Mix value never opens numeric entry");
    expect(previousY < maximumY ? body->getViewPositionY() > previousY : body->getViewPositionY() == previousY,
           "hovered in-bar Mix value scrolls the inspector, or stays clamped at its bottom");
    expect(row->getViewPositionX() == previousX, "vertical body wheel leaves horizontal rack alone");
    expect(juce::Component::getCurrentlyFocusedComponent() == focus, "hover wheel does not steal keyboard focus");
    body->setViewPosition(0, 0);
    auto* visual = body->getViewedComponent()->getComponentAt(20, 20);
    expect(visual != nullptr, "card visual is hit-testable without focus");
    wheelAt(rack, *visual, 0, -.5f);
    expect(body->getViewPositionY() > 0, "hovered visual scrolls nested card without clicking");
    body->setViewPosition(0, body->getViewedComponent()->getHeight());
    wheelAt(rack, *body, 0, -.5f);
    expect(row->getViewPositionX() == previousX, "vertical edge wheel never turns into horizontal row scrolling");
    wheelAt(rack, *find(*find(rack, "mainBusFxTab100"), "mainBusFxDrag"), -.5f, 0);
    expect(row->getViewPositionX() > previousX, "hovered card header scrolls outer row horizontally");
    body->setViewPosition(0, 80);
    const auto rememberedPosition = body->getViewPosition();
    auto* fullPanel = find(*granular, "mainBusFxFullPanel");
    selectRackNode(rack, 101);
    expect(!granular->isVisible(), "previous inspector is hidden, not destroyed");
    expect(selectRackNode(rack, 100) == granular && find(*granular, "mainBusFxFullPanel") == fullPanel,
           "switching tabs preserves inspector components and attachments");
    expect(body->getViewPosition() == rememberedPosition, "switching tabs preserves per-instance scroll");
    int previousRight = -1;
    for (const auto id : mainBusFx::discover(graph).effects) {
        auto* tab = find(rack, "mainBusFxTab" + juce::String(id));
        expect(tab && tab->getX() > previousRight, "tab order follows actual graph order");
        previousRight = tab->getRight();
    }
    const auto addBounds = find(rack, "mainBusAddFx")->getBounds();
    row->setViewPosition(row->getViewedComponent()->getWidth(), 0);
    expect(find(rack, "mainBusAddFx")->getBounds() == addBounds && addBounds.getX() >= row->getRight(),
           "+ FX stays fixed outside horizontal overflow");
    const std::array<const char*, 4> skins{"device", "neon", "spectral", "grass"};
    for (int skin = 0; skin < 4; ++skin) {
        owner.setSkin(skin); rack.getProperties().set(vocalstackThemeProperty, skin); rack.setNeon(skin == 1);
        row->setViewPosition(0, 0); body->setViewPosition(0, 0);
        writeSnapshot(rack, output, juce::String("rack-row-") + skins[size_t(skin)]);
        writeSnapshot(*granular, output, juce::String("rack-granular-") + skins[size_t(skin)]);
        selectRackNode(rack, 12);
        writeSnapshot(rack, output, juce::String("rack-chorale-tabs-") + skins[size_t(skin)]);
        selectRackNode(rack, 106);
        viewportIn(*find(rack, "mainBusFx106"))->setViewPosition(0, 0);
        writeSnapshot(rack, output, juce::String("rack-eq-tabs-") + skins[size_t(skin)]);
        auto* reverb = selectRackNode(rack, 101);
        viewportIn(*reverb)->setViewPosition(0, 0);
        auto* reverbTab = find(rack, "mainBusFxTab101");
        auto* title = dynamic_cast<juce::TextButton*>(find(*reverbTab, "mainBusFxDrag"));
        const auto titleFont = themeFont(Theme::neon, 12.f, juce::Font::bold);
                const float textWidth = juce::GlyphArrangement::getStringWidth(titleFont, title->getButtonText());
                expect(title->getWidth() >= textWidth + 8 && title->getWidth() <= textWidth + 9,
                       "FX title has only four pixels of padding per side, without clipping");
                auto* crusherTab = find(rack, "mainBusFxTab104");
                expect(crusherTab && crusherTab->getWidth() > reverbTab->getWidth(),
                       "tab widths follow their titles rather than reserving fixed empty space");
                const auto onId = fxParameterId(2, "On");
        const float savedOn = owner.parameters.getRawParameterValue(onId)->load();
        const auto tick = [&] { pump(); pump(); pump(); };
        set(owner, onId, 1); tick();
        const auto activeTitle = title->findColour(juce::TextButton::textColourOffId);
        const auto activeSelectedTitle = title->findColour(juce::TextButton::textColourOnId);
        const auto palette = themePalette(rack, skin == 1);
        expect(activeSelectedTitle == palette.accent.contrasting(),
               "selected tab text contrasts against its accent background in each theme");
        expect(row->getViewArea().contains(reverbTab->getBounds()), "selected Reverb tab is accessible among multiple FX");
        writeSnapshot(rack, output, juce::String("rack-reverb-tabs-") + skins[size_t(skin)]);
        set(owner, onId, 0); tick();
        expect(title->findColour(juce::TextButton::textColourOffId) != activeTitle
                   && title->findColour(juce::TextButton::textColourOnId) != activeSelectedTitle,
               "rack timer dims both ordinary and selected tab titles after host bypass changes");
        expect(title->isEnabled() && title->getToggleState() && reverb->isVisible(),
               "bypassed tab stays selectable with its selected inspector visible");
        writeSnapshot(rack, output, juce::String("rack-reverb-bypassed-tabs-") + skins[size_t(skin)]);
        set(owner, onId, savedOn); tick();
        selectRackNode(rack, 100);
        row->setViewPosition(row->getViewedComponent()->getWidth(), 0);
        writeSnapshot(rack, output, juce::String("rack-row-end-") + skins[size_t(skin)]);
        // All-tabs overview can exceed the physical work area; no native window.
        rack.removeFromDesktop();
        std::cout << "OFFSCREEN all-tabs overview: no physical monitor placement\n";
        rack.setSize(row->getViewedComponent()->getWidth() + 92, constrainedRackHeight);
        row->setViewPosition(0, 0);
        writeSnapshot(rack, output, juce::String("rack-row-all-") + skins[size_t(skin)]);
        rack.setSize(904, constrainedRackHeight);
        guiTestDisplay::attach(rack);
    }
    expect(processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == before, "layout and scrolling never publish topology");
    std::cout << "Rack row PNGs: " << output.getFullPathName() << std::endl;
}
void filterMotionScreenshots(const juce::File& output) {
    auto storage = std::make_unique<Processor>();
    auto& owner = *storage;
    struct Fixture {
        NodeType type;
        const char* name;
        uint32_t id = 0;
        size_t slot = 0;
        FilterMotionSettings state{};
    };
    std::array<Fixture, 4> fixtures{{
        {NodeType::xpFilter, "xp-filter"},
        {NodeType::synthFilter, "synth-filter"},
        {NodeType::equalizer, "eq8"},
        {NodeType::spatialEq, "3d-eq"}
    }};
    auto graph = defaultGraph();
    for (auto& fixture : fixtures) {
        auto edit = mainBusFx::add(graph, fixture.type);
        expect(edit.changed, "add filter motion fixture node");
        graph = std::move(edit.graph);
        const auto effects = mainBusFx::discover(graph).effects;
        expect(!effects.empty(), "inserted filter is discoverable in the rack");
        fixture.id = effects.back();
        const auto* node = mainBusFx::find(graph, fixture.id);
        const auto slot = routingFxSlot(fixture.id);
        expect(node && node->type == fixture.type && slot > 0, "filter motion fixture has a mapped rack node");
        fixture.slot = size_t(slot);
    }
    juce::String error;
    expect(owner.setRoutingGraph(graph, error), "publish filter motion rack fixture");
    const auto routingBefore = processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString();
    for (auto& fixture : fixtures) {
        auto& s = fixture.state;
        s.keytrack = true;
        s.audioPitch = fixture.type == NodeType::spatialEq;
        s.offset = 3.f;
        s.track = {true, -5.f, 85.f};
        s.envelope = {true, 12.f, 45.f, 70.f, 160.f, 55.f, 280.f};
        s.bandTracks[1] = {true, 7.f, 120.f};
        s.bandEnvelopes[1] = {true, -9.f, 120.f, 55.f, 240.f, 40.f, 420.f};
        owner.setFilterMotion(fixture.slot, s);
        if (fixture.type == NodeType::spatialEq) {
            using namespace processorRouting;
            set(owner, spatialEqBandParameterId(fixture.slot, 1, spatialOn), 1.f);
            set(owner, spatialEqBandParameterId(fixture.slot, 1, spatialFrequency), 650.f);
            set(owner, spatialEqBandParameterId(fixture.slot, 1, spatialGain), 7.f);
            set(owner, spatialEqBandParameterId(fixture.slot, 1, spatialDepth), 65.f);
        }
    }
    RoutingPanel routing(owner);
    MainBusFxRackPanel rack(owner);
    rack.commitGraph = [&](const Graph& candidate, juce::String& rejection) { return routing.commitExternalGraphEdit(candidate, rejection); };
    rack.sync();
    rack.getProperties().set(vocalstackAnimationTimeOverrideProperty, 0.0);
    rack.setSize(904, constrainedRackHeight);
    guiTestDisplay::attach(rack);
    pump();
    ParameterEditGuard parameters(owner);

    const auto click = [](juce::TextButton& button) {
        expect(button.isVisible() && button.isEnabled() && button.onClick, "visible filter motion button has an action");
        auto* focus = juce::Component::getCurrentlyFocusedComponent();
        button.onClick();
        expect(juce::Component::getCurrentlyFocusedComponent() == focus, "filter motion buttons are passive");
    };
    const auto checkState = [&](const Fixture& fixture, const char* message) {
        expect(packFilterMotion(owner.getFilterMotion(fixture.slot)) == packFilterMotion(fixture.state), message);
    };
    const auto responseGraph = [](juce::Component& effect, NodeType type) -> juce::Component* {
        if (type == NodeType::spatialEq) return descendant<SpatialEqView>(effect);
        if (type == NodeType::equalizer) return descendant<toneui::EqGraph>(effect);
        return find(effect, "utilityVisual");
    };
    for (auto& fixture : fixtures) {
        auto& card = *selectRackNode(rack, fixture.id);
        auto* effectTab = dynamic_cast<juce::TextButton*>(find(card, "mainBusFxEffectTab"));
        auto* motionTab = dynamic_cast<juce::TextButton*>(find(card, "mainBusFxFilterMotionTab"));
        auto* effect = find(card, "mainBusFxFullPanel");
        auto* motion = dynamic_cast<FilterMotionPanel*>(find(card, "mainBusFxFilterMotion"));
        expect(effectTab && motionTab && effect && motion, "filter card exposes both inspector pages");
        expect(effectTab->getButtonText() == "Effect" && motionTab->getButtonText() == "Keytrack / Envelope",
               "filter card names both inspector tabs");
        auto* plot = responseGraph(*effect, fixture.type);
        auto* match = find(card, fxVolumeMatchParameterId(fixture.slot));
        const auto parameterId = fixture.type == NodeType::spatialEq
            ? spatialEqBandParameterId(fixture.slot, 0, processorRouting::spatialDepth)
            : fxParameterId(fixture.slot, "Mix");
        auto* parameter = find(*effect, parameterId);
        expect(plot && match && parameter, "filter card has its original graph, Volume Match and effect controls");
        auto* parent = plot->getParentComponent();
        const auto plotBounds = card.getLocalArea(plot, plot->getLocalBounds());
        const auto checkPage = [&](bool showMotion) {
            expect(effectTab->getToggleState() == !showMotion && motionTab->getToggleState() == showMotion
                       && effect->isShowing() && parameter->isShowing() == !showMotion
                       && match->isShowing() == !showMotion && motion->isShowing() == showMotion,
                   "tabs switch only effect and motion parameter visibility");
            expect(responseGraph(*effect, fixture.type) == plot && plot->getParentComponent() == parent
                       && plot->isShowing() && card.getLocalArea(plot, plot->getLocalBounds()) == plotBounds,
                   "the original 2D or GPU response graph stays mounted at the same bounds");
            checkState(fixture, "switching filter pages preserves motion settings");
        };
        checkPage(false);
        click(*motionTab); checkPage(true);
        click(*effectTab); checkPage(false);
        click(*motionTab); checkPage(true);

        auto* source = find(*motion, "filterMotionPitchSource");
        expect(source && source->getNumChildComponents() == 2, "pitch sources share one selector");
        auto* midiSource = dynamic_cast<juce::TextButton*>(source->getChildComponent(0));
        auto* audioSource = dynamic_cast<juce::TextButton*>(source->getChildComponent(1));
        expect(midiSource && audioSource && midiSource->getButtonText() == "MIDI" && audioSource->getButtonText() == "Audio Pitch"
                   && midiSource->getRight() == audioSource->getX() && midiSource->getY() == audioSource->getY(),
               "MIDI and Audio Pitch are adjacent segments in one frame");
        click(*audioSource);
        expect(!midiSource->getToggleState() && audioSource->getToggleState() && owner.getFilterMotion(fixture.slot).audioPitch,
               "selecting Audio Pitch deselects MIDI");
        click(*midiSource);
        expect(midiSource->getToggleState() && !audioSource->getToggleState() && !owner.getFilterMotion(fixture.slot).audioPitch,
               "selecting MIDI deselects Audio Pitch");
        if (fixture.state.audioPitch) click(*audioSource);
        checkState(fixture, "pitch source selection does not modify other motion settings");

        auto* band1 = dynamic_cast<juce::TextButton*>(find(*motion, "filterMotionBand1"));
        auto* band2 = dynamic_cast<juce::TextButton*>(find(*motion, "filterMotionBand2"));
        if (fixture.type == NodeType::xpFilter || fixture.type == NodeType::synthFilter) {
            expect(!band1 && !band2, "standalone filter has no EQ band selector");
            continue;
        }
        const bool sharedBands = fixture.type == NodeType::spatialEq;
        if (sharedBands) {
            expect(!band1 && !band2, "3D EQ does not create a second band selector");
            band1 = dynamic_cast<juce::TextButton*>(find(*effect, "spatialRackBand1"));
            band2 = dynamic_cast<juce::TextButton*>(find(*effect, "spatialRackBand2"));
        }
        expect(band1 && band2 && band1->isVisible() == sharedBands && band2->isVisible() == sharedBands,
               "only 3D EQ always shows its original band row on the motion page");
        const auto button = [&](const char* text, int occurrence = 0) -> juce::TextButton& {
            for (auto* child : motion->getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*>(child); b && b->getButtonText() == text && occurrence-- == 0)
                    return *b;
            throw std::runtime_error((juce::String("Missing motion button: ") + text).toStdString());
        };
        auto* offset = dynamic_cast<juce::Slider*>(find(*motion, "filterMotionTrackOffset"));
        juce::Slider* attack = nullptr;
        for (auto* child : motion->getChildren())
            if (auto* slider = descendant<juce::Slider>(*child); slider && slider->getName() == "Attack") attack = slider;
        expect(offset && attack, "EQ exposes tracking offset and envelope attack controls");

        // The two identically labelled buttons belong to Keytrack and Envelope, in that order.
        auto& bandTrack = button("Per Band");
        auto& bandEnv = button("Per Band", 1);
        auto& fullTrack = button("Full");
        auto& globalEnv = button("Global");
        click(bandTrack); fixture.state.keytrackPerBand = true;
        checkState(fixture, "per-band keytrack does not change envelope scope");
        expect(bandTrack.getToggleState() && globalEnv.getToggleState() && band1->isVisible() && band2->isVisible(),
               "per-band keytrack alone shows band selectors");
        click(*band2);
        expect(band2->getToggleState() && !band1->getToggleState()
                   && offset->getValue() == 7.0 && attack->getValue() == 45.0,
               "selecting band 2 changes only the per-band control readback");
        offset->setValue(8, juce::sendNotificationSync);
        fixture.state.bandTracks[1].offset = 8.f;
        checkState(fixture, "tracking offset edits only the selected band's track");

        click(bandEnv); fixture.state.envelopePerBand = true;
        checkState(fixture, "per-band envelope preserves per-band keytrack");
        expect(bandEnv.getToggleState() && band2->getToggleState() && attack->getValue() == 120.0,
               "per-band envelope opens the selected band's settings");
        attack->setValue(150, juce::sendNotificationSync);
        fixture.state.bandEnvelopes[1].attack = 150.f;
        checkState(fixture, "envelope attack edits only the selected band's envelope");

        click(fullTrack); fixture.state.keytrackPerBand = false;
        checkState(fixture, "full keytrack preserves per-band envelope");
        expect(fullTrack.getToggleState() && bandEnv.getToggleState() && band2->isVisible()
                   && offset->getValue() == -5.0 && attack->getValue() == 150.0,
               "per-band envelope alone keeps band selectors and its own readback");
        click(globalEnv); fixture.state.envelopePerBand = false;
        checkState(fixture, "global envelope preserves full keytrack and dormant band settings");
        expect(globalEnv.getToggleState() && band1->isVisible() == sharedBands && band2->isVisible() == sharedBands
                   && attack->getValue() == 45.0,
               "global envelope restores its readback without hiding the shared 3D EQ row");

        // Capture contrasting real configurations: EQ8 with both scopes per-band,
        // 3D EQ with full keytrack and per-band envelope.
        if (fixture.type == NodeType::equalizer) { click(bandTrack); fixture.state.keytrackPerBand = true; }
        click(bandEnv); fixture.state.envelopePerBand = true;
        click(*band2);
        checkState(fixture, "returning to per-band mode retains the authored scope values");
    }

    owner.prepareToPlay(48000, 1024);
    juce::AudioBuffer<float> audio(juce::jmax(owner.getTotalNumInputChannels(), owner.getTotalNumOutputChannels()), 1024);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 0);
    for (int block = 0; block < 10; ++block) {
        audio.clear();
        owner.processBlock(audio, midi);
        midi.clear();
    }
    midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    audio.clear();
    owner.processBlock(audio, midi);
    for (const auto& fixture : fixtures) {
        const auto envelope = owner.getFilterMotionEnvelope(fixture.slot, fixture.state.envelopePerBand ? 2 : 0);
        expect(envelope.stage == FilterMotionEnvelopeStage::release && envelope.releaseStartLevel > envelope.level
                   && std::abs(envelope.releaseStartMs - (10240.f / 48.f)) < .1f,
               "capture a live release driven by MIDI with the actual note-off time and level");
    }

    const auto checkText = [](const juce::String& text, const juce::Font& font, juce::Rectangle<int> area) {
        expect(!text.isEmpty() && font.getHeight() <= float(area.getHeight())
                   && juce::GlyphArrangement::getStringWidth(font, text) <= float(area.getWidth()) + .5f,
               ("filter motion text fits without clipping: " + text).toRawUTF8());
    };
    const auto checkButtonText = [&](juce::TextButton& button, juce::Viewport& body) {
        checkText(button.getButtonText(), button.getLookAndFeel().getTextButtonFont(button, button.getHeight()),
                  button.getLocalBounds().reduced(actionButtonStyle::textInset, 0));
        if (button.isEnabled()) {
            const auto centreInContent = body.getViewedComponent()->getLocalPoint(&button, button.getLocalBounds().getCentre());
            const auto scroll = body.getViewPosition();
            if (!body.getViewArea().contains(centreInContent)) body.setViewPosition(0, centreInContent.y - body.getViewHeight() / 2);
            const auto centre = rack.getLocalPoint(&button, button.getLocalBounds().getCentre());
            expect(rack.getComponentAt(centre) == &button, "visible filter motion button can be scrolled into view and hit");
            body.setViewPosition(scroll);
        }
    };
    const std::array<const char*, 4> skins{"device", "neon", "spectral", "grass"};
    for (const int width : {400, 620, 904, 1040}) {
        rack.removeFromDesktop();
        int height = 0;
        for (const auto& fixture : fixtures) {
            selectRackNode(rack, fixture.id);
            height = juce::jmax(height, rack.preferredHeightForWidth(width));
        }
        rack.setSize(width, height);
        const auto work = guiTestDisplay::selected().userArea;
        if (width <= work.getWidth() && height <= work.getHeight()) guiTestDisplay::attach(rack);
        else {
            rack.setVisible(true);
            std::cout << "OFFSCREEN filter motion " << width << "px fixture exceeds selected display work area\n";
        }
        std::vector<std::vector<juce::Rectangle<int>>> reference(fixtures.size());
        for (size_t skin = 0; skin < skins.size(); ++skin) {
            owner.setSkin(int(skin));
            rack.getProperties().set(vocalstackThemeProperty, int(skin));
            rack.setNeon(skin == 1);
            for (size_t i = 0; i < fixtures.size(); ++i) {
                const auto& fixture = fixtures[i];
                auto& card = *selectRackNode(rack, fixture.id);
                auto* motion = dynamic_cast<FilterMotionPanel*>(find(card, "mainBusFxFilterMotion"));
                expect(motion && motion->isVisible() && componentTheme(*motion) == static_cast<Theme>(skin),
                       "reselecting a filter restores its motion page in the active skin");
                auto* effect = find(card, "mainBusFxFullPanel");
                auto* plot = effect ? responseGraph(*effect, fixture.type) : nullptr;
                auto* body = viewportIn(card);
                expect(plot && body && body->getViewedComponent(), "persistent graph shares the card's vertical viewport");
                auto& content = *body->getViewedComponent();
                body->setViewPosition(0, 0);
                const auto plotBounds = content.getLocalArea(plot, plot->getLocalBounds());
                const auto motionBounds = content.getLocalArea(motion, motion->getLocalBounds());
                const bool spatial = fixture.type == NodeType::spatialEq;
                const bool spatialSide = spatial && width >= 620;
                if (fixture.type == NodeType::equalizer)
                    expect(plotBounds.getX() == 8 && plotBounds.getRight() == content.getWidth() - 8,
                           "EQ8 response graph spans the full padded content width");
                const auto envelopeBounds = content.getLocalArea(motion, motion->envelopeGraphBounds());
                int bandsBottom = plotBounds.getBottom();
                if (spatial) {
                    juce::Rectangle<int> previous;
                    for (int band = 1; band <= 8; ++band) {
                        auto* button = dynamic_cast<juce::TextButton*>(find(*effect, "spatialRackBand" + juce::String(band)));
                        expect(button && button->isShowing(), "motion shows the original numbered 3D EQ chip");
                        const auto b = content.getLocalArea(button, button->getLocalBounds());
                        expect(b.getY() == plotBounds.getBottom() + 6 && b.getX() >= previous.getRight(),
                               "3D EQ band chips remain in one row immediately below the 3D plot");
                        checkButtonText(*button, *body);
                        previous = b;
                    }
                    bandsBottom = previous.getBottom();
                    if (spatialSide)
                        expect(envelopeBounds.getX() > plotBounds.getRight() && envelopeBounds.getY() < plotBounds.getBottom(),
                               "3D EQ shows its envelope next to, not on top of, the response plot");
                }
                const auto checkVisiblePlot = [&] {
                    const auto centre = rack.getLocalPoint(plot, plot->getLocalBounds().getCentre());
                    expect(plot->isShowing() && responseGraph(*effect, fixture.type) == plot
                               && !plotBounds.isEmpty() && body->getViewArea().contains(plotBounds)
                               && content.getLocalArea(plot, plot->getLocalBounds()) == plotBounds
                               && rack.getComponentAt(centre) == plot,
                           "the same unclipped response graph is visible and interactive on both pages");
                };
                checkVisiblePlot();
                expect(content.getLocalBounds().contains(motionBounds) && motionBounds.contains(envelopeBounds)
                           && (spatialSide || motion->getHeight() == motion->preferredHeightForWidth(motion->getWidth())),
                       "scrollable inspector fits the complete filter motion page");
                std::vector<juce::Rectangle<int>> bounds{plotBounds, motionBounds};
                auto* effectTab = dynamic_cast<juce::TextButton*>(find(card, "mainBusFxEffectTab"));
                auto* motionTab = dynamic_cast<juce::TextButton*>(find(card, "mainBusFxFilterMotionTab"));
                for (auto* tab : {effectTab, motionTab}) {
                    expect(tab && tab->isShowing(), "page tab is visible");
                    const auto tabBounds = content.getLocalArea(tab, tab->getLocalBounds());
                    expect(body->getViewArea().contains(tabBounds) && tabBounds.getBottom() <= motionBounds.getY(),
                           "tabs are visible above the switched controls");
                    if (spatialSide)
                        expect(tabBounds.getX() >= envelopeBounds.getX() && tabBounds.getRight() <= motionBounds.getRight()
                                   && tabBounds.getY() < plotBounds.getBottom(),
                               "3D EQ tabs sit in the right column beside the plot");
                    else
                        expect(tabBounds.getY() >= bandsBottom && tabBounds.getY() - bandsBottom <= 12,
                               "stacked tabs sit immediately under the plot and any shared band row");
                    checkButtonText(*tab, *body);
                    bounds.push_back(tabBounds);
                }
                expect(!bounds[2].intersects(bounds[3]), "filter motion page tabs do not overlap");
                std::vector<juce::Rectangle<int>> cells;
                int rotaryCount = 0;
                const auto checkControls = [&](auto&& self, juce::Component& parent) -> void {
                    for (auto* child : parent.getChildren()) if (child->isVisible()) {
                        const auto b = child->getBounds();
                        expect(!b.isEmpty() && parent.getLocalBounds().contains(b), "visible filter motion control fits its parent");
                        bounds.push_back(b);
                        if (&parent == motion) {
                            for (const auto& cell : cells) expect(!cell.intersects(b), "filter motion control cells do not overlap");
                            cells.push_back(b);
                        }
                        if (auto* btt = dynamic_cast<juce::TextButton*>(child)) checkButtonText(*btt, *body);
                        if (auto* label = dynamic_cast<juce::Label*>(child)) {
                            auto& style = label->getLookAndFeel();
                            checkText(label->getText(), style.getLabelFont(*label),
                                      style.getLabelBorderSize(*label).subtractedFrom(label->getLocalBounds()));
                        }
                        if (auto* slider = dynamic_cast<juce::Slider*>(child)) {
                            ++rotaryCount;
                            if (spatial) {
                                constexpr auto token = fxui::knobCell(fxui::Density::stack, fxui::KnobSize::medium);
                                const auto cell = content.getLocalArea(&parent, parent.getLocalBounds());
                                expect(cell.getWidth() == token.width && cell.getHeight() == token.height,
                                       "3D EQ motion uses the shared medium knob size");
                                const bool tracking = slider->getName() == "Note Offset" || slider->getName() == "Tracking"
                                    || slider->getName() == "Manual Shift";
                                if (tracking) {
                                    expect(cell.getY() >= bandsBottom && (!spatialSide || cell.getRight() <= envelopeBounds.getX()),
                                           "keytrack knobs sit below the band row, clear of the envelope graph");
                                } else {
                                    expect(cell.getY() >= envelopeBounds.getBottom(), "envelope knobs sit below their graph");
                                }
                            }
                        }
                        self(self, *child);
                    }
                };
                checkControls(checkControls, *motion);
                expect(rotaryCount == 9, "all nine filter motion rotaries are present and visible");
                if (skin == 0) reference[i] = std::move(bounds);
                else expect(bounds == reference[i], "filter motion geometry is shared across skins");
                checkState(fixture, "skin and width changes preserve filter motion settings");
                const auto checkNoteOffset = [&] {
                    auto* offset = dynamic_cast<juce::Slider*>(find(*motion, "filterMotionTrackOffset"));
                    auto* manual = find(*motion, "filterMotionManualShift");
                    expect(offset && manual && offset->getName() == "Note Offset", "3D EQ has its original Note Offset rotary");
                    const auto countOffsets = [&](auto&& self, juce::Component& parent) -> int {
                        int count = parent.getComponentID() == "filterMotionTrackOffset" ? 1 : 0;
                        for (auto* child : parent.getChildren()) count += self(self, *child);
                        return count;
                    };
                    auto* cell = offset->getParentComponent();
                    const auto cellBounds = content.getLocalArea(cell, cell->getLocalBounds());
                    auto* manualCell = manual->getParentComponent();
                    const auto manualBounds = content.getLocalArea(manualCell, manualCell->getLocalBounds());
                    auto* hit = rack.getComponentAt(rack.getLocalPoint(offset, offset->getLocalBounds().getCentre()));
                    expect(countOffsets(countOffsets, *effect) == 1 && offset->isShowing()
                               && body->getViewPositionY() == 0 && body->getViewArea().contains(cellBounds)
                               && (hit == offset || (hit && offset->isParentOf(hit)))
                               && cellBounds.getRight() <= envelopeBounds.getX() && cellBounds.getY() == manualBounds.getY(),
                           "one Note Offset rotary, including its caption, is visible and interactive on the first row without scrolling");
                };
                if (spatialSide) checkNoteOffset();
                const bool capture = width == 904 || (width == 400 && skin == 1)
                    || (spatial && width == 1040 && skin == 1);
                const auto snapshot = [&](const char* page) {
                    if (!capture) return;
                    pump();
                   #if JUCE_WINDOWS
                    // Software component snapshots do not include the native OpenGL surface.
                    // Reuse its existing GPU readback only for capture, then resume rendering.
                    auto* tone = rack.isOnDesktop() ? dynamic_cast<ToneEffectPanel*>(effect) : nullptr;
                    if (tone) tone->setRoutingDragPreview(true);
                   #endif
                    writeSnapshot(rack, output, juce::String("rack-filter-") + page + "-" + fixture.name
                                  + "-" + juce::String(width) + "-" + skins[skin]);
                   #if JUCE_WINDOWS
                    if (tone) tone->setRoutingDragPreview(false);
                   #endif
                };
                snapshot("motion");
                if (spatial && width == 904 && skin == 0) {
                    // A shorter FX Only view can scroll the knobs without clipping either graph.
                    rack.setSize(width, 460);
                    expect(content.getHeight() > body->getViewHeight(), "short wide FX rack has motion overflow");
                    checkVisiblePlot();
                    expect(body->getViewArea().contains(envelopeBounds), "short FX rack still shows both complete graphs");
                    for (auto* tab : {effectTab, motionTab})
                        expect(body->getViewArea().contains(content.getLocalArea(tab, tab->getLocalBounds())),
                               "both 3D EQ tabs are visible in the short wide rack");
                    snapshot("motion-short");
                    rack.setSize(width, height);
                }
                if (spatial) click(*dynamic_cast<juce::TextButton*>(find(*effect, "spatialRackBand1")));
                click(*effectTab);
                expect(!motion->isShowing(), "Effect page hides the motion controls");
                checkVisiblePlot();
                if (spatial || fixture.type == NodeType::equalizer) {
                    std::vector<juce::Rectangle<int>> bandKnobs;
                    const auto checkKnob = [&](const juce::String& id) {
                        auto* cell = find(*effect, id);
                        while (cell && !dynamic_cast<toneui::Control*>(cell)) cell = cell->getParentComponent();
                        expect(cell && cell->isShowing(), "Effect page shows the original band knob");
                        constexpr auto token = fxui::knobCell(fxui::Density::stack, fxui::KnobSize::large);
                        const auto b = content.getLocalArea(cell, cell->getLocalBounds());
                        expect(body->getViewArea().contains(b) && b.getWidth() == token.width && b.getHeight() == token.height,
                               "3D EQ and EQ8 band knobs are visible at the same large rack cell size");
                        if (spatialSide)
                            expect(b.getX() >= envelopeBounds.getX() && b.getRight() <= motionBounds.getRight(),
                                   "3D EQ Effect knobs occupy the same right column as motion controls");
                        else
                            expect(b.getY() >= plotBounds.getBottom(), "stacked Effect knobs are below the plot");
                        bandKnobs.push_back(b);
                    };
                    if (spatial) {
                        for (size_t field = processorRouting::spatialFrequency; field <= processorRouting::spatialDepth; ++field)
                            checkKnob(spatialEqBandParameterId(fixture.slot, 0, field));
                        if (spatialSide) {
                            const auto& a = bandKnobs[0];
                            const auto& b = bandKnobs[1];
                            const auto& c = bandKnobs[2];
                            const auto& d = bandKnobs[3];
                            expect(a.getY() < plotBounds.getBottom() && a.getY() == b.getY() && c.getY() == d.getY()
                                       && a.getX() == c.getX() && b.getX() == d.getX()
                                       && a.getRight() <= b.getX() && a.getBottom() <= c.getY(),
                                   "3D EQ restores the two-by-two band knob grid alongside the plot");
                            const auto findBand = [](auto&& self, juce::Component& parent, const juce::String& name) -> juce::Component* {
                                if (parent.getName() == name) return &parent;
                                for (auto* child : parent.getChildren())
                                    if (auto* found = self(self, *child, name)) return found;
                                return nullptr;
                            };
                            juce::Rectangle<int> firstBand, previousBand;
                            for (int band = 1; band <= 8; ++band) {
                                auto* button = findBand(findBand, *effect, "Select EQ band " + juce::String(band));
                                expect(button && button->isShowing(), "3D EQ shows all original band buttons");
                                const auto chip = content.getLocalArea(button, button->getLocalBounds());
                                if (band == 1) firstBand = chip;
                                else expect(chip.getY() == firstBand.getY() && chip.getX() >= previousBand.getRight(),
                                            "3D EQ band buttons form one full-width row");
                                previousBand = chip;
                            }
                            expect(firstBand.getX() == plotBounds.getX() + 1 && firstBand.getY() >= plotBounds.getBottom()
                                       && firstBand.getY() >= c.getBottom() && previousBand.getRight() > plotBounds.getRight(),
                                   "3D EQ's band row sits underneath the plot and knobs, not in the right column");
                        }
                    } else {
                        for (auto* field : {"Frequency", "Gain", "Q"}) checkKnob(eqBandParameterId(fixture.slot, 0, field));
                    }
                }
                snapshot("effect");
                if (spatial) click(*dynamic_cast<juce::TextButton*>(find(*effect, "spatialRackBand2")));
                click(*motionTab);
            }
        }
    }
    parameters.check();
    expect(processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == routingBefore,
           "filter motion interactions do not publish routing topology");
    // Prove the editor follows incoming MIDI, not a moving envelope, spectrum, or audio pitch detector.
    rack.removeFromDesktop();
    rack.setSize(904, 792);
    rack.getProperties().set(vocalstackThemeProperty, int(Theme::neon));
    owner.setSkin(int(Theme::neon));
    rack.setNeon(true);
    guiTestDisplay::attach(rack);
    for (const auto& fixture : fixtures) {
        FilterMotionSettings midiOnly;
        midiOnly.keytrack = midiOnly.track.enabled = true;
        owner.setFilterMotion(fixture.slot, midiOnly);
        if (fixture.type == NodeType::equalizer) {
            set(owner, "fx" + juce::String(int(fixture.slot)) + "EqBand1On", 1.f);
            set(owner, "fx" + juce::String(int(fixture.slot)) + "EqBand1Frequency", 650.f);
            set(owner, "fx" + juce::String(int(fixture.slot)) + "EqBand1Gain", 12.f);
        }
        auto& card = *selectRackNode(rack, fixture.id);
        auto* effect = find(card, "mainBusFxFullPanel");
        auto* plot = effect ? responseGraph(*effect, fixture.type) : nullptr;
        expect(plot && plot->isShowing(), "MIDI curve proof shows the original plot");
        auto* body = viewportIn(card);
        expect(body != nullptr, "MIDI curve proof has a scrollable rack body");
        body->setViewPosition(0, 0);
        const auto plotArea = rack.getLocalArea(plot, plot->getLocalBounds());
        juce::Image first;
        float firstShift = 0.f;
        for (const int note : {48, 72}) {
            midi.clear();
            midi.addEvent(juce::MidiMessage::allNotesOff(1), 0);
            midi.addEvent(juce::MidiMessage::noteOn(1, note, juce::uint8(100)), 1);
            for (int block = 0; block < 30; ++block) {
                audio.clear();
                owner.processBlock(audio, midi);
                midi.clear();
                pump();
            }
            expect(owner.getFilterMotionMidiNote() == note, "the plug-in read the incoming MIDI note number");
            const float shift = owner.getFilterMotionOffsets(fixture.slot)[fixture.type == NodeType::spatialEq ? 1 : 0];
            if (note == 48) firstShift = shift;
            else expect(std::abs(shift - firstShift - 24.f) < .02f, "at 100% keytrack, two MIDI octaves move the target by 24 semitones");
           #if JUCE_WINDOWS
            auto* tone = fixture.type == NodeType::spatialEq ? dynamic_cast<ToneEffectPanel*>(effect) : nullptr;
            if (tone) tone->setRoutingDragPreview(true);
           #endif
            const auto response = rack.createComponentSnapshot(plotArea);
            writeSnapshot(rack, output, "midi-" + juce::String(fixture.name) + "-" + juce::String(note));
           #if JUCE_WINDOWS
            if (tone) tone->setRoutingDragPreview(false);
           #endif
            expect(response.isValid(), "capture the displayed response");
            if (note == 48) first = response;
            else {
                int changed = 0;
                for (int y = 0; y < response.getHeight(); ++y)
                    for (int x = 0; x < response.getWidth(); ++x) {
                        const auto a = first.getPixelAt(x, y), b = response.getPixelAt(x, y);
                        if (std::abs(a.getRed() - b.getRed()) + std::abs(a.getGreen() - b.getGreen())
                                + std::abs(a.getBlue() - b.getBlue()) > 60) ++changed;
                    }
                expect(changed > 100, (juce::String(fixture.name) + " response pixels follow the MIDI pitch").toRawUTF8());
                std::cout << "MIDI " << fixture.name << ": note 48 to 72 shifted +24 st; "
                          << changed << " response pixels changed\n";
            }
        }
    }
    std::cout << "Filter motion rack UI passed; PNGs: " << output.getFullPathName() << '\n';
}

void waveshaperVolumeMatchRecall() {
    auto original = std::make_unique<Processor>();
    auto graph = mainBusFx::add(defaultGraph(), NodeType::delay);
    graph = mainBusFx::add(graph.graph, NodeType::waveshaper);
    juce::String error;
    expect(original->setRoutingGraph(graph.graph, error), "Publish Waveshaper match recall fixture");
    constexpr auto slot = 2u;
    const juce::String id = fxVolumeMatchParameterId(slot);
    set(*original, id, 1.f);
    juce::MemoryBlock data;
    original->getStateInformation(data);
    original.reset();
    auto owner = std::make_unique<Processor>();
    MainBusFxRackPanel rack(*owner);
    rack.setSize(904, constrainedRackHeight);
    owner->setStateInformation(data.getData(), int(data.getSize()));
    rack.sync();
    selectRackNode(rack, 100);
    auto* card = selectRackNode(rack, 101);
    auto* match = dynamic_cast<juce::TextButton*>(find(*card, id));
    auto* status = dynamic_cast<juce::Label*>(find(*card, id + "Status"));
    auto* relearn = dynamic_cast<juce::TextButton*>(find(*card, id + "Relearn"));
    expect(match && status && relearn, "Waveshaper Volume Match controls exist after recall");
    expect(match->getToggleState() && status->getText() == "Learning" && relearn->isEnabled(),
           "Recalled On immediately shows Learning and enables Relearn after opening a hidden tab");
    for (int skin = 0; skin < 4; ++skin) {
        rack.getProperties().set(vocalstackThemeProperty, skin);
        rack.setNeon(skin == 1);
        expect(match->findColour(juce::TextButton::buttonOnColourId) == themePalette(rack).accent
                   && match->findColour(juce::TextButton::buttonOnColourId) != match->findColour(juce::TextButton::buttonColourId),
               "Match has a visible latched On fill in every skin");
    }
    match->setToggleState(false, juce::sendNotificationSync);
    expect(status->getText() == "Off" && !relearn->isEnabled(), "Match Off updates the row without waiting for a timer");
    match->setToggleState(true, juce::sendNotificationSync);
    expect(status->getText() == "Learning" && relearn->isEnabled(), "Match On updates the row without waiting for a timer");
    auto matchedState = juce::parseXML(owner->settingsText());
    expect(matchedState != nullptr, "Read serialized patch for held-trim fixture");
    matchedState->setAttribute(id + "TrimDb", -3.5);
    expect(owner->pasteSettings(matchedState->toString()), "Recall saved match trim");
    rack.sync();
    selectRackNode(rack, 100);
    card = selectRackNode(rack, 101);
    status = dynamic_cast<juce::Label*>(find(*card, id + "Status"));
    relearn = dynamic_cast<juce::TextButton*>(find(*card, id + "Relearn"));
    expect(status && relearn && status->getText() == "Matched -3.5 dB" && relearn->isEnabled(),
           "Reopening the Waveshaper tab shows the recalled correction");
    relearn->onClick();
    expect(status->getText() == "Learning", "Relearn remains active while awaiting signal");
}

void multibandPhaseScreenshots(const juce::File& output) {
    constexpr uint32_t mixId = 11, crossoverId = 100, outputId = 13;
    auto storage = std::make_unique<Processor>();
    auto& owner = *storage;
    auto graph = defaultGraph(false); // Start with the direct main Mix -> Output connection.
    std::erase_if(graph.links, [](const auto& link) { return link.source == mixId && link.destination == outputId; });
    graph.nodes.push_back({crossoverId, NodeType::crossover});
    graph.links.push_back({mixId, crossoverId, 0, 0});
    for (int port = 0; port < 3; ++port) graph.links.push_back({crossoverId, outputId, 0, port});
    juce::String error;
    if (!owner.setRoutingGraph(graph, error))
        throw std::runtime_error("Cannot install Multiband capture graph: " + error.toStdString());
    owner.prepareToPlay(48000., 256);

    juce::ValueTree layout("RoutingLayout");
    layout.setProperty("editorView", "stack", nullptr);
    layout.setProperty("fxOnlyEditorHeight", 560, nullptr);
    layout.setProperty("routingEditorWidth", 1320, nullptr);
    layout.setProperty("routingEditorHeight", 900, nullptr);
    layout.setProperty("inspectorVisible", true, nullptr);
    layout.setProperty("inspectorWidth", 420, nullptr);
    owner.setRoutingLayout(layout);
    Editor editor(owner);
    editor.setVisible(true);
    expect(editor.getPeer() == nullptr, "Multiband captures must stay offscreen");

    const auto buttonWithText = [](auto&& self, juce::Component& root, const juce::String& text) -> juce::Button* {
        if (!root.isVisible()) return nullptr;
        if (auto* button = dynamic_cast<juce::Button*>(&root); button && button->getButtonText() == text) return button;
        for (auto* child : root.getChildren())
            if (auto* button = self(self, *child, text)) return button;
        return nullptr;
    };
    const auto openView = [&](const char* title) {
        auto* button = buttonWithText(buttonWithText, editor, title);
        expect(button && button->onClick, "Multiband capture view tab is available");
        button->onClick();
        expect(button->getToggleState(), "Multiband capture view tab is selected");
    };
    const auto toggleId = "fx" + juce::String(processorRouting::fxSlot(crossoverId)) + "CrossoverLinearPhase";
    const auto capture = [&](juce::Component& panel, const char* filename) {
        auto* toggle = dynamic_cast<juce::Button*>(find(panel, toggleId));
        if (!toggle) toggle = buttonWithText(buttonWithText, panel, "Linear Phase");
        expect(toggle && !toggle->getLocalBounds().isEmpty(), "Multiband Linear Phase toggle is present and laid out");
        for (auto* part = static_cast<juce::Component*>(toggle); part; part = part->getParentComponent())
            expect(part->isVisible() && part->getLocalBounds().contains(part->getLocalArea(toggle, toggle->getLocalBounds())),
                   "Multiband Linear Phase toggle is visible and unclipped in the capture");

        const auto slot = processorRouting::fxSlot(crossoverId);
        for (const auto* field : {"CrossoverLow", "CrossoverHigh"}) {
            const auto id = toneParameterId(processorRouting::fxSlot(crossoverId), field);
            auto* slider = dynamic_cast<juce::Slider*>(find(panel, id));
            expect(slider && slider->getSliderStyle() == juce::Slider::LinearHorizontal
                       && bool(slider->getProperties()["vocalstackPointerOnlyBar"]),
                   "Multiband cutoff uses the pointer-only horizontal slider");
            expect(!slider->getLocalBounds().isEmpty(), "Multiband cutoff slider is laid out");
            for (auto* part = static_cast<juce::Component*>(slider); part; part = part->getParentComponent())
                if (!part->isVisible() || !part->getLocalBounds().contains(part->getLocalArea(slider, slider->getLocalBounds())))
                    throw std::runtime_error((id + " clipped by " + part->getName() + " (" + part->getBounds().toString()
                                            + "): " + part->getLocalArea(slider, slider->getLocalBounds()).toString()).toStdString());
        }
        auto* shift = find(panel, "fx" + juce::String(slot) + "CrossoverShift");
        expect(shift && !shift->getLocalBounds().isEmpty(), "Linked cutoff shift is present in the panel");
        for (auto* part = shift; part; part = part->getParentComponent())
            if (!part->isVisible() || !part->getLocalBounds().contains(part->getLocalArea(shift, shift->getLocalBounds())))
                throw std::runtime_error((juce::String(filename) + ": Shift clipped by " + part->getName() + "/"
                    + part->getComponentID() + " (" + part->getLocalBounds().toString() + "): "
                    + part->getLocalArea(shift, shift->getLocalBounds()).toString()).toStdString());
        const auto low = toneParameterId(slot, "CrossoverLow"), high = toneParameterId(slot, "CrossoverHigh");
        const auto frequency = [&](const juce::String& id) { return owner.parameters.getRawParameterValue(id)->load(); };
        const auto startLow = frequency(low), startHigh = frequency(high);
        const auto start = shift->getLocalBounds().getCentre().toFloat();
        const auto mouse = [&](float dx, bool pressed) {
            const auto time = juce::Time::getCurrentTime();
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), start.translated(dx, 0),
                juce::ModifierKeys(pressed ? juce::ModifierKeys::leftButtonModifier : 0),
                0, 0, 0, 0, 0, shift, shift, time, start, time, 1, dx != 0);
        };
        const auto thumbY = shift->getHeight() * 3 / 4;
        const auto restPixel = shift->createComponentSnapshot(shift->getLocalBounds()).getPixelAt(int(start.x), thumbY);
        shift->mouseDown(mouse(0, true));
        shift->mouseDrag(mouse(100, true));
        if (!(std::abs(frequency(low) - 2 * startLow) < 1.f && std::abs(frequency(high) - 2 * startHigh) < 1.f))
            throw std::runtime_error("Moving right shifts both cutoffs by the same octave: "
                + std::to_string(startLow) + "/" + std::to_string(startHigh) + " -> "
                + std::to_string(frequency(low)) + "/" + std::to_string(frequency(high)));
        expect(shift->createComponentSnapshot(shift->getLocalBounds()).getPixelAt(int(start.x), thumbY) != restPixel,
               "Shift pointer moves off centre while dragging");
        shift->mouseDrag(mouse(1000, true));
        const auto highLimit = frequency(high);
        expect(std::abs(frequency(low) / startLow - highLimit / startHigh) < .01f,
               "A cutoff hitting its limit clamps both together");
        shift->mouseDrag(mouse(900, true));
        expect(std::abs(frequency(high) - highLimit * .5f) < 1.f, "Reversing at the limit takes effect immediately");
        const auto shiftedLow = frequency(low), shiftedHigh = frequency(high);
        shift->mouseUp(mouse(900, false));
        expect(shift->createComponentSnapshot(shift->getLocalBounds()).getPixelAt(int(start.x), thumbY) == restPixel,
               "Shift pointer recentres on release");
        expect(frequency(low) == shiftedLow && frequency(high) == shiftedHigh, "Recentering leaves the shifted cutoffs in place");
        set(owner, low, startLow);
        set(owner, high, startHigh);
        writeSnapshot(editor, output, filename);
        std::cout << "Actual production-component offscreen capture (no physical monitor placement): "
                  << output.getChildFile(juce::String(filename) + ".png").getFullPathName() << '\n';
    };

    openView("FX Only");
    auto* rack = find(editor, "mainBusFxRack");
    expect(rack && rack->isVisible(), "FX Only displays the production main-bus rack");
    auto& fxCard = *selectRackNode(*rack, crossoverId);
    capture(fxCard, "multiband-linear-phase-fx-only");
    auto* total = dynamic_cast<juce::Label*>(find(editor, "pluginLatency"));
    auto* active = dynamic_cast<juce::Label*>(find(fxCard, "multibandLatency"));
    auto* settings = dynamic_cast<juce::TextButton*>(find(editor, "editorSettings"));
    expect(settings && settings->isVisible() && settings->onClick
               && settings->getBounds() == juce::Rectangle<int>(35, 22, 32, 32),
           "The settings gear replaces the original HEAVEN square");
    expect(total && total->getParentComponent() == &editor && total->getBottom() == editor.getHeight()
               && total->getHeight() == editorLayout::stackBottomPadding
               && total->getText() == "Plugin latency: 0 ms" && active && active->getText() == "Active: 0 ms",
           "FX Only displays the prepared plugin and Multiband latency");
    const auto clickBand = [&](juce::Component& card, int index) {
        auto* button = dynamic_cast<juce::TextButton*>(find(card, "multibandBand" + juce::String(index)));
        expect(button && button->isVisible() && button->onClick, "Logical band tab is available");
        button->onClick();
        expect(button->getToggleState(), "Logical band tab selects its nested rack");
        auto* nested = find(card, "multibandFxRack" + juce::String(index));
        expect(nested && nested->isVisible(), "Selected band rack is visible");
        return nested;
    };
    // Simulate a supported effect wired into the Mid branch from Routing.
    auto withMid = owner.getRoutingGraph();
    constexpr uint32_t midFx = 101;
    withMid.nodes.push_back({midFx, NodeType::delay});
    for (auto& link : withMid.links) if (link.source == crossoverId && link.sourcePin == 1) link.destination = midFx;
    withMid.links.push_back({midFx, outputId, 0, 0});
    expect(owner.setRoutingGraph(withMid, error), "Routing accepts an exclusive Mid FX path");
    static_cast<MainBusFxRackPanel*>(rack)->sync();
    auto* nested = clickBand(fxCard, 1);
    expect(find(*nested, "mainBusFxTab101") != nullptr, "Routing-added Mid effect appears in the nested rack");
    auto* mode = dynamic_cast<juce::ComboBox*>(find(fxCard, toneParameterId(processorRouting::fxSlot(crossoverId), "BandCount")));
    expect(mode && mode->onChange, "Band count control uses the shared graph edit path");
    mode->setSelectedId(1, juce::dontSendNotification); mode->onChange();
    expect(!find(fxCard, "multibandBand1")->isVisible(), "Two-band mode hides the Mid tab");
    expect(find(*clickBand(fxCard, 2), "mainBusFxTab101") == nullptr, "Two-band High does not inherit Mid FX");
    auto* historyPanel = descendant<RoutingPanel>(editor);
    expect(historyPanel != nullptr, "Band count uses the production Routing Undo owner");
    const auto history = [&](const char* title) {
        for (auto* child : historyPanel->getChildren()) if (auto* button = dynamic_cast<juce::TextButton*>(child))
            if (button->getButtonText() == title) {
                expect(button->isEnabled(), "Band count graph history action is enabled");
                button->onClick(); static_cast<MainBusFxRackPanel*>(rack)->sync(); return;
            }
        expect(false, "Production Routing history action exists");
    };
    history("Undo");
    expect(find(*clickBand(fxCard, 1), "mainBusFxTab101") != nullptr, "Undo restores band count and logical Mid path");
    history("Redo");
    expect(!find(fxCard, "multibandBand1")->isVisible(), "Redo hides Mid without moving its effects to High");
    mode->setSelectedId(2, juce::dontSendNotification); mode->onChange();
    expect(find(*clickBand(fxCard, 1), "mainBusFxTab101") != nullptr, "Three-band mode restores the Mid chain");

    openView("Stack");
    auto* stackRack = find(editor, "mainBusFxRack");
    expect(stackRack != nullptr, "Stack has a main rack");
    static_cast<MainBusFxRackPanel*>(stackRack)->sync();
    auto* stackMid = clickBand(*selectRackNode(*stackRack, crossoverId), 1);
    expect(find(*stackMid, "mainBusFxTab101") != nullptr, "Stack shows the same Mid FX chain");

    openView("Routing");
    auto* routing = descendant<RoutingPanel>(editor);
    expect(routing && routing->isVisible(), "Routing displays the production routing panel");
    expect(find(editor, "stackViewport")->getHeight() == editor.getHeight() - editorLayout::presetFooterHeight,
           "Routing reuses the preset strip instead of adding a new footer");
    routing->focusEffect(crossoverId);
    if (auto* fit = buttonWithText(buttonWithText, *routing, "Fit"); fit && fit->onClick) fit->onClick();
    expect(int(owner.getRoutingLayout().getProperty("selectedNode", 0)) == int(crossoverId),
           "Routing selected the Multiband node");
    const juce::Component* canvas = nullptr;
    for (auto* child : routing->getChildren())
        if (child->getName() == "Routing node canvas") canvas = child;
    expect(canvas != nullptr, "Routing canvas is available to distinguish the side inspector");
    ToneEffectPanel* inspector = nullptr;
    for (auto* child : routing->getChildren()) {
        if (!child->isVisible() || child->getX() < canvas->getRight()) continue;
        inspector = descendant<ToneEffectPanel>(*child);
        if (inspector) break;
    }
    expect(inspector != nullptr, "Routing capture uses the side inspector, not a canvas node card");
    expect(find(*inspector, "multibandBand0") == nullptr, "Routing inspector does not duplicate band FX tabs");
    capture(*inspector, "multiband-linear-phase-routing");

    auto* toggle = buttonWithText(buttonWithText, *inspector, "Linear Phase");
    expect(toggle && toggle->onClick, "Routing exposes the phase request");
    toggle->setToggleState(true, juce::dontSendNotification); toggle->onClick();
    for (int i = 0; i < 4; ++i) pump();
    auto* requested = dynamic_cast<juce::Label*>(find(*inspector, "multibandLatency"));
    if (!requested || requested->getText() != "Active: 0 ms | 10.67 ms pending"
        || total->getText() != "Plugin latency: 0 ms (pending)")
        throw std::runtime_error(("Expected pending latency readouts, got: " + total->getText()
            + " / " + (requested ? requested->getText() : juce::String("missing"))).toStdString());
    expect(juce::GlyphArrangement::getStringWidth(total->getFont(), total->getText()) <= total->getWidth() - 8,
           "The pending latency fits in the existing preset footer");
    writeSnapshot(editor, output, "latency-routing-pending");
    owner.releaseResources();
    owner.prepareToPlay(48000., 256);
    openView("FX Only");
    for (int i = 0; i < 4; ++i) pump();
    expect(total->getText() == "Plugin latency: 10.67 ms" && active->getText() == "Active: 10.67 ms",
           "FX Only readouts refresh after the host applies latency");
    writeSnapshot(editor, output, "latency-fx-only-active");
    const auto tab = find(*rack, "mainBusFxTab100");
    const int shownWidth = tab->getWidth();
    const auto setLatencyVisibility = [&](const char* key, bool show) {
        auto saved = owner.getRoutingLayout();
        saved.setProperty(key, show, nullptr);
        owner.setRoutingLayout(saved);
        static_cast<MainBusFxRackPanel*>(rack)->sync();
        for (int i = 0; i < 4; ++i) pump();
    };
    setLatencyVisibility(Processor::showNodeLatencyOption, false);
    expect(!active->isVisible() && tab->getWidth() < shownWidth && total->isVisible()
               && total->getText() == "Plugin latency: 10.67 ms", "Only the global latency stays visible when node readouts are off");
    writeSnapshot(editor, output, "latency-fx-only-node-readouts-off");
    setLatencyVisibility(Processor::showPluginLatencyOption, false);
    juce::MemoryBlock state;
    owner.getStateInformation(state);
    auto reopened = std::make_unique<Processor>();
    reopened->setStateInformation(state.getData(), int(state.getSize()));
    const auto restored = reopened->getLatencyReadout();
    expect(!restored.showNodeReadouts && !restored.showPluginReadout, "Both latency checkboxes persist in editor state");
    setLatencyVisibility(Processor::showNodeLatencyOption, true);
    expect(active->isVisible() && tab->getWidth() == shownWidth && !total->isVisible()
               && find(editor, "stackViewport")->getHeight() == editor.getHeight(),
           "Showing node readouts alone does not reserve a footer in FX Only");
    writeSnapshot(editor, output, "latency-fx-only-plugin-readout-off");
    setLatencyVisibility(Processor::showPluginLatencyOption, true);

    auto custom = owner.getRoutingGraph();
    custom.links.push_back({mixId, outputId, 0, 0});
    expect(owner.setRoutingGraph(custom, error), "Parallel main path accepted");
    static_cast<MainBusFxRackPanel*>(rack)->sync();
    nested = clickBand(*selectRackNode(*rack, crossoverId), 0);
    auto* editInRouting = buttonWithText(buttonWithText, *nested, "Edit in Routing");
    expect(editInRouting && editInRouting->isEnabled(), "Custom band offers a Routing handoff");
    writeSnapshot(editor, output, "latency-fx-only-routing-handoff");
    const auto before = processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString();
    routing->selectEffect(midFx);
    editInRouting->onClick();
    expect(routing->isVisible() && int(owner.getRoutingLayout().getProperty("selectedNode", 0)) == int(crossoverId)
               && processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == before,
           "Routing handoff focuses the parent Multiband without changing the graph");
    owner.releaseResources();
}

void run(const juce::File& output) {
    auto storage = std::make_unique<Processor>(); auto& owner = *storage;
    juce::String error;
    auto graph = mainBusFx::add(defaultGraph(), NodeType::granular).graph;
    graph = mainBusFx::add(graph, NodeType::granular).graph;
    expect(owner.setRoutingGraph(graph, error), "processor accepts rack topology");
    MainBusFxRackPanel rack(owner); rack.setBounds(0, 0, 904, 244);
    expect(find(rack, "mainBusFx12") && find(rack, "mainBusFx100") && find(rack, "mainBusFx101"), "same routing node cards");
    auto* card = selectRackNode(rack, 100);
    auto* pitch = dynamic_cast<juce::Slider*>(find(*card, creativeParameterId(1, size_t(CreativeParameter::granularPitch))));
    expect(pitch != nullptr, "Granular uses real modulation-capable host control");
    pitch->setValue(5, juce::sendNotificationSync);
    expect(owner.parameters.getRawParameterValue(creativeParameterId(1, size_t(CreativeParameter::granularPitch)))->load() == 5, "card updates shared parameter");
    expect(owner.parameters.getRawParameterValue(creativeParameterId(2, size_t(CreativeParameter::granularPitch)))->load() == -7, "duplicate remains independent");
    RoutingPanel routing(owner);
    rack.commitGraph = [&](const Graph& candidate, juce::String& rejection) {
        return routing.commitExternalGraphEdit(candidate, rejection);
    };
    rack.sync();
    auto* handle = find(*find(rack, "mainBusFxTab100"), "mainBusFxDrag");
    const auto now = juce::Time::getCurrentTime();
    const auto start = handle->getLocalBounds().getCentre().toFloat();
    const auto finish = start.translated(-float(handle->getParentComponent()->getWidth() + MainBusFxRackPanel::tabGap), 0);
    const auto event = [&](juce::Point<float> point) {
        return juce::MouseEvent{juce::Desktop::getInstance().getMainMouseSource(), point,
            juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 0, 0, 0, 0, 0,
            handle, handle, now, start, now, 1, true};
    };
    handle->mouseDown(event(start)); handle->mouseDrag(event(finish)); handle->mouseUp(event(finish)); pump();
    expect(mainBusFx::discover(owner.getRoutingGraph()).effects.front() == 100, "horizontal handle drag reorders actual routing nodes");
    expect(find(rack, "mainBusFx100") == card && card->isVisible(), "drag retains selected inspector identity and attachments");
    const auto history = [&](const juce::String& text) {
        for (auto* child : routing.getChildren()) if (auto* button = dynamic_cast<juce::TextButton*>(child))
            if (button->getButtonText() == text) { expect(button->isEnabled(), "shared history action enabled"); button->onClick(); rack.sync(); return; }
        expect(false, "shared history button exists");
    };
    history("Undo"); expect(mainBusFx::discover(owner.getRoutingGraph()).effects.front() == 12, "Routing Undo reverses rack drag");
    history("Redo"); expect(mainBusFx::discover(owner.getRoutingGraph()).effects.front() == 100, "Routing Redo reapplies rack drag");
    history("Undo");
    expect(owner.parameters.getRawParameterValue(creativeParameterId(1, size_t(CreativeParameter::granularPitch)))->load() == 5
        && owner.parameters.getRawParameterValue(creativeParameterId(2, size_t(CreativeParameter::granularPitch)))->load() == -7,
        "drag and shared history preserve independent duplicate parameter states");
    const auto before = processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString();
    rack.sync(); rack.resized();
    expect(processorRouting::encode(owner.getRoutingGraph(), "Graph").toXmlString() == before, "refresh and layout do not publish topology");
    auto reordered = mainBusFx::move(owner.getRoutingGraph(), 100, 0);
    expect(owner.setRoutingGraph(reordered.graph, error), "external Routing edit accepted"); rack.sync();
    expect(find(rack, "mainBusFx100") == card && card->isVisible(), "external reorder retains selection and gesture bindings");
    expect(owner.parameters.getRawParameterValue(creativeParameterId(1, size_t(CreativeParameter::granularPitch)))->load() == 5, "topology does not rewind automation");
    auto branched = owner.getRoutingGraph(); branched.links.push_back({11, 13, 0, 0});
    expect(owner.setRoutingGraph(branched, error), "custom routing accepted"); rack.sync();
    expect(!find(rack, "mainBusAddFx")->isEnabled(), "ambiguous insertion disabled");
    expect(pitch->isEnabled(), "branch FX parameters remain editable");
    expect(selectRackNode(rack, 101)->isVisible(), "ambiguous graphs still permit tab selection");
    selectRackNode(rack, 100);
    juce::MemoryBlock state; owner.getStateInformation(state);
    expect(owner.setRoutingGraph(defaultGraph(), error), "change graph before recall"); rack.sync();
    owner.setStateInformation(state.getData(), int(state.getSize())); rack.sync();
    expect(find(rack, "mainBusFx100") && find(rack, "mainBusFx101"), "session recall restores same rack identities");
    for (int skin = 0; skin < 4; ++skin) {
        owner.setSkin(skin); rack.getProperties().set(vocalstackThemeProperty, skin); rack.setNeon(skin == 1);
        const auto image = rack.createComponentSnapshot(rack.getLocalBounds());
        expect(image.isValid() && image.getWidth() == 904, "rack renders in all four skins");
    }
    auto editor = std::make_unique<Editor>(owner);
    expect(find(*editor, "mainBusFxRack") != nullptr, "Stack replaces fixed Chorale with rack");
    editor.reset();
    tabSelectionLifecycleRegressions(owner);
    stackRackGeometry();
    editorHitTestedWheelRegressions();
    tabbedInspectorsAndScreenshots(owner, output);
    filterMotionScreenshots(output);
    std::cout << "Main Bus FX rack UI/bindings/recall tests passed\n";
}
}
int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI init;
    try {
        guiTestDisplay::enumerate();
        std::cout << "Rack PNGs use offscreen component rendering, not a physical framebuffer capture\n";
        if (argc == 3 && juce::String(argv[1]) == "--tune") {
            auto out = juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]);
            expect(out.createDirectory().wasOk(), "create Tune screenshot directory");
            tuneSnapshots(out);
            tuneHistorySnapshots(out);
            return 0;
        }
        if (argc == 2 && juce::String(argv[1]) == "--geometry") { stackRackGeometry(); return 0; }
        const bool multibandPhase = argc > 1 && juce::String(argv[1]) == "--multiband-phase-screenshots";
        const bool filterMotion = argc > 1 && juce::String(argv[1]) == "--filter-motion-screenshots";
        if (multibandPhase) expect(argc <= 3, "Usage: --multiband-phase-screenshots [output-directory]");
        if (filterMotion) expect(argc <= 3, "Usage: --filter-motion-screenshots [output-directory]");
        const int outputArg = (multibandPhase || filterMotion) ? 2 : 1;
        const auto output = juce::File::getCurrentWorkingDirectory().getChildFile(
            argc > outputArg ? argv[outputArg] : "mainbus-rack-screenshots");
        expect(output.createDirectory().wasOk(), "create rack screenshot directory");
        if (multibandPhase) { multibandPhaseScreenshots(output); return 0; }
        if (filterMotion) { filterMotionScreenshots(output); return 0; }
        waveshaperVolumeMatchRecall();
        std::cout << "Waveshaper Volume Match recall passed" << std::endl;
        run(output);
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
