#include "PluginEditor.h"
#include "GuiTestDisplay.h"
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace vocalstack;
using namespace juce;
using P = UtilityParameter;

void check(bool condition, const String& message) {
    if (!condition) throw std::runtime_error(message.toStdString());
}

template <class T, class Predicate>
T* find(Component& root, const Predicate& matches) {
    if (auto* target = dynamic_cast<T*>(&root); target && matches(*target)) return target;
    for (auto* child : root.getChildren())
        if (auto* target = find<T>(*child, matches)) return target;
    return nullptr;
}

template <class T = Component>
T& byId(Component& root, const String& id) {
    auto* target = find<T>(root, [&](auto& c) { return c.getComponentID() == id; });
    check(target != nullptr, "Missing component: " + id);
    return *target;
}

TextButton& button(Component& root, const String& text) {
    auto* target = find<TextButton>(root, [&](auto& b) { return b.getButtonText() == text; });
    check(target != nullptr, "Missing button: " + text);
    return *target;
}

bool visibleInTree(const Component& c) {
    // isShowing() requires a native peer; snapshots use only the component tree.
    for (auto* current = &c; current; current = current->getParentComponent())
        if (!current->isVisible()) return false;
    return true;
}

void click(Button& b) {
    check(visibleInTree(b) && b.isEnabled() && bool(b.onClick), "Cannot activate " + b.getButtonText());
    // Dispatch the production callback synchronously without native mouse input.
    if (b.getClickingTogglesState()) b.setToggleState(!b.getToggleState(), dontSendNotification);
    b.onClick();
}

void checkFramed(Component& c) {
    check(visibleInTree(c) && !c.getLocalBounds().isEmpty(), "Not visible: " + c.getName());
    for (auto* parent = c.getParentComponent(); parent; parent = parent->getParentComponent())
        check(parent->getLocalBounds().contains(parent->getLocalArea(&c, c.getLocalBounds())),
              "Clipped component: " + c.getName() + " (" + c.getComponentID() + ")");
}

uint32_t setUp(Processor& owner) {
    // A small real Lead -> Mix -> Auto Level -> Output graph, shared by both views.
    auto graph = defaultGraph(false);
    std::erase_if(graph.nodes, [](const auto& node) { return node.type == NodeType::voice; });
    std::erase_if(graph.links, [&](const auto& link) {
        return std::none_of(graph.nodes.begin(), graph.nodes.end(), [&](const auto& n) { return n.id == link.source; });
    });
    auto edit = mainBusFx::add(graph, NodeType::autoLevel);
    String error;
    check(edit.changed, "Cannot add Auto Level to Main Bus FX");
    const bool accepted = owner.setRoutingGraph(edit.graph, error);
    check(accepted, "Cannot set preview graph: " + error);
    const auto effects = mainBusFx::discover(owner.getRoutingGraph()).effects;
    check(effects.size() == 1, "Expected one Main Bus FX slot");
    const auto id = effects.front();
    const int slot = routingFxSlot(id);
    check(slot > 0, "Invalid Auto Level slot");

    ValueTree layout("RoutingLayout");
    layout.setProperty("inspectorWidth", 456, nullptr);
    layout.setProperty("modulationVisible", false, nullptr);
    for (const auto& node : edit.graph.nodes) {
        ValueTree position("NODE");
        position.setProperty("id", int(node.id), nullptr);
        position.setProperty("x", node.type == NodeType::lead ? 0 : node.type == NodeType::mix ? 220 : node.id == id ? 460 : 700, nullptr);
        position.setProperty("y", 0, nullptr);
        layout.addChild(position, -1, nullptr);
    }
    owner.setRoutingLayout(layout);
    return id;
}

