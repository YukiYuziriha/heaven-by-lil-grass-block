#pragma once

#include "NodeGalleryTests.h"

namespace vocalstack::showcaseCapture {
namespace ui = toneUiTests;

inline constexpr int sampleRate = 48000, fps = 25, frameCount = 100, blockSize = 256;
inline constexpr uint32_t leadId = 1, effectId = 100, outputId = 13;

inline void place(juce::ValueTree& layout, int id, int x, int y) {
    juce::ValueTree entry("NODE");
    entry.setProperty("id", id, nullptr);
    entry.setProperty("x", x, nullptr);
    entry.setProperty("y", y, nullptr);
    entry.setProperty("expanded", false, nullptr);
    layout.addChild(entry, -1, nullptr);
}

inline Graph setupGraph(bool multiband, juce::ValueTree& layout) {
    const auto type = multiband ? NodeType::crossover : NodeType::granular;
    Graph graph{{{leadId, NodeType::lead}, {effectId, type}, {outputId, NodeType::output}},
                {{leadId, effectId, 0, 0}}};
    place(layout, leadId, 0, 169);
    place(layout, effectId, 244, multiband ? 150 : 169);
    place(layout, outputId, 772, 169);
    if (multiband) {
        graph.nodes[1].crossoverLow = 340;
        graph.nodes[1].crossoverHigh = 3200;
        graph.nodes[1].crossoverSlope = 1;
        const std::array bands{NodeType::compressor, NodeType::saturator, NodeType::stereo};
        for (int band = 0; band < int(bands.size()); ++band) {
            const uint32_t id = 101 + uint32_t(band);
            graph.nodes.push_back({id, bands[size_t(band)]});
            graph.links.push_back({effectId, id, 0, band});
            graph.links.push_back({id, outputId, 0, 0});
            place(layout, int(id), 508, 29 + band * 140);
        }
    } else {
        graph.nodes.push_back({101, NodeType::reverb});
        graph.links.push_back({effectId, 101, 0, 0});
        graph.links.push_back({101, outputId, 0, 0});
        place(layout, 101, 508, 169);
    }
    return graph;
}

inline ModulationState setupParameters(Processor& owner, bool multiband) {
    using P = CreativeParameter;
    const auto creative = [](P p) { return creativeParameterId(1, size_t(p)); };
    ui::write(owner, "levelOn", 0);
    ui::write(owner, "advancedOn", 1);
    for (size_t slot = 0; slot < 8; ++slot) ui::write(owner, voicePresentParameterId(slot), 0);
    ModulationState mods;
    const auto assign = [&](juce::String target, float rate, float phase, float depth) {
        auto& lfo = mods.modulators.emplace_back();
        lfo.id = uint32_t(mods.modulators.size());
        lfo.rateHz = rate;
        lfo.phase = phase;
        mods.assignments.push_back({lfo.id, target, depth, true});
    };
    if (multiband) {
        ui::write(owner, "fx2Mix", 100);
        ui::write(owner, "fx2compressor_threshold", -25);
        ui::write(owner, "fx3Mix", 65);
        ui::write(owner, "fx3saturator_drive", 9);
        ui::write(owner, "fx4Mix", 100);
        ui::write(owner, utilityParameterId(4, size_t(UtilityParameter::stereoWidth)), 145);
        assign(toneParameterId(1, "CrossoverLow"), .5f, .07f, .12f);
        assign(toneParameterId(1, "CrossoverHigh"), .25f, .39f, .14f);
    } else {
        ui::write(owner, "fx1Mix", 76);
        ui::write(owner, "fx2Mix", 23);
        ui::write(owner, creative(P::granularPitch), -5);
        ui::write(owner, creative(P::granularSize), 108);
        ui::write(owner, creative(P::granularDensity), 32);
        ui::write(owner, creative(P::granularPosition), 440);
        ui::write(owner, creative(P::granularSpread), 83);
        ui::write(owner, creative(P::granularJitter), 22);
        assign(creative(P::granularSize), .5f, .11f, .29f);
        assign(creative(P::granularDensity), .25f, .23f, .23f);
        assign(creative(P::granularPosition), .25f, .67f, .24f);
    }
    juce::String error;
    const bool accepted = owner.setModulationState(mods, error);
    ui::require(accepted, "Showcase LFO assignments: " + error);
    return mods;
}

inline float sample(int index, int channel) {
    const double t = double(index) / sampleRate, tau = juce::MathConstants<double>::twoPi;
    const auto lfo = [&](double hz, double phase = 0.) { return std::sin(tau * (hz * t + phase)); };
    const auto tone = [&](double hz, double sweep, double rate) {
        return std::sin(tau * hz * t + (sweep / rate) * lfo(rate, .13 * channel));
    };
    const double pulse = .68 + .27 * lfo(2, .14 * channel);
    return float(pulse * (.20 * tone(108, 13, .5) + .11 * tone(265, 33, .75)
        + .08 * (1 + .6 * lfo(.75)) * tone(704, 86, .5)
        + .062 * tone(1744, 192, 1) + .054 * (1 + .65 * lfo(1.25)) * tone(3728, 460, .75)
        + .025 * tone(channel == 0 ? 6480 : 6832, 650, .5)
        + .012 * tone(10144, 1000, .75)));
}

inline void runAppearance(bool grass, const juce::File& destination) {
    guiTestDisplay::enumerate();
    ui::require(destination.createDirectory().wasOk(), "Cannot create showcase frame directory");
    const auto owner = std::make_unique<Processor>();
    owner->setSkin(grass ? int(Theme::grass) : int(Theme::neon));
    owner->setMotionPercent(100);
    juce::ValueTree layout("RoutingLayout");
    layout.setProperty("stackEditorHeight", 1082, nullptr);
    layout.setProperty("routingEditorWidth", 1600, nullptr);
    layout.setProperty("routingEditorHeight", 1082, nullptr);
    layout.setProperty("inspectorVisible", false, nullptr);
    layout.setProperty("modulationVisible", false, nullptr);
    if (!grass) {
        const auto wetOut = wetBoundaryId(effectId, false), wetReturn = wetBoundaryId(effectId, true);
        Graph graph{{{leadId, NodeType::lead}, {effectId, NodeType::granular}, {outputId, NodeType::output},
                     {101, NodeType::delay}, {102, NodeType::reverb}, {wetOut, NodeType::wetInput},
                     {wetReturn, NodeType::wetOutput}},
                    {{leadId, effectId, 0}, {effectId, outputId, 0}, {wetOut, 101, 0}, {101, 102, 0}, {102, wetReturn, 0}}};
        for (auto& node : graph.nodes)
            if (node.id == 101 || node.id == 102 || node.id == wetOut || node.id == wetReturn) node.wetOwner = effectId;
        place(layout, leadId, 0, 60);
        place(layout, effectId, 260, 60);
        place(layout, outputId, 720, 60);
        place(layout, 101, 520, 265);
        place(layout, 102, 75, 265);
        juce::String error;
        ui::require(owner->setRoutingGraph(graph, error), "Showcase wet graph: " + error);
    }
    owner->setRoutingLayout(layout);
    owner->prepareToPlay(sampleRate, blockSize);
    juce::Component host;
    Editor editor(*owner);
    editor.setVisible(true);
    ui::action(editor, grass ? "Stack" : "Routing");
    editor.setSize(1600, 1082);
    const auto work = guiTestDisplay::selected().userArea.reduced(12);
    const float scale = std::min({1.f, float(work.getWidth()) / editor.getWidth(), float(work.getHeight()) / editor.getHeight()});
    host.setSize(int(std::ceil(editor.getWidth() * scale)), int(std::ceil(editor.getHeight() * scale)));
    editor.setTransform(juce::AffineTransform::scale(scale));
    host.addAndMakeVisible(editor);
    guiTestDisplay::attach(host);
    if (!grass) {
        auto* routing = ui::find<RoutingPanel>(editor, [](auto& panel) { return panel.isShowing(); });
        ui::require(routing, "Neon showcase needs the Routing view");
        ui::action(*routing, "Fit");
    }

    juce::AudioBuffer<float> audio(owner->getTotalNumOutputChannels(), blockSize);
    juce::MidiBuffer midi;
    int position = 0;
    for (int frame = 0; frame < frameCount; ++frame) {
        for (int remaining = sampleRate / fps; remaining > 0;) {
            const auto count = std::min(blockSize, remaining);
            audio.setSize(audio.getNumChannels(), count, false, false, true);
            audio.clear();
            for (int i = 0; i < count; ++i, ++position)
                for (int channel = 0; channel < 2; ++channel)
                    audio.setSample(channel, i, sample(position, channel));
            owner->processBlock(audio, midi);
            remaining -= count;
        }
        juce::Thread::sleep(40);
        juce::Timer::callPendingTimersSynchronously();
        editor.getProperties().set(vocalstackAnimationTimeOverrideProperty, 1000. * frame / fps);
        const auto image = editor.createComponentSnapshot(editor.getLocalBounds().withTrimmedBottom(22));
        const auto path = destination.getChildFile("frame-" + juce::String(frame).paddedLeft('0', 3) + ".png");
        juce::FileOutputStream stream(path);
        ui::require(stream.openedOk() && juce::PNGImageFormat().writeImageToStream(image, stream), "Cannot write " + path.getFullPathName());
    }
    owner->releaseResources();
}

inline void run(bool multiband, const juce::File& destination) {
    const juce::String name = multiband ? "Multiband" : "Granular";
    guiTestDisplay::enumerate();
    ui::require(destination.createDirectory().wasOk(), "Cannot create showcase frame directory");
    auto owner = std::make_unique<Processor>();
    owner->setSkin(1);
    owner->setMotionPercent(0); // Keep the surrounding theme still; only the real FX/controls move.
    juce::ValueTree layout("RoutingLayout");
    layout.setProperty("editorView", "stack", nullptr);
    layout.setProperty("stackEditorHeight", 720, nullptr);
    layout.setProperty("routingEditorWidth", 1600, nullptr);
    layout.setProperty("routingEditorHeight", 1060, nullptr);
    layout.setProperty("inspectorVisible", true, nullptr);
    layout.setProperty("inspectorWidth", 480, nullptr);
    layout.setProperty("modulationVisible", false, nullptr);
    layout.setProperty("zoom", .5, nullptr);
    const auto graph = setupGraph(multiband, layout);
    juce::String error;
    const bool installed = owner->setRoutingGraph(graph, error);
    ui::require(installed, "Showcase routing graph: " + error);
    owner->setRoutingLayout(layout);
    const auto mods = setupParameters(*owner, multiband);
    owner->prepareToPlay(sampleRate, blockSize);
    juce::Component host;
    Editor editor(*owner);
    editor.setVisible(true);
    ui::action(editor, "Routing");
    // The live analyzer requires a showing component. Scale only its native host placement;
    // createComponentSnapshot below renders the editor at its unscaled design size.
    const auto work = guiTestDisplay::selected().userArea.reduced(12);
    const float scale = std::min({1.f, float(work.getWidth()) / editor.getWidth(), float(work.getHeight()) / editor.getHeight()});
    host.setSize(int(std::ceil(editor.getWidth() * scale)), int(std::ceil(editor.getHeight() * scale)));
    editor.setTransform(juce::AffineTransform::scale(scale));
    host.addAndMakeVisible(editor);
    guiTestDisplay::attach(host);
    auto* routing = ui::find<RoutingPanel>(editor, [](auto& panel) { return panel.isShowing(); });
    ui::require(routing && editor.getWidth() == 1600 && editor.getHeight() == 1060, "Wide production Routing view required");
    routing->selectEffect(effectId);
    const double zoomBefore = double(owner->getRoutingLayout().getProperty("zoom"));
    ui::action(*routing, "Fit"); // Production button callback, not a test approximation of Fit.
    const auto fitted = owner->getRoutingLayout();
    ui::require(double(fitted.getProperty("zoom")) > zoomBefore && int(fitted.getProperty("selectedNode")) == int(effectId)
        && int(fitted.getProperty("inspectorWidth")) == 480, "Fit did not zoom the graph with the wide inspector selected");
    auto* canvas = ui::find<juce::Component>(*routing, [](auto& component) { return component.getName() == "Routing node canvas"; });
    const auto inInspector = [&](juce::Component& component) {
        return canvas && component.isShowing() && routing->getLocalArea(&component, component.getLocalBounds()).getX() >= canvas->getRight();
    };
    if (multiband) for (const auto* field : {"CrossoverLow", "CrossoverHigh"}) {
        auto* slider = ui::find<juce::Slider>(*routing, [&](auto& candidate) {
            return inInspector(candidate) && candidate.getComponentID() == toneParameterId(1, field);
        });
        ui::require(slider && toneui::monitorIntersectsAncestors(*slider), "Modulated crossover slider is outside the capture");
    }
    const auto getSpectrum = [&] { return ui::find<toneui::CrossoverVisual>(*routing, inInspector); };
    const auto getGrains = [&] {
        return ui::find<CreativeEffectVisual>(*routing, [&](auto& visual) {
            return inInspector(visual) && visual.getName() == "Grain parameter envelope graph";
        });
    };

    juce::AudioBuffer<float> audio(owner->getTotalNumOutputChannels(), blockSize);
    juce::MidiBuffer midi;
    int position = 0;
    const auto process = [&](int samples) {
        double energy = 0;
        for (; samples > 0;) {
            const int count = std::min(samples, blockSize);
            audio.setSize(audio.getNumChannels(), count, false, false, true);
            audio.clear();
            for (int i = 0; i < count; ++i, ++position)
                for (int c = 0; c < 2; ++c) audio.setSample(c, i, sample(position, c));
            owner->processBlock(audio, midi);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < count; ++i) {
                const float value = audio.getSample(c, i);
                ui::require(std::isfinite(value), "Nonfinite showcase PCM");
                energy += value * value;
            }
            samples -= count;
        }
        return energy;
    };

