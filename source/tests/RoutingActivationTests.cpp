// Standalone DSP tests; compile as C++20 with source/src on the include path.
// With a JUCE processor target's definitions/link libraries, also run host tests.
#include "Routing.h"
#if JUCE_MODULE_AVAILABLE_juce_audio_processors
#include "PluginProcessor.h"
#include "PresetManager.h"
#include <future>
#include <thread>
#endif
#include <iostream>
#include <stdexcept>

using namespace vocalstack;

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

Graph morphGraph() {
    return {{{1, NodeType::lead}, {14, NodeType::sidechain}, {100, NodeType::spectralMorph},
             {13, NodeType::output}}, {{1, 100, 0}, {14, 100, 1}, {100, 13, 0}}};
}

void graphContract() {
    constexpr int latency = SpectralMorph::latencySamples;
    auto g = morphGraph();
    g.nodes[2].mix = 0;
    check(RoutingExecutor::graphLatency(g) == latency, "enabled Morph at zero Mix still requires latency");
    g.links.pop_back();
    check(RoutingExecutor::graphLatency(g) == 0, "disconnected Morph contributed latency");
    RoutingExecutor r;
    r.prepare(48000);
    check(bool(r.requestGraph(g)), "disconnected Morph required a reserve");

    // A disabled latency-bearing node doesn't depend on DONOR even when
    // validated alongside an enabled upstream Morph. The old structural
    // serial budget still rejects this topology regardless of the bypass.
    g.nodes.push_back({101, NodeType::spectralMorph});
    g.nodes.back().enabled = false;
    g.links.insert(g.links.end(), {{1, 101, 0}, {100, 101, 1}, {101, 13, 0}});
    check(!RoutingExecutor::validate(g) && RoutingExecutor::graphLatency(g) > RoutingExecutor::maximumLatencySamples,
          "bypass weakened the structural serial budget");
    g = morphGraph();
    g.nodes[2].enabled = false;
    check(RoutingExecutor::graphLatency(g) == 0, "disabled Morph reported latency");
    g.nodes[2].latencySamples = 1;
    check(!RoutingExecutor::validate(g), "authored latency accepted on a disabled node");
}

void morphTargets() {
    constexpr int latency = SpectralMorph::latencySamples;
    for (const double rate : {44100., 48000., 96000.}) {
        auto g = morphGraph();
        g.nodes[2].enabled = false;
        RoutingExecutor zero;
        zero.prepare(rate);
        check(bool(zero.requestGraph(g)), "disabled Morph requested a reserve");
        RoutingControls controls;
        controls.fxAutomation = true;
        auto& fx = controls.fxSettings[1];
        fx.enabled = true; fx.mix = 1.f;
        fx.spectralMorph.morph = 1.f;
        RoutingSources s;
        s.sidechainAvailable = true;
        s.sidechain = {-.2f, .1f};
        for (int i = 0; i < latency + 300; ++i) {
            s.lead = {i == 0 ? .3f : 0.f, i == 9 ? -.125f : 0.f};
            const auto out = zero.process(s, controls);
            check(out.left == s.lead.left && out.right == s.lead.right, "live on woke a prepared-disabled Morph");
        }
        check(zero.spectralSnapshots()[1].nodeId == 0, "disabled Morph published an FFT snapshot");

        g.nodes[2].enabled = true;
        RoutingExecutor reserved;
        reserved.prepare(rate, latency);
        g.links.push_back({1, 13, 0}); // Also test delay alignment at a merge.
        check(bool(reserved.requestGraph(g)), "enabled Morph rejected with the correct reserve");
        for (int i = 0; i < 2 * latency + 100; ++i) {
            // Build wet history first, then bypass without changing the plan.
            fx.enabled = i < latency;
            s.lead = {i == latency - 1 ? .3f : 0.f, i == latency + 11 ? -.125f : 0.f};
            const auto out = reserved.process(s, controls);
            if (i >= latency)
                check(out.left == (i == 2 * latency - 1 ? .3f : 0.f)
                    && out.right == (i == 2 * latency + 11 ? -.125f : 0.f),
                    "live off did not preserve exact aligned dry in a prepared-enabled plan");
        }
    }
}