void checkPanel(UtilityEffectPanel& panel, Processor& owner, size_t slot, bool showAdvanced) {
    const auto fieldId = [slot](P field) { return utilityParameterId(slot, size_t(field)); };
    auto& mix = byId<Slider>(panel, fxParameterId(slot, "Mix"));
    auto& advanced = byId<TextButton>(panel, "autoLevelAdvanced");
    auto& manual = byId<Button>(panel, fieldId(P::autoLevelManualActivity));
    auto& threshold = byId<Slider>(panel, fieldId(P::autoLevelActivityThresholdDb));
    auto& amount = byId<Slider>(panel, fieldId(P::autoLevelAmount));
    auto& maxCut = byId<Slider>(panel, fieldId(P::autoLevelMaxCutDb));
    auto& visual = byId<Component>(panel, "utilityVisual");
    auto* monitorHelp = dynamic_cast<TooltipClient*>(&visual);

    check(mix.getSliderStyle() == Slider::LinearHorizontal
              && bool(mix.getProperties()["vocalstackTexturedBar"])
              && mix.getLookAndFeel().getSliderLayout(mix).textBoxBounds.getHeight() >= 20,
          "Auto Level Mix is not the thick textured crossfade");
    check(mix.getTooltip().containsIgnoreCase("dry") && advanced.getTooltip().isNotEmpty()
              && manual.getTooltip().isNotEmpty() && threshold.getTooltip().isNotEmpty()
              && monitorHelp && monitorHelp->getTooltip().contains("Correction"),
          "Auto Level is missing control or monitor help");
    checkFramed(panel);
    checkFramed(mix);
    checkFramed(advanced);
    checkFramed(visual);
    for (auto field : {P::autoLevelTargetDb, P::autoLevelAverageMs, P::autoLevelResponseMs,
                       P::autoLevelToleranceDb, P::autoLevelMaxBoostDb, P::autoLevelOutputTrimDb}) {
        auto& dial = byId<Slider>(panel, fieldId(field));
        checkFramed(dial);
        check(dial.getTooltip().isNotEmpty(), "Missing tooltip for " + dial.getName());
    }

    check(!advanced.getToggleState() && !visibleInTree(manual) && !visibleInTree(amount)
              && !visibleInTree(maxCut) && !visibleInTree(threshold), "Advanced controls should start hidden");
    click(advanced);
    check(visibleInTree(manual) && visibleInTree(amount) && visibleInTree(maxCut) && !visibleInTree(threshold),
          "Automatic activity should hide the manual threshold");
    auto* mode = owner.parameters.getRawParameterValue(fieldId(P::autoLevelManualActivity));
    check(mode != nullptr && mode->load() < .5f, "Expanding Advanced changed the detector mode");
    click(manual);
    check(mode->load() >= .5f && visibleInTree(threshold), "Manual Activity should expose the threshold");
    click(advanced);
    check(mode->load() >= .5f && !visibleInTree(manual) && !visibleInTree(threshold),
          "Collapsing Advanced should hide controls without changing detector mode");
    click(advanced);
    check(manual.getToggleState() && visibleInTree(threshold), "Reopening Advanced lost Manual Activity");
    if (showAdvanced) {
        for (auto* control : std::initializer_list<Component*>{&manual, &amount, &maxCut, &threshold})
            checkFramed(*control);
    } else {
        click(manual);
        check(mode->load() < .5f && !visibleInTree(threshold), "Automatic activity did not hide the threshold");
        click(advanced);
    }
}

constexpr int sampleRate = 48000, blockSize = 480;
constexpr double targetDb = -18., toleranceDb = 1., trimDb = 1., wetMix = .65;

void setParameter(Processor& owner, const String& id, float value) {
    auto* p = owner.parameters.getParameter(id);
    check(p != nullptr, "Missing audio fixture parameter: " + id);
    p->setValueNotifyingHost(p->convertTo0to1(value));
}

void prepareAudio(Processor& owner, size_t slot) {
    for (const auto* id : {"levelOn", "doubleOn", "formantOn", "bypass", "outputGain", "double"})
        setParameter(owner, id, 0);
    setParameter(owner, "globalMix", 100);
    setParameter(owner, "leadOn", 1);
    setParameter(owner, fxParameterId(slot, "On"), 1);
    const auto set = [&](P field, float value) { setParameter(owner, utilityParameterId(slot, size_t(field)), value); };
    set(P::autoLevelTargetDb, float(targetDb));
    set(P::autoLevelToleranceDb, float(toleranceDb));
    set(P::autoLevelAverageMs, 250);
    set(P::autoLevelResponseMs, 200);
    set(P::autoLevelOutputTrimDb, float(trimDb));
    owner.prepareToPlay(sampleRate, blockSize);
}

void frameEditor(Component& peer, Editor& editor, int width, int height) {
    const auto work = guiTestDisplay::selected().userArea.reduced(8);
    const float scale = jmin(1.f, float(work.getWidth()) / width, float(work.getHeight()) / height);
    const auto bounds = Rectangle<int>(int(std::ceil(width * scale)), int(std::ceil(height * scale)))
        .withCentre(work.getCentre());
    peer.setBounds(bounds);
    editor.setTransform(AffineTransform::scale(scale));
    editor.setSize(width, height);
    if (!peer.isOnDesktop()) {
        // FxMonitorView requires isShowing(); use a transparent peer, not a test subscription.
        peer.addToDesktop(ComponentPeer::windowIsTemporary | ComponentPeer::windowIgnoresMouseClicks
                          | ComponentPeer::windowIgnoresKeyPresses);
        peer.setAlpha(0.f);
        peer.setVisible(true);
    }
    check(guiTestDisplay::selected().userArea.contains(peer.getScreenBounds()), "Preview peer escaped its display");
}