    // Granular's guide doesn't subscribe to PCM. Observe the actual slot output independently.
    if (!multiband) owner->retainFxMonitor(1);
    juce::Thread::sleep(40);
    juce::Timer::callPendingTimersSynchronously();
    // A real graph activation can rebuild the inspector on the next timer tick.
    process(sampleRate);
    juce::Thread::sleep(40);
    juce::Timer::callPendingTimersSynchronously();
    process(3 * sampleRate); // Complete the LFO cycles and warm the Granular lookback buffer.
    std::vector<float> minTarget(mods.assignments.size(), 1), maxTarget(mods.assignments.size(), 0);
    juce::Image firstPlot;
    bool plotMoved = false, wetSignal = false;
    decltype(FxMonitorFrame::sequence) lastSequence = 0;
    for (int frame = 0; frame < frameCount; ++frame) {
        ui::require(process(sampleRate / fps) > .001, "Silent showcase output");
        juce::Thread::sleep(40);
        juce::Timer::callPendingTimersSynchronously();
        nodeGalleryTests::refresh(editor, position * 1000. / sampleRate);
        juce::Component* plot = nullptr;
        if (multiband) {
            toneui::CrossoverVisual* spectrum = nullptr;
            updateUiTests::waitFor([&] {
                // The Routing timer can rebuild the inspector as the graph becomes active.
                spectrum = getSpectrum();
                return spectrum && spectrum->hasLiveFrame() && spectrum->monitorFrame().bandCount == 3
                    && spectrum->monitorFrame().sequence > lastSequence;
            }, "Missing fresh measured three-band spectra at frame " + juce::String(frame));
            lastSequence = spectrum->monitorFrame().sequence;
            plot = spectrum;
        } else {
            plot = getGrains();
            FxMonitorFrame fx;
            if (!wetSignal && owner->readFxMonitor(1, fx) && fx.nodeKind == int(NodeType::granular)) {
                double output = 0, delta = 0;
                for (size_t i = 0; i < FxMonitorFrame::sampleCount; ++i) {
                    const double y = fx.output[0][i], difference = y - fx.input[0][i];
                    output += y * y;
                    delta += difference * difference;
                }
                wetSignal = output > .01 && delta > .01;
            }
        }
        ui::require(plot && toneui::monitorIntersectsAncestors(*plot), "Production side inspector plot is not visible");
        const auto snapshot = owner->getModulationSnapshot();
        for (size_t i = 0; i < mods.assignments.size(); ++i) {
            const auto& id = mods.assignments[i].targetParameterId;
            const auto target = std::find_if(snapshot.targets.begin(), snapshot.targets.end(), [&](const auto& t) { return t.parameterId == id; });
            ui::require(snapshot.consistent && target != snapshot.targets.end(), "Missing effective LFO target: " + id);
            minTarget[i] = std::min(minTarget[i], target->effectiveNormalized);
            maxTarget[i] = std::max(maxTarget[i], target->effectiveNormalized);
        }
        if (!plotMoved) {
            auto current = plot->createComponentSnapshot(plot->getLocalBounds());
            if (firstPlot.isNull()) firstPlot = current;
            else plotMoved = !updateUiTests::samePixels(firstPlot, current);
        }
        const auto image = editor.createComponentSnapshot(editor.getLocalBounds());
        const auto file = destination.getChildFile("frame-" + juce::String(frame).paddedLeft('0', 3) + ".png");
        juce::FileOutputStream stream(file);
        ui::require(stream.openedOk() && juce::PNGImageFormat().writeImageToStream(image, stream), "Cannot write showcase frame " + file.getFullPathName());
    }
    if (!multiband) owner->releaseFxMonitor(1);
    ui::require(plotMoved && (multiband || wetSignal), "Showcase plot must animate and the DSP must process audio");
    for (size_t i = 0; i < minTarget.size(); ++i)
        ui::require(maxTarget[i] - minTarget[i] > .1f, "Insufficient effective LFO excursion");
    owner->releaseResources();
    std::cout << name << ": " << frameCount << " production component snapshots at " << fps
              << " fps; Fit invoked, live DSP and plot motion verified\n";
}
} // namespace vocalstack::showcaseCapture