void granularSleep() {
    Graph g{{{1, NodeType::lead}, {100, NodeType::granular}, {13, NodeType::output}},
            {{1, 100, 0}, {100, 13, 0}}};
    g.nodes[1].mix = 0;
    RoutingExecutor r;
    r.prepare(48000);
    check(bool(r.requestGraph(g)), "granular graph rejected");
    RoutingSources sources;
    sources.lead = {.2f, -.1f};
    RoutingControls c;
    c.fxAutomation = true;
    auto& fx = c.fxSettings[1];
    fx.mix = 0;
    for (int i = 0; i < 256; ++i) r.process(sources, c);
    check(r.grainSnapshot().nodes[1].grains.sample == 256, "enabled zero-Mix Granular did not run");
    fx.mix = 1;
    for (int i = 0; i < 4096; ++i) r.process(sources, c);
    const auto before = r.grainSnapshot().nodes[1].grains.sample;
    fx.enabled = false;
    for (int i = 0; i < 10000; ++i) r.process(sources, c);
    const auto sleeping = r.grainSnapshot().nodes[1].grains.sample;
    check(sleeping > before && sleeping < before + 10000, "Granular did not fade then sleep");
    for (int i = 0; i < 1024; ++i) {
        const auto out = r.process(sources, c);
        check(out.left == sources.lead.left && out.right == sources.lead.right, "settled Granular bypass was not dry");
    }
    check(r.grainSnapshot().nodes[1].grains.sample == sleeping, "sleeping Granular kept advancing");
    fx.enabled = true;
    r.process(sources, c);
    check(r.grainSnapshot().nodes[1].grains.sample == sleeping + 1, "Granular did not resume retained state");
}
#if JUCE_MODULE_AVAILABLE_juce_audio_processors
struct ActivationListener : juce::AudioProcessorListener {
    explicit ActivationListener(Processor& p) : processor(p) { processor.addListener(this); }
    ~ActivationListener() override {
        if (reader.joinable()) reader.join();
        processor.removeListener(this);
    }
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged(juce::AudioProcessor* owner, const ChangeDetails& details) override {
        if (!details.latencyChanged) return;
        ++requests;
        latencyAtRequest = owner->getLatencySamples();
        pendingAtRequest = processor.routingRestartPending();
        onMessageThread &= juce::MessageManager::getInstance()->isThisTheMessageThread();
        if (reader.joinable()) reader.join();
        std::promise<void> read;
        auto completed = read.get_future();
        reader = std::thread([this, read = std::move(read)]() mutable {
            processor.getRoutingGraph(); // Requires controlMutex on a different thread.
            read.set_value();
        });
        outsideLock &= completed.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
    }
    Processor& processor;
    std::thread reader;
    int requests = 0, latencyAtRequest = -1;
    bool pendingAtRequest = false, onMessageThread = true, outsideLock = true;
};

void parameter(Processor& processor, const char* id, float value) {
    auto* p = processor.parameters.getParameter(id);
    check(p != nullptr, "missing activation fixture parameter");
    p->setValueNotifyingHost(p->convertTo0to1(value));
}

void pumpActivationTimers() {
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 120.;
    do {
        juce::Thread::sleep(10);
        juce::Timer::callPendingTimersSynchronously();
    } while (juce::Time::getMillisecondCounterHiRes() < deadline);
}

enum class Edit { reset, add, remove };