void checkDb(double actual, double expected, const String& context) {
    check(std::isfinite(actual) && std::abs(actual - expected) < .12,
          context + ": expected " + String(expected, 2) + " dB, got " + String(actual, 2) + " dB");
}

template <class Channels>
double windowDb(const Channels& channels) {
    double power = 0;
    for (const auto& channel : channels)
        for (float sample : channel) power += double(sample) * sample;
    return 10 * std::log10(power / (2 * FxMonitorFrame::sampleCount));
}

double feedPlateau(Processor& owner, double inputDb, int blocks) {
    // 200 Hz gives two whole cycles per block and per detector bin. Use different
    // stereo amplitudes but normalize their mean power to the requested RMS.
    constexpr double rightScale = -.75;
    const double amplitude = std::pow(10., inputDb / 20.) * 2 / std::sqrt(1 + rightScale * rightScale);
    std::array<float, blockSize> tone{};
    for (int i = 0; i < blockSize; ++i)
        tone[size_t(i)] = float(amplitude * std::sin(2 * std::numbers::pi * 200 * i / sampleRate));
    AudioBuffer<float> audio(2, blockSize);
    MidiBuffer midi;
    constexpr int tailBlocks = 20;
    double outputPower = 0;
    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < blockSize; ++i) {
            audio.setSample(0, i, tone[size_t(i)]);
            audio.setSample(1, i, float(tone[size_t(i)] * rightScale));
        }
        owner.processBlock(audio, midi);
        if (block >= blocks - tailBlocks)
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < blockSize; ++i) {
                    const auto sample = audio.getSample(c, i);
                    outputPower += double(sample) * sample;
                }
    }
    return 10 * std::log10(outputPower / (2 * tailBlocks * blockSize));
}

template <class Predicate>
void waitForTimers(const Predicate& ready, const String& failure) {
    const auto deadline = Time::getMillisecondCounterHiRes() + 1000.;
    do {
        Timer::callPendingTimersSynchronously();
        if (ready()) return;
        Thread::sleep(2);
    } while (Time::getMillisecondCounterHiRes() < deadline);
    check(false, failure);
}

void checkLiveMeter(UtilityEffectPanel& panel, Processor& owner, uint32_t id, size_t slot, const String& context) {
    auto& view = byId<toneui::FxMonitorView>(panel, "utilityVisual");
    check(toneui::monitorIntersectsAncestors(view), context + ": monitor is not visible to production subscription");
    // A tab or viewport change can defer subscription until the next UI timer.
    // Keep giving the actual processor audio until the selected panel sees a frame.
    waitForTimers([&] {
        if (view.hasLiveFrame() && !view.isStreamStalled()) return true;
        feedPlateau(owner, -24., 20);
        return false;
    }, context + ": production panel did not subscribe to live audio");

    uint64_t sequence = view.monitorFrame().sequence;
    owner.reset();
    FxMonitorFrame frame;
    check(!owner.readFxMonitor(slot, frame), context + ": reset left stale telemetry");

    for (double inputDb : {-24., -12.}) {
        const auto audioDb = feedPlateau(owner, inputDb, inputDb < targetDb ? 260 : 210);
        check(owner.readFxMonitor(slot, frame) && frame.sequence > sequence && frame.nodeId == id
                  && frame.nodeKind == int(NodeType::autoLevel) && frame.sampleRate == sampleRate && frame.autoLevel,
              context + ": no fresh Auto Level frame from Processor");
        sequence = frame.sequence;
        // Read the frame received by the real widget's timer, not just the processor's mailbox.
        waitForTimers([&] {
            return view.hasLiveFrame() && !view.isStreamStalled() && view.monitorFrame().sequence == sequence;
        }, context + ": panel did not receive the latest live frame");

        const auto& displayed = view.monitorFrame();
        const double error = targetDb - inputDb;
        const double correction = std::copysign(std::abs(error) - toleranceDb, error);
        const double postMix = 20 * std::log10(1 - wetMix + wetMix * std::pow(10., (correction + trimDb) / 20.));
        check(displayed.autoLevel && displayed.autoLevel->status == AutoLevelStatus::tracking,
              context + ": expected tracking status");
        checkDb(displayed.autoLevel->correctionDb, correction, context + " wet correction");
        checkDb(windowDb(displayed.input), inputDb, context + " input meter");
        checkDb(audioDb, inputDb + postMix, context + " processor output");
        checkDb(windowDb(displayed.output), audioDb, context + " output meter vs. processor output");
        const auto& last = displayed.utilityHistory.bins.back();
        check(displayed.utilityHistory.used > 0 && last.appliedGainValid, context + ": no measured post-Mix bin");
        checkDb(last.inputDb, inputDb, context + " history input");
        checkDb(last.outputDb, audioDb, context + " history output");
        checkDb(last.appliedGainDb, postMix, context + " history gain");
    }
    const auto& history = view.monitorFrame().utilityHistory;
    check(history.used == history.capacity && std::any_of(history.bins.begin(), history.bins.end(),
              [](const auto& bin) { return bin.appliedGainValid && bin.appliedGainDb > 3.; })
              && history.bins.back().appliedGainDb < -2., context + ": trace did not retain boost-to-cut transition");
}