void activationNotification(Edit edit, bool prepared, bool latencyChange) {
    auto processor = std::make_unique<Processor>();
    parameter(*processor, "advancedOn", 1);
    parameter(*processor, "doubleOn", latencyChange && edit != Edit::reset ? 1.f : 0.f);
    parameter(*processor, "formantOn", latencyChange && edit == Edit::reset ? 1.f : 0.f);
    for (size_t slot = 0; slot < 8; ++slot)
        parameter(*processor, voicePresentParameterId(slot),
                  edit == Edit::remove && slot == 0 ? 1.f : 0.f);
    auto graph = defaultGraph(false, true);
    graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(), [&](const RoutingLink& link) {
        return link.source >= 2 && link.source <= 9
            && !(edit == Edit::remove && link.source == 2);
    }), graph.links.end());
    juce::String error;
    check(processor->setRoutingGraph(graph, error), "activation fixture graph rejected");
    if (prepared) processor->prepareToPlay(48000, 137);
    check(!processor->routingRestartPending(), "activation fixture already pending");
    const int activeLatency = processor->getLatencySamples();
    if (prepared && latencyChange)
        check((activeLatency > 0) == (edit != Edit::add), "activation fixture latency mismatch");
    ActivationListener listener(*processor);
    if (edit == Edit::reset) processor->resetParameters();
    else if (edit == Edit::add) check(processor->addVoice(), "activation fixture could not add voice");
    else processor->removeVoice(0);
    const bool expectedPending = prepared && latencyChange;
    check(processor->routingRestartPending() == expectedPending, "edit did not make the expected pending transition");
    check(listener.requests == int(expectedPending), "edit must synchronously send exactly one latency notification iff pending");
    check(processor->getLatencySamples() == activeLatency, "edit changed active latency before host activation");
    if (expectedPending)
        check(listener.pendingAtRequest && listener.latencyAtRequest == activeLatency
            && listener.onMessageThread && listener.outsideLock,
            "latency request must expose pending state and old latency outside controlMutex on the message thread");
    pumpActivationTimers();
    check(listener.requests == int(expectedPending), "timer duplicated or belatedly supplied the edit's latency notification");
    if (expectedPending) {
        processor->releaseResources();
        processor->prepareToPlay(48000, 137);
        check(!processor->routingRestartPending(), "host activation did not consume pending edit");
        check((processor->getLatencySamples() > 0) == (edit == Edit::add), "host activation applied wrong latency");
    }
    processor->releaseResources();
}

void pitchEngineStateRecall() {
    auto source = std::make_unique<Processor>();
    check(source->getPitchEngineMode() == PitchEngineMode::spectral, "Fresh pitch engine default changed");
    parameter(*source, "formantOn", 1.f);
    source->setPitchEngineMode(PitchEngineMode::variableDelay);
    const auto textState = source->settingsText();
    juce::MemoryBlock state;
    source->getStateInformation(state);

    auto processor = std::make_unique<Processor>();
    processor->prepareToPlay(48000, 137);
    ActivationListener listener(*processor);
    processor->setStateInformation(state.getData(), int(state.getSize()));
    check(processor->getPitchEngineMode() == PitchEngineMode::variableDelay
        && processor->settings().pitchEngine == PitchEngineMode::variableDelay,
        "Pitch engine binary state or settings bridge failed");
    check(processor->routingRestartPending() && listener.requests == 1,
        "First latency-changing restore did not request activation");
    processor->setStateInformation(state.getData(), int(state.getSize()));
    check(listener.requests == 1, "Repeated pending restore requested redundant activation");
    processor->releaseResources();
    processor->prepareToPlay(48000, 137);
    const int latency = processor->getLatencySamples();
    const int requests = listener.requests;
    processor->setPitchEngineMode(PitchEngineMode::spectral);
    check(latency > 0 && processor->getLatencySamples() == latency && listener.requests == requests,
        "Live pitch engine selection changed latency");
    check(processor->pasteSettings(textState) && processor->getPitchEngineMode() == PitchEngineMode::variableDelay,
        "Pitch engine text state recall failed");
    auto legacy = juce::XmlDocument::parse(textState);
    check(bool(legacy), "Pitch engine fixture XML invalid");
    legacy->removeAttribute("pitchEngine");
    check(processor->pasteSettings(legacy->toString()) && processor->getPitchEngineMode() == PitchEngineMode::spectral,
        "Legacy state failed to select Spectral engine");
    processor->releaseResources();
}

void pocketLatency() {
    auto processor = std::make_unique<Processor>();
    Graph graph{{{1, NodeType::lead}, {100, NodeType::delay}, {101, NodeType::spectralMorph}, {13, NodeType::output}},
                {{1, 100, 0}, {100, 13, 0}}};
    graph.nodes[2].wetOwner = 100;
    juce::String error;
    check(processor->setRoutingGraph(graph, error), "wet Morph activation fixture rejected");
    processor->prepareToPlay(48000., 137);
    const int wet = processor->getLatencySamples();
    check(wet == SpectralMorph::latencySamples, "wet Morph did not contribute latency");
    const auto toggle = [&](const char* control, float value, int before, int after) {
        {
            ActivationListener listener(*processor);
            parameter(*processor, control, value);
            pumpActivationTimers();
            check(listener.requests == 1 && listener.pendingAtRequest && listener.latencyAtRequest == before,
                "wet Morph toggle didn't request automatic latency reactivation exactly once");
        }
        processor->releaseResources();
        processor->prepareToPlay(48000., 137);
        check(processor->getLatencySamples() == after && !processor->routingRestartPending(),
            "wet Morph reactivation applied wrong latency");
    };
    toggle("fx1On", 0.f, wet, 0);
    toggle("fx1On", 1.f, 0, wet);
    toggle("fx2On", 0.f, wet, 0);
    toggle("fx2On", 1.f, 0, wet);
    processor->releaseResources();
}

void multibandRecombinationLatency() {
    constexpr int latency = 512, blockSize = 137;
    for (int bandCount : {2, 3}) {
        auto processor = std::make_unique<Processor>();
        for (const auto* id : {"levelOn", "doubleOn", "formantOn", "bypass", "outputGain", masterGainMatchParameterId})
            parameter(*processor, id, 0.f);
        parameter(*processor, "leadOn", 1.f);
        parameter(*processor, "globalMix", 100.f);
        Graph graph{{{1, NodeType::lead}, {100, NodeType::crossover}, {13, NodeType::output}},
                    {{1, 100, 0}}};
        graph.nodes[1].bandCount = bandCount;
        graph.nodes[1].crossoverLinearPhase = true;
        for (int port = 0; port < bandCount; ++port) graph.links.push_back({100, 13, 0, port});
        juce::String error;
        check(processor->setRoutingGraph(graph, error), "Multiband recombination fixture rejected");
        processor->prepareToPlay(48000., blockSize);

        juce::AudioBuffer<float> audio(2, blockSize);
        juce::MidiBuffer midi;
        const auto impulse = [](int frame, int channel) {
            return frame == (channel == 0 ? 13 : 151) ? (channel == 0 ? .25f : -.125f) : 0.f;
        };
        const auto checkRender = [&](const char* message, int warmupBlocks) {
            check(processor->getLatencySamples() == latency && !processor->routingRestartPending(),
                  "Multiband did not keep its 512-sample host latency");
            // Silence settles the graph/Mix before measuring both sides of each impulse.
            for (int block = -warmupBlocks; block < 12; ++block) {
                const int start = block * blockSize;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < blockSize; ++i)
                        audio.setSample(c, i, impulse(start + i, c));
                processor->processBlock(audio, midi);
                if (block < 0) continue;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < blockSize; ++i)
                        check(std::abs(audio.getSample(c, i) - impulse(start + i - latency, c)) < 2.e-6f, message);
            }
        };
        checkRender("empty Multiband recombination did not match delayed dry", 8);
        parameter(*processor, "globalMix", 50.f);
        checkRender("Multiband output did not align with Global Mix dry", 80);
        parameter(*processor, "globalMix", 100.f);
        {
            ActivationListener listener(*processor);
            parameter(*processor, "fx1On", 0.f);
            pumpActivationTimers();
            check(listener.requests == 0, "Multiband bypass requested host reactivation");
        }
        checkRender("internally bypassed Multiband did not match delayed dry", 80);
        processor->releaseResources();
    }
}