struct Snapshots { Image stack, routing; };

Snapshots render(Theme skin) {
    auto owner = std::make_unique<Processor>();
    owner->setSkin(int(skin));
    const auto id = setUp(*owner);
    const auto slot = size_t(routingFxSlot(id));
    prepareAudio(*owner, slot);
    Component peer;
    Editor editor(*owner);
    editor.getProperties().set(vocalstackAnimationTimeOverrideProperty, 0.0);
    peer.addAndMakeVisible(editor);
    frameEditor(peer, editor, 960, 880);

    auto& stackViewport = byId<Viewport>(editor, "stackViewport");
    auto& rack = byId(editor, "mainBusFxRack");
    auto& tab = byId(rack, "mainBusFxTab" + String(id));
    auto& handle = byId<TextButton>(tab, "mainBusFxDrag");
    check(handle.getButtonText().startsWith("Auto Level"), "Stack tab is not Auto Level");
    click(handle);
    stackViewport.setViewPosition(0, rack.getBottom());
    checkFramed(rack);
    checkFramed(handle);
    auto& stack = byId<UtilityEffectPanel>(byId(rack, "mainBusFx" + String(id)), "mainBusFxFullPanel");
    auto& mix = byId<Slider>(stack, fxParameterId(slot, "Mix"));
    mix.setValue(wetMix * 100., sendNotificationSync);
    checkPanel(stack, *owner, slot, false);
    checkLiveMeter(stack, *owner, id, slot, "Stack");
    // Frame the full rack without the unrelated scrolled Stack controls or the local preset path.
    const auto stackArea = editor.getLocalArea(&rack, rack.getLocalBounds()).expanded(8);
    const auto stackImage = editor.createComponentSnapshot(stackArea);

    stackViewport.setViewPosition(0, 0);
    click(button(editor, "Routing"));
    frameEditor(peer, editor, 1260, 1140);
    auto* routing = find<RoutingPanel>(editor, [](auto& c) { return visibleInTree(c); });
    check(routing != nullptr, "Missing Routing panel");
    routing->selectEffect(id);
    click(button(*routing, "Fit"));
    auto* inspector = find<UtilityEffectPanel>(*routing, [&](auto& p) {
        // The canvas can also host inline controls; only the inspector is a grandchild of Routing.
        auto* parent = p.getParentComponent();
        return visibleInTree(p) && parent && parent->getParentComponent() == routing
            && p.getName() == "Auto Level inspector";
    });
    check(inspector != nullptr, "Missing Routing Auto Level inspector");
    check(byId<Slider>(*inspector, fxParameterId(slot, "Mix")).getValue() == wetMix * 100.,
          "Routing did not inherit the Stack Mix value");
    checkPanel(*inspector, *owner, slot, true);
    checkLiveMeter(*inspector, *owner, id, slot, "Routing");
    auto routingImage = editor.createComponentSnapshot(stackViewport.getBounds());
    owner->releaseResources();
    return {stackImage, routingImage};
}

void writePng(const Image& image, const File& file) {
    MemoryOutputStream encoded;
    check(image.isValid() && PNGImageFormat().writeImageToStream(image, encoded), "Cannot encode native snapshot");
    check(file.replaceWithData(encoded.getData(), encoded.getDataSize()), "Cannot write " + file.getFullPathName());
    std::cout << file.getFullPathName() << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        ScopedJuceInitialiser_GUI gui;
        check(argc == 2, "Usage: Auto Level UI Preview <existing output directory>");
        const auto dir = File::getCurrentWorkingDirectory().getChildFile(argv[1]);
        check(dir.isDirectory(), "Screenshot output directory does not exist");
        guiTestDisplay::enumerate();
        const auto device = render(Theme::device);
        check(device.stack.isValid() && device.routing.isValid(), "Invalid Device skin snapshots");
        const auto neon = render(Theme::neon);
        writePng(neon.stack, dir.getChildFile("auto-level-native-stack.png"));
        writePng(neon.routing, dir.getChildFile("auto-level-native-routing.png"));
        std::cout << "Offscreen Stack and Routing live-meter checks passed in Device and Neon.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