void multibandPhaseActivation() {
    constexpr size_t slot = 1;
    constexpr int latency = 512, blockSize = 137;
    auto processor = std::make_unique<Processor>();
    parameter(*processor, "doubleOn", 0.f);
    parameter(*processor, "formantOn", 0.f);
    Graph graph{{{1, NodeType::lead}, {100, NodeType::crossover}, {13, NodeType::output}},
                {{1, 100, 0}, {100, 13, 0, 0}, {100, 13, 0, 1}}};
    graph.nodes[1].bandCount = 2;
    juce::String error;
    check(processor->setRoutingGraph(graph, error), "Multiband phase activation fixture rejected");
    processor->prepareToPlay(48000., blockSize);
    check(!processor->multibandLinearPhase(slot) && !processor->multibandLinearPhase(slot, true)
          && processor->getLatencySamples() == 0 && !processor->routingRestartPending(),
          "default Multiband was not zero latency");

    const auto checkReadout = [&](int expected, bool pending) {
        const auto readout = processor->getLatencyReadout();
        check(readout.pluginSamples == expected && readout.pending == pending
              && readout.nodeSamples(100, NodeType::crossover) == expected
              && readout.nodeSamples(13, NodeType::output) == 0
              && readout.nodeSamples(100, NodeType::spatialEq) < 0,
              "latency badges did not reflect the active graph and host compensation");
    };
    checkReadout(0, false);
    const auto toggle = [&](bool enabled, int before, int after) {
        {
            ActivationListener listener(*processor);
            check(processor->setMultibandLinearPhase(slot, enabled, error), "Multiband phase toggle rejected");
            check(processor->routingRestartPending() && processor->multibandLinearPhase(slot) == enabled
                  && processor->multibandLinearPhase(slot, true) != enabled,
                  "Multiband phase toggle did not defer the active mode change");
            checkReadout(before, true);
            pumpActivationTimers();
            check(listener.requests == 1 && listener.pendingAtRequest && listener.latencyAtRequest == before,
                  "Multiband phase toggle did not request host reactivation exactly once at the old latency");
        }
        processor->releaseResources();
        check(processor->getLatencySamples() == before, "Multiband phase toggle changed host latency before prepare");
        processor->prepareToPlay(48000., blockSize);
        check(!processor->routingRestartPending() && processor->multibandLinearPhase(slot, true) == enabled
              && processor->getLatencySamples() == after,
              "Multiband phase reactivation applied the wrong mode or latency");
        checkReadout(after, false);
    };
    toggle(true, 0, latency);
    juce::MemoryBlock saved;
    processor->getStateInformation(saved);
    toggle(false, latency, 0);
    processor->releaseResources();

    auto restored = std::make_unique<Processor>();
    restored->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    check(restored->multibandLinearPhase(slot), "saved Multiband graph did not restore linear phase");
    restored->prepareToPlay(96000., blockSize);
    check(restored->multibandLinearPhase(slot, true) && restored->getLatencySamples() == latency,
          "restored Multiband did not activate at 512 samples");
    const auto restoredReadout = restored->getLatencyReadout();
    check(restoredReadout.milliseconds(restoredReadout.pluginSamples) == "5.33 ms",
          "latency display did not follow the host sample rate");
    restored->releaseResources();
}

void checkFilterMotion(const FilterMotionSettings& actual, const FilterMotionSettings& expected) {
    const auto sameTrack = [](const auto& a, const auto& b) {
        return a.enabled == b.enabled && a.offset == b.offset && a.tracking == b.tracking;
    };
    const auto sameEnvelope = [](const auto& a, const auto& b) {
        return a.enabled == b.enabled && a.amount == b.amount && a.attack == b.attack
            && a.hold == b.hold && a.decay == b.decay && a.sustain == b.sustain && a.release == b.release;
    };
    check(actual.keytrack == expected.keytrack && actual.audioPitch == expected.audioPitch
          && actual.keytrackPerBand == expected.keytrackPerBand && actual.envelopePerBand == expected.envelopePerBand
          && actual.offset == expected.offset, "Filter Motion mode or offset did not match");
    check(sameTrack(actual.track, expected.track) && sameEnvelope(actual.envelope, expected.envelope),
          "Filter Motion global controls did not match");
    for (size_t band = 0; band < expected.bandTracks.size(); ++band)
        check(sameTrack(actual.bandTracks[band], expected.bandTracks[band])
              && sameEnvelope(actual.bandEnvelopes[band], expected.bandEnvelopes[band]),
              "Filter Motion band controls did not match");
}

void filterMotionStateRecall() {
    auto processor = std::make_unique<Processor>();
    Graph graph{{{1, NodeType::lead}, {100, NodeType::equalizer}, {101, NodeType::spatialEq}, {13, NodeType::output}},
                {{1, 100, 0}, {100, 101, 0}, {101, 13, 0}}};
    juce::String error;
    check(processor->setRoutingGraph(graph, error), "Filter Motion state fixture rejected");
    for (size_t slot : {1u, 2u})
        checkFilterMotion(processor->getFilterMotion(slot), {});

    const auto legacy = processor->settingsText();
    const auto xml = juce::parseXML(legacy);
    check(xml && !xml->getChildByName("FilterMotion"), "Default state should omit the Filter Motion section");

    FilterMotionSettings a;
    a.keytrack = a.audioPitch = a.keytrackPerBand = true;
    a.offset = 1.5f;
    a.track = {true, 4.f, 75.f}; // Dormant in per-band keytrack mode.
    a.bandTracks[0] = {true, -2.5f, 125.f};
    a.bandTracks[7] = {false, 10.f, 25.f};
    a.envelope = {true, -6.f, 7.5f, 10.25f, 21.5f, 40.f, 88.75f};
    a.bandEnvelopes[7] = {true, 12.f, 5.f, 6.f, 7.f, 80.f, 90.f}; // Dormant in global envelope mode.
    FilterMotionSettings b;
    b.keytrack = b.envelopePerBand = true;
    b.offset = -3.f;
    b.track = {true, 3.25f, 50.f};
    b.bandTracks[2] = {true, 8.f, 175.f};
    b.envelope = {false, -4.f, 11.f, 12.f, 13.f, 50.f, 99.f};
    b.bandEnvelopes[2] = {true, 8.f, 1.f, 2.f, 3.f, 75.f, 24.f};
    processor->setFilterMotion(1, a);
    processor->setFilterMotion(2, b);

    juce::MemoryBlock hostState;
    processor->getStateInformation(hostState);
    const auto preferences = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getNonexistentChildFile("vocalstack-filter-motion-test", ".settings");
    PresetManager presets(*processor, preferences);
    const auto preset = presets.captureText("Filter Motion round trip");
    const auto restoreLegacy = [&] {
        check(processor->pasteSettings(legacy), "Legacy patch without Filter Motion was rejected");
        checkFilterMotion(processor->getFilterMotion(1), {});
        checkFilterMotion(processor->getFilterMotion(2), {});
    };
    restoreLegacy();
    processor->setStateInformation(hostState.getData(), int(hostState.getSize()));
    checkFilterMotion(processor->getFilterMotion(1), a);
    checkFilterMotion(processor->getFilterMotion(2), b);
    restoreLegacy();
    const auto result = presets.loadText(preset);
    if (result.failed())
        throw std::runtime_error("Filter Motion preset recall failed: " + result.getErrorMessage().toStdString());
    checkFilterMotion(processor->getFilterMotion(1), a);
    checkFilterMotion(processor->getFilterMotion(2), b);
}

void filterMotionMidiResponse() {
    constexpr size_t slot = 1;
    constexpr int blockSize = 137;
    constexpr double sampleRate = 48000.;
    auto processor = std::make_unique<Processor>();
    for (const auto* id : {"levelOn", "doubleOn", "formantOn", "bypass", "outputGain", masterGainMatchParameterId})
        parameter(*processor, id, 0.f);
    parameter(*processor, "leadOn", 1.f);
    parameter(*processor, "globalMix", 100.f);
    Graph graph{{{1, NodeType::lead}, {100, NodeType::xpFilter}, {13, NodeType::output}},
                {{1, 100, 0}, {100, 13, 0}}};
    graph.nodes[1].utility[UtilityParameter::xpCutoff] = 440.f;
    juce::String error;
    check(processor->setRoutingGraph(graph, error), "Filter Motion audio fixture rejected");
    processor->prepareToPlay(sampleRate, blockSize);
    const int latency = processor->getLatencySamples();

    juce::AudioBuffer<float> audio(2, blockSize);
    juce::MidiBuffer midi;
    int frame = 0;
    const auto render = [&](int blocks = 1) {
        for (int block = 0; block < blocks; ++block) {
            for (int i = 0; i < blockSize; ++i, ++frame) {
                const float x = float(.1 * std::sin(juce::MathConstants<double>::twoPi * 800. * frame / sampleRate));
                audio.setSample(0, i, x);
                audio.setSample(1, i, x);
            }
            processor->processBlock(audio, midi);
            midi.clear();
            check(processor->getLatencySamples() == latency && !processor->routingRestartPending(),
                  "Filter Motion changed latency or requested reactivation");
        }
        return processor->getFilterMotionOffsets(slot)[0];
    };
    midi.addEvent(juce::MidiMessage::noteOn(1, 93, 1.f), 0);
    midi.addEvent(juce::MidiMessage::noteOff(1, 93), 1);
    check(render(20) == 0.f, "MIDI moved the default XP Filter cutoff");
    const float baseline = audio.getRMSLevel(0, 0, blockSize);
    processor->reset();

    FilterMotionSettings motion;
    motion.keytrack = motion.track.enabled = motion.envelope.enabled = true;
    motion.envelope.amount = 6.f;
    motion.envelope.attack = motion.envelope.hold = motion.envelope.decay = 0.f;
    motion.envelope.sustain = 100.f;
    motion.envelope.release = 20.f;
    processor->setFilterMotion(slot, motion);
    check(std::abs(render()) < .001f, "Enabling Filter Motion without a note moved the cutoff");

    // A4 is the 440 Hz reference. A5 contributes +12 st, plus +6 st from the envelope.
    // With only five post-event samples, cutoff smoothing has barely started.
    constexpr int lateEvent = blockSize - 5;
    midi.addEvent(juce::MidiMessage::noteOn(1, 81, 1.f), lateEvent);
    const float lateAttack = render();
    check(lateAttack > .4f && lateAttack < .9f, "Late MIDI note-on did not start at its sample offset");
    check(std::abs(render(14) - 18.f) < .02f, "Held A5 did not settle to tracking plus envelope");
    const float tracked = audio.getRMSLevel(0, 0, blockSize);
    check(std::isfinite(baseline) && std::isfinite(tracked) && baseline > .005f && tracked > 1.8f * baseline,
          "Tracked XP cutoff did not pass more of the 800 Hz test tone");

    midi.addEvent(juce::MidiMessage::noteOn(2, 93, 1.f), 0);
    check(std::abs(render(14) - 30.f) < .02f, "Newest held MIDI note did not take priority");
    midi.addEvent(juce::MidiMessage::noteOn(2, 93, juce::uint8(0)), 0);
    check(std::abs(render(14) - 18.f) < .02f, "Velocity-zero note-off did not fall back to the held note");

    midi.addEvent(juce::MidiMessage::noteOff(1, 81), lateEvent);
    check(std::abs(render() - 18.f) < .03f, "Late note-off started envelope release too early");
    const float releasing = render(4);
    check(releasing > 13.f && releasing < 17.5f, "Envelope did not release gradually after the final note-off");
    check(std::abs(render(20) - 12.f) < .02f, "Release did not clear the envelope and retain the last tracked note");
    processor->releaseResources();
}

void hostActivationNotifications() {
    int failures = 0;
    for (auto edit : {Edit::reset, Edit::add, Edit::remove}) {
        const auto* name = edit == Edit::reset ? "resetParameters" : edit == Edit::add ? "addVoice" : "removeVoice";
        for (int scenario = 0; scenario < 3; ++scenario) {
            try {
                activationNotification(edit, scenario != 2, scenario != 1);
            } catch (const std::exception& e) {
                ++failures;
                std::cerr << name << " scenario " << scenario << ": " << e.what() << '\n';
            }
        }
    }
    check(failures == 0, "host activation notification regressions failed");
}
#endif
} // namespace

int main() {
#if JUCE_MODULE_AVAILABLE_juce_audio_processors
    juce::ScopedJuceInitialiser_GUI juce;
#endif
    try {
        graphContract();
        morphTargets();
        granularSleep();
#if JUCE_MODULE_AVAILABLE_juce_audio_processors
        hostActivationNotifications();
        pitchEngineStateRecall();
        pocketLatency();
        multibandRecombinationLatency();
        multibandPhaseActivation();
        filterMotionMidiResponse();
        filterMotionStateRecall();
        std::cout << "Host activation notification tests passed\n";
#endif
        std::cout << "Routing activation tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
