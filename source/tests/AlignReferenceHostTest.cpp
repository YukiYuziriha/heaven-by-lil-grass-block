#include "PluginProcessor.h"

#include <iostream>

namespace {
class PlayHead final : public juce::AudioPlayHead
{
public:
    juce::Optional<PositionInfo> getPosition() const override { return position; }
    PositionInfo position;
};

constexpr int blockSize = 480;
constexpr double rate = 48000.0;

void process(vocalstack::Processor& processor, PlayHead& playHead, int64_t start, double beat, double bpm,
             bool playing, double phaseOffset = 0.0)
{
    playHead.position.setTimeInSamples(start);
    playHead.position.setPpqPosition(beat);
    playHead.position.setBpm(bpm);
    playHead.position.setIsPlaying(playing);
    juce::AudioBuffer<float> audio(std::max(processor.getTotalNumInputChannels(), processor.getTotalNumOutputChannels()), blockSize);
    audio.clear();
    for (int channel = 0; channel < processor.getMainBusNumInputChannels(); ++channel)
        for (int sample = 0; sample < blockSize; ++sample)
        {
            const auto time = double(start + sample) / rate;
            const auto amplitude = .2 + .12 * std::sin(time * 10.0 + phaseOffset);
            audio.setSample(channel, sample, float(amplitude * std::sin(time * 1400.0)));
        }
    juce::MidiBuffer midi;
    processor.processBlock(audio, midi);
}

bool checkShared(const juce::File& storage)
{
    using namespace heaven::align;
    using vocalstack::AlignReferenceController;
    auto a = std::make_unique<Session>();
    auto b = std::make_unique<Session>();
    a->prepare(rate, blockSize);
    b->prepare(rate, blockSize);
    std::vector<float> signal(size_t(rate), 0.1f), silence(signal.size());
    a->restoreProject({}, signal, silence, 0, unsigned(rate));
    b->restoreProject({}, signal, silence, 0, unsigned(rate));
    a->waitIdle();
    b->waitIdle();
    AlignReferenceController receiver(*b, [] {}, storage);
    auto target = receiver.callbacks();
    std::string group;
    {
        AlignReferenceController owner(*a, [] {}, storage);
        auto source = owner.callbacks();
        if (!source.setReference()) return false;
        source.setShared(true);
        group = source.snapshot().group;
        if (group.empty() || !target.join(group)) return false;
        auto snapshot = target.snapshot();
        if (snapshot.lanes.size() != 10 || snapshot.lanes.back().editable) return false;
        const auto& peer = snapshot.lanes.back();
        if (peer.clips.size() != 1 || target.erase(peer.id, 0.0, 1.0)) return false;
        target.selectReferenceLane(peer.id);
        b->waitIdle();
        if (!b->hasReferenceGuide() || !b->readyTake()) return false;
        if (!target.transfer(peer.id, peer.clips.front().id, "shared", 0.0, true)) return false;
        target.setShared(true);
        b->waitIdle();
        if (!b->readyTake() || target.snapshot().lanes[8].clips.size() != 1) return false;
    }
    receiver.tick();
    if (target.snapshot().lanes.size() != 9 || target.snapshot().lanes[8].clips.size() != 1) return false;
    return true;
}

bool checkAraModeBanks()
{
    using namespace heaven::align;
    Session session;
    session.prepare(rate, blockSize);
    std::vector<float> signal(size_t(rate), 0.1f), silence(signal.size());
    session.restoreProject({}, signal, silence, 0, unsigned(rate));
    session.waitIdle();
    vocalstack::AlignReferenceController controller(session, [] {});
    auto cb = controller.callbacks();
    if (!cb.setReference()) return false;
    const auto oldId = cb.snapshot().lanes.front().clips.front().id;
    controller.setHostMode(true);
    if (!cb.snapshot().lanes.front().clips.empty()) return false;
    TempoMap tempo;
    tempo.observe({0, 0, 120});
    tempo.observe({2, 1, 60});
    controller.setHostTempo(tempo);
    auto pcm = std::make_shared<std::vector<float>>(size_t(rate * 2), 0.2f);
    ReferenceClip guide{"ara-guide-1-v1", .5, 1.5, 0, 1.5, unsigned(rate), pcm};
    ReferenceClip dub{"ara-dub-2-v1", .5, 1.5, 0, 1.5, unsigned(rate), pcm};
    controller.importHostRegions({guide}, true, "Lead");
    cb.selectReferenceLane("voice2");
    controller.importHostRegions({dub}, false, "Double");
    auto state = cb.snapshot();
    if (state.lanes[1].clips.size() != 1 || !state.lanes[0].reference || state.lanes[0].name.find("Lead") == std::string::npos) return false;
    const auto& bound = state.lanes[1].clips.front();
    if (std::abs(bound.beat - 1) > 1e-8 || std::abs(bound.beats - 2) > 1e-8 || bound.sourceWarp.size() != 1) return false;
    if (cb.transfer("voice2", bound.id, "voice3", bound.beat, false) || cb.erase("voice2", 1, 3)) return false;
    const auto detail = "detail/voice2/" + bound.id;
    if (!cb.split(detail, .5) || !cb.snapshot().lanes[1].clips.front().container) return false;
    auto moved = dub;
    moved.id = "ara-dub-2-v2";
    moved.beat = 1;
    controller.importHostRegions({moved}, false, "Double");
    if (cb.snapshot().lanes[1].clips.size() != 1 || cb.snapshot().lanes[1].clips.front().id != moved.id) return false;
    auto second = dub, third = dub;
    second.id = "ara-dub-3-v1"; third.id = "ara-dub-4-v1";
    cb.selectReferenceLane("voice3");
    bool imported = false;
    controller.importHostGroups({{"Double 2", {second}}, {"Double 3", {third}}}, false, &imported);
    state = cb.snapshot();
    if (!imported || state.lanes[2].clips.size() != 1 || state.lanes[3].clips.size() != 1
        || state.lanes[2].clips.front().id != second.id || state.lanes[3].clips.front().id != third.id) return false;
    controller.setHostMode(false);
    if (cb.snapshot().lanes.front().clips.front().id != oldId || !cb.snapshot().lanes[1].clips.empty()) return false;
    const auto saved = controller.save();
    vocalstack::AlignReferenceController reopened(session, [] {});
    reopened.restore(saved);
    auto recalled = reopened.callbacks();
    if (recalled.snapshot().lanes.front().clips.front().id != oldId) return false;
    reopened.setHostMode(true);
    state = recalled.snapshot();
    // ARA has eight voice lanes and no Manual-mode Shared lane.
    return state.lanes.size() == 8 && state.lanes[0].reference && state.lanes[1].clips.size() == 1
        && state.lanes[1].clips.front().id == moved.id && state.lanes[0].name.find("Lead") != std::string::npos;
}

bool checkImport(const juce::File& storage)
{
    heaven::align::Session session;
    session.prepare(rate, blockSize);
    vocalstack::AlignReferenceController controller(session, [] {}, storage);
    const auto file = storage.getChildFile("import-test.wav");
    storage.createDirectory();
    {
        juce::WavAudioFormat format;
        std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
        if (!stream) return false;
        std::unique_ptr<juce::AudioFormatWriter> writer(format.createWriterFor(stream.get(), rate, 2, 16, {}, 0));
        if (!writer) return false;
        stream.release();
        juce::AudioBuffer<float> data(2, int(rate));
        for (int i = 0; i < data.getNumSamples(); ++i) { data.setSample(0, i, 0.25f); data.setSample(1, i, -0.5f); }
        if (!writer->writeFromAudioSampleBuffer(data, 0, data.getNumSamples())) return false;
    }
    auto cb = controller.callbacks();
    cb.importFiles("local", 2.0, {file.getFullPathName()}, [](juce::String) {});
    for (int tries = 0; tries < 200; ++tries) {
        auto state = cb.snapshot();
        if (!state.lanes.front().clips.empty()) {
            const auto& clip = state.lanes.front().clips.front();
            file.deleteFile();
            const auto encoded = heaven::align::ReferenceStore::encodeLane({clip});
            heaven::align::ReferenceLane restored;
            const bool roundTrip = heaven::align::ReferenceStore::decodeLane(encoded, restored) && restored.size() == 1
                && restored[0].rightSamples && std::abs(restored[0].rightSamples->at(100) + .5f) < .001f;
            heaven::align::ReferenceClip container;
            container.id = "container"; container.beat = 2; container.beats = clip.beats; container.container = true;
            container.fadeIn = 0.2; container.curveIn = 0.5;
            auto event = clip; event.beat = 0; container.events.push_back(event);
            heaven::align::ReferenceLane restoredContainer;
            const bool nested = heaven::align::ReferenceStore::decodeLane(
                heaven::align::ReferenceStore::encodeLane({container}), restoredContainer)
                && restoredContainer.size() == 1 && restoredContainer[0].events.size() == 1
                && restoredContainer[0].events[0].rightSamples
                && std::abs(restoredContainer[0].fadeIn - 0.2) < 1e-8;
            if (!cb.transfer("local", clip.id, "voice2", clip.beat, true)) return false;
            const auto imported = cb.snapshot().lanes[1].clips.front();
            cb.alignClip("voice2", imported.id, [](juce::String) {});
            bool switched = false;
            for (int attempt = 0; attempt < 400; ++attempt) {
                const auto aligned = cb.snapshot().lanes[1].clips.front();
                if (aligned.aligned) {
                    if (!aligned.useAligned || aligned.samples != imported.samples || aligned.rightSamples != imported.rightSamples
                        || !aligned.aligned->rightSamples || !cb.useAligned("voice2", imported.id, false)) return false;
                    heaven::align::ReferenceLane restoredVoice;
                    if (!heaven::align::ReferenceStore::decodeLane(
                            controller.save().getChildWithName("Voice2"), restoredVoice)) return false;
                    switched = restoredVoice.size() == 1 && restoredVoice[0].aligned
                        && restoredVoice[0].aligned->rightSamples && !restoredVoice[0].useAligned;
                    break;
                }
                juce::Thread::sleep(10);
            }
            return switched && nested && roundTrip && clip.rightSamples && std::abs(clip.rightSamples->at(100) + .5f) < .001f && std::abs(clip.beat - 2.0) < 1e-8 && std::abs(clip.beats - 2.0) < 1e-6
                && clip.samples->size() == size_t(rate) && std::abs(clip.samples->at(100) - .25f) < .001f;
        }
        juce::Thread::sleep(10);
    }
    file.deleteFile();
    return false;
}

bool checkLaneAlignment(const juce::File& storage)
{
    using namespace heaven::align;
    using vocalstack::AlignReferenceController;
    constexpr unsigned renderRate = 8000;
    auto left = std::make_shared<std::vector<float>>(renderRate / 4);
    auto right = std::make_shared<std::vector<float>>(left->size());
    for (size_t i = 0; i < left->size(); ++i) {
        (*left)[i] = .25f * std::sin(i * .15f);
        (*right)[i] = -(*left)[i];
    }
    const auto clip = [&](const std::string& id, double beat) {
        return ReferenceClip{id, beat, .5, 0, .25, renderRate, left, {}, right};
    };
    auto first = clip("event", 0);
    ReferenceClip container;
    container.id = "container";
    container.beats = 1.0;
    container.container = true;
    container.events = {first};

    Session session;
    AlignReferenceController controller(session, [] {}, storage);
    controller.observeTransport(0, 120, 0, renderRate, false);
    juce::ValueTree project("AlignReference");
    project.addChild(ReferenceStore::encodeLane({clip("ref1", 0), clip("ref2", 4)}, "Voice3"), -1, nullptr);
    project.addChild(ReferenceStore::encodeLane({container, clip("aligned", 4), clip("unmatched", 8)}, "Voice2"), -1, nullptr);
    controller.restore(project);
    auto cb = controller.callbacks();
    if (!cb.setVoiceReference("voice3") || !cb.snapshot().lanes[2].reference) return false;
    const auto wait = [&] {
        auto lane = cb.snapshot().lanes[1];
        for (int attempt = 0; lane.aligning && attempt < 400; ++attempt) {
            juce::Thread::sleep(5);
            lane = cb.snapshot().lanes[1];
        }
        return lane;
    };
    cb.alignLane("voice2", {});
    auto lane = wait();
    if (lane.aligning || !lane.useAligned || !lane.alignmentMessage.contains("1 skipped")
        || lane.clips.size() != 3 || lane.clips[2].aligned || !lane.clips[1].aligned
        || !lane.clips[0].events.front().useAligned || !lane.clips[0].events.front().aligned) return false;
    const auto prior = lane.clips[1].aligned;
    for (size_t i = 0; i < prior->samples->size(); ++i)
        if (std::abs((*prior->samples)[i] + (*prior->rightSamples)[i]) > 1e-5f) return false;

    if (!cb.setVoiceReference("voice4")) return false;
    cb.alignLane("voice2", {});
    if (wait().clips[1].aligned != prior || !cb.setVoiceReference("voice3")) return false;
    if (!cb.useLaneAligned("voice2", false) || !cb.useAligned("detail/voice2/container", "event", true)) return false;
    const auto saved = controller.save();
    controller.restore(saved);
    auto restored = cb.snapshot();
    return restored.lanes[2].reference && !restored.lanes[1].useAligned
        && restored.lanes[1].clips[0].events.front().useAligned
        && restored.lanes[1].clips[0].events.front().rightSamples
        && !restored.lanes[1].clips[1].useAligned && restored.lanes[1].clips[1].aligned;
}
bool checkAddTune()
{
    using namespace vocalstack;
    using namespace heaven::align;
    constexpr unsigned sampleRate = 48000;
    std::atomic<bool> cancel{false};
    AlignTuneSnapshot neutral;
    neutral.settings[CreativeParameter::tuneAmount] = 0.f;
    neutral.mix = .5f;
    std::vector<float> left(2048), right(2048);
    left[7] = .25f; right[2038] = .4f;
    const auto originalLeft = left, originalRight = right;
    if (!renderAlignTune(left, right, sampleRate, neutral, cancel) || left != originalLeft || right != originalRight)
        return false;
    cancel.store(true);
    if (renderAlignTune(left, right, sampleRate, neutral, cancel)) return false;

    auto processor = std::make_unique<Processor>();
    auto processorView = processor->referenceViewCallbacks();
    if (processorView.snapshot().tuneAvailable) return false;
    Graph graph;
    graph.nodes = {{1, NodeType::lead}, {107, NodeType::tune}, {100, NodeType::tune}, {13, NodeType::output}};
    graph.links = {{1, 107, 0}, {107, 13, 0}};
    juce::String error;
    if (!processor->setRoutingGraph(graph, error) || !processorView.snapshot().tuneAvailable) return false;
    const auto set = [&](const char* id, float value) {
        auto* parameter = processor->parameters.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    const auto older = size_t(routingFxSlot(107));
    set(fxParameterId(older, size_t(0)), 0.f);
    if (processorView.snapshot().tuneAvailable) return false;
    set(fxParameterId(older, size_t(0)), 1.f);
    set(fxParameterId(older, size_t(1)), 0.f);
    if (processorView.snapshot().tuneAvailable) return false;
    set(fxParameterId(older, size_t(1)), 100.f);
    if (!processorView.snapshot().tuneAvailable) return false;

    graph.nodes.insert(graph.nodes.begin() + 1, {102, NodeType::equalizer});
    graph.links = {{102, 107, 0}, {107, 13, 0}, {1, 100, 0}, {100, 13, 0}};
    if (!processor->setRoutingGraph(graph, error) || !processorView.snapshot().tuneAvailable) return false;
    set(fxParameterId(size_t(routingFxSlot(100)), size_t(0)), 0.f);
    if (processorView.snapshot().tuneAvailable) return false;
    graph.links.push_back({1, 102, 0});
    if (!processor->setRoutingGraph(graph, error) || !processorView.snapshot().tuneAvailable) return false;

    RoutingNode owner{102, NodeType::equalizer}, insert{107, NodeType::tune};
    RoutingNode wetIn{201, NodeType::wetInput}, wetOut{202, NodeType::wetOutput};
    insert.wetOwner = wetIn.wetOwner = wetOut.wetOwner = owner.id;
    graph.nodes = {{1, NodeType::lead}, owner, insert, wetIn, wetOut, {13, NodeType::output}};
    graph.links = {{201, 107, 0}, {107, 202, 0}, {102, 13, 0}};
    if (!processor->setRoutingGraph(graph, error) || processorView.snapshot().tuneAvailable) return false;
    graph.links.push_back({1, 102, 0});
    if (!processor->setRoutingGraph(graph, error) || !processorView.snapshot().tuneAvailable) return false;
    graph.links.erase(graph.links.begin());
    if (!processor->setRoutingGraph(graph, error) || processorView.snapshot().tuneAvailable) return false;

    constexpr unsigned clipRate = 8000;
    auto audio = std::make_shared<std::vector<float>>(clipRate / 2);
    for (size_t i = 0; i < audio->size(); ++i)
        (*audio)[i] = .2f * std::sin(i * .164f) * std::sin(i * .00078f);
    const ReferenceClip guide{"guide", 0, 1, 0, .5, clipRate, audio};
    auto target = guide;
    target.id = "target";
    juce::ValueTree snapshot("AlignReference");
    snapshot.addChild(ReferenceStore::encodeLane({target}, "Voice2"), -1, nullptr);
    AlignTuneSnapshot pitch;
    pitch.settings[CreativeParameter::tuneTranspose] = 3.f;
    bool available = true;
    Session session;
    AlignReferenceController controller(session, [] {}, {}, {}, [&]() -> std::optional<AlignTuneSnapshot> {
        return available ? std::optional{pitch} : std::nullopt;
    });
    controller.observeTransport(0, 120, 0, clipRate, false);
    controller.restore(snapshot);
    auto view = controller.callbacks();
    if (!view.snapshot().tuneAvailable) return false;
    const auto wait = [&] {
        auto state = view.snapshot();
        for (int attempt = 0; state.lanes[1].aligning && attempt < 400; ++attempt) {
            juce::Thread::sleep(5);
            state = view.snapshot();
        }
        return state;
    };
    view.tuneClip("voice2", target.id, {});
    auto state = wait();
    auto first = state.lanes[1].clips.front();
    if (state.lanes[1].aligning || !first.useAligned || !first.aligned || !first.aligned->tunedForAlignment
        || !first.aligned->tuneOnly || hasTimingAlignment(first) || *first.samples != *audio
        || !state.lanes.front().clips.empty()) return false;
    if (!view.useAligned("voice2", target.id, false)) return false;
    std::array<ReferenceLane, 8> playback;
    uint64_t playbackRevision = 0;
    if (!controller.copyVoiceLanes(playbackRevision, playback) || playback[1].size() != 1
        || playback[1].front().useAligned) return false;
    const auto clock = [](double beat) { return beat / 2.0; };
    if (renderReferenceStereo(playback[1], 0, 1, clipRate, clock)
        != renderReferenceStereo({target}, 0, 1, clipRate, clock)) return false;
    auto withGuide = controller.save();
    withGuide.removeChild(withGuide.getChildWithName("Local"), nullptr);
    withGuide.addChild(ReferenceStore::encodeLane({guide}, "Local"), -1, nullptr);
    controller.restore(withGuide);
    if (view.snapshot().lanes[1].clips.front().useAligned) return false;
    view.alignLane("voice2", {});
    state = wait();
    auto aligned = state.lanes[1].clips.front().aligned;
    if (!aligned || !aligned->tunedForAlignment || aligned->tuneOnly
        || *state.lanes.front().clips.front().samples != *audio) return false;
    view.tuneLane("voice2", {});
    const auto processed = wait().lanes[1].clips.front().aligned;
    if (!processed || processed->tuneOnly || processed->sourceWarp != aligned->sourceWarp
        || processed->backingWarp != aligned->backingWarp || processed->sampleRate != aligned->sampleRate
        || *processed->samples == *aligned->samples) return false;
    controller.restore(controller.save());
    state = view.snapshot();
    if (!hasTunedAlignment(state.lanes[1].clips.front()) || !hasTimingAlignment(state.lanes[1].clips.front())) return false;
    available = false;
    if (view.snapshot().tuneAvailable) return false;
    const auto saved = state.lanes[1].clips.front().aligned;
    view.tuneClip("voice2", target.id, {});
    if (wait().lanes[1].clips.front().aligned != saved) return false;

    available = true;
    ReferenceClip compound;
    compound.id = "compound";
    compound.beats = 2;
    compound.container = true;
    auto other = target;
    other.id = "other";
    other.beat = 1;
    compound.events = {target, other};
    juce::ValueTree detailProject("AlignReference");
    detailProject.addChild(ReferenceStore::encodeLane({compound}, "Voice2"), -1, nullptr);
    controller.restore(detailProject);
    const auto tuneEvent = [&] {
        view.tuneClip("detail/voice2/compound", target.id, {});
        const auto lane = wait().lanes[1];
        const auto version = playbackVersions(lane.clips.front());
        const auto laneVersion = playbackVersions(lane.clips);
        return !lane.aligning && version.original && version.processed && laneVersion.original && laneVersion.processed;
    };
    if (!tuneEvent() || !view.useAligned("voice2", compound.id, false) || !tuneEvent()
        || !view.useLaneAligned("voice2", false)) return false;
    state = view.snapshot();
    if (playbackVersions(state.lanes[1].clips).processed || !hasTunedAlignment(state.lanes[1].clips.front())) return false;
    return controller.copyVoiceLanes(playbackRevision, playback)
        && renderReferenceStereo(playback[1], 0, 2, clipRate, clock)
            == renderReferenceStereo({compound}, 0, 2, clipRate, clock);
}

bool checkRecordedSources()
{
    using namespace vocalstack;
    constexpr double beatStep = 2.0 / rate;
    constexpr float lead = .125f, voice = .2f;
    AlignPlayback playback;
    for (size_t slot = 0; slot < 5; ++slot) {
        playback.lanes[slot].assigned = true;
        playback.lanes[slot].clips.push_back({0., 1., std::vector<float>(24000, slot == 3 ? 0.f : voice),
            std::vector<float>(24000, slot == 3 ? voice : -voice)});
    }
    Settings settings;
    settings.doubleOn = settings.levelOn = false;
    settings.realVoices = 0x1f;
    for (size_t slot = 0; slot < 5; ++slot) settings.realVoiceSettings[slot].enabled = true;
    auto graph = defaultGraph(false);
    std::erase_if(graph.links, [](const auto& link) { return link.source == 5 || link.source == 6; });
    graph.links.push_back({5, 16, 0});
    graph.links.push_back({6, 17, 0});
    for (const bool reserveLatency : {false, true}) {
        auto engine = std::make_unique<VocalEngine>();
        engine->prepare(rate, 2, 2, settings, 0, reserveLatency);
        if (!engine->requestGraph(graph, 0xff, 0x18)) return false;
        constexpr int count = 137;
        std::array<float, count> input, left{}, right{}, out2L{}, out2R{}, out3L{}, out3R{};
        input.fill(lead);
        const float* in[]{input.data(), input.data()};
        float* out[]{left.data(), right.data()};
        engine->setAuxiliaryOutputs(out2L.data(), out2R.data(), out3L.data(), out3R.data());
        for (int block = 0; block < 16; ++block) {
            engine->setAlignPlayback(&playback, .15 + block * count * beatStep, beatStep);
            engine->process(in, out, count, settings);
        }
        const auto close = [](float a, float b) { return std::abs(a - b) < 1.e-6f; };
        const float mainVoices = 3.f * voice * std::sqrt(2.f / 3.f);
        if (!close(left.back(), lead + mainVoices) || !close(right.back(), lead - mainVoices)
            || !close(out2L.back(), 0.f) || !close(out2R.back(), voice)
            || !close(out3L.back(), voice) || !close(out3R.back(), -voice)) return false;
        engine->setAlignPlayback(&playback, 2., beatStep, true);
        engine->process(in, out, count, settings);
        if (!close(left.back(), lead) || !close(right.back(), lead)
            || out2L.back() != 0.f || out2R.back() != 0.f || out3L.back() != 0.f || out3R.back() != 0.f)
            return false;
    }
    return true;
}

bool checkStoppedPlayhead(vocalstack::Processor& processor)
{
    PlayHead stopped;
    processor.setPlayHead(&stopped);
    stopped.position.setPpqPosition(12.375);
    juce::AudioBuffer<float> silent(2, 0);
    juce::MidiBuffer midi;
    processor.processBlock(silent, midi);
    processor.setPlayHead(nullptr);
    return processor.referenceViewCallbacks().snapshot().playheadBeat == 12.375;
}

bool checkViewportRecall()
{
    using namespace vocalstack;
    auto processor = std::make_unique<Processor>();
    auto callbacks = processor->referenceViewCallbacks();
    const auto initial = callbacks.snapshot();
    if (initial.viewport != ReferenceViewport{}) return false;
    juce::MemoryBlock defaultState;
    processor->getStateInformation(defaultState);

    const ReferenceViewport viewport{4.125, 10.25, 117};
    callbacks.saveViewport(viewport, initial.viewportRestoreRevision);
    if (processor->referenceViewCallbacks().snapshot().viewport != viewport) return false;
    juce::MemoryBlock zoomedState;
    processor->getStateInformation(zoomedState);

    auto reopened = std::make_unique<Processor>();
    auto reopenedCallbacks = reopened->referenceViewCallbacks();
    reopened->setStateInformation(zoomedState.getData(), int(zoomedState.getSize()));
    const auto recalled = reopenedCallbacks.snapshot();
    if (recalled.viewport != viewport) return false;

    reopened->setStateInformation(defaultState.getData(), int(defaultState.getSize()));
    reopenedCallbacks.saveViewport(viewport, recalled.viewportRestoreRevision);
    return reopenedCallbacks.snapshot().viewport == ReferenceViewport{};
}

bool checkSourceSettings()
{
    using namespace vocalstack;
    auto owner = std::make_unique<Processor>();
    auto& processor = *owner;
    const auto set = [&](const char* id, float value) {
        auto* parameter = processor.parameters.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    constexpr size_t slot = 4;
    set(voiceParameterId(slot, size_t(1)), -3);
    set(voiceRealParameterId(slot, 0), 0);
    processor.activateRecordedVoice(slot);
    const auto initial = processor.settings();
    const auto& real = initial.realVoiceSettings[slot];
    if (!processor.isVoiceReal(slot) || initial.voiceSettings[slot].present || !real.enabled
        || real.gainDb != 0.f || real.pan != 0.f || real.pitchSemitones != 0.f
        || real.formantSemitones != 0.f || real.detuneCents != 0.f || real.delayMs != 0.f) return false;
    set(voiceRealParameterId(slot, 8), 3);
    processor.setVoiceReal(slot, false);
    if (processor.isVoiceReal(slot) || std::abs(processor.settings().voiceSettings[slot].gainDb + 3.f) > 1.e-4f)
        return false;
    processor.setVoiceReal(slot, true);
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    auto reopened = std::make_unique<Processor>();
    reopened->setStateInformation(state.getData(), int(state.getSize()));
    return reopened->isVoiceReal(slot)
        && std::abs(reopened->settings().realVoiceSettings[slot].pitchSemitones - 3.f) < 1.e-4f;
}

bool checkStoppedAudition()
{
    using namespace heaven::align;
    auto owner = std::make_unique<vocalstack::Processor>();
    auto& processor = *owner;
    auto left = std::make_shared<std::vector<float>>(size_t(rate / 4), .25f);
    auto right = std::make_shared<std::vector<float>>(left->size(), -.5f);
    ReferenceClip clip{"audition", 1., .5, 0., .25, unsigned(rate), left, {}, right};
    clip.fadeIn = clip.fadeOut = 0.0;
    juce::ValueTree reference("AlignReference");
    reference.addChild(ReferenceStore::encodeLane({clip}, "Voice3"), -1, nullptr);
    juce::ValueTree project("VocalStack");
    project.addChild(reference, -1, nullptr);
    juce::MemoryBlock state;
    juce::AudioProcessor::copyXmlToBinary(*project.createXml(), state);
    processor.setStateInformation(state.getData(), int(state.getSize()));
    processor.prepareToPlay(rate, blockSize);
    auto callbacks = processor.referenceViewCallbacks();
    PlayHead clock;
    processor.setPlayHead(&clock);
    clock.position.setIsPlaying(false);
    juce::AudioBuffer<float> audio(processor.getTotalNumOutputChannels(), blockSize);
    juce::MidiBuffer midi;
    if (callbacks.monitorEnabled()) return false;
    callbacks.audition(2, 1.125, 1.135);
    if (callbacks.auditionActive()) return false;
    callbacks.setMonitor(true);
    callbacks.audition(2, 1.125, 1.135);
    for (int attempt = 0; callbacks.auditionActive() && attempt < 160; ++attempt) {
        juce::Timer::callPendingTimersSynchronously();
        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            std::fill_n(audio.getWritePointer(channel), blockSize, .75f);
        processor.processBlock(audio, midi);
        if (callbacks.auditionActive()) juce::Thread::sleep(5);
    }
    if (callbacks.auditionActive() || std::abs(audio.getSample(0, 100) - .25f) > .001f
        || std::abs(audio.getSample(1, 100) + .5f) > .001f
        || audio.getSample(0, 350) != 0.f || audio.getSample(1, 350) != 0.f) return false;
    for (int channel = 2; channel < audio.getNumChannels(); ++channel)
        if (audio.getMagnitude(channel, 0, blockSize) != 0.f) return false;
    callbacks.audition(2, 1., 1.5);
    callbacks.stopAudition();
    if (callbacks.auditionActive()) return false;
    callbacks.audition(2, 1., 1.5);
    processor.processBlockBypassed(audio, midi);
    if (callbacks.auditionActive()) return false;
    callbacks.audition(2, 1., 1.5);
    clock.position.setIsPlaying(true);
    processor.processBlock(audio, midi);
    processor.setPlayHead(nullptr);
    return !callbacks.auditionActive();
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceScope;
    std::cerr << "Checking ARA/manual lane banks and host-owned bounds\n";
    if (!checkAraModeBanks()) return 25;
    std::cerr << "Checking arranger viewport recall\n";
    if (!checkViewportRecall()) return 24;
    std::cerr << "Checking recorded sources\n";
    if (!checkRecordedSources()) return 20;
    std::cerr << "checkSourceSettings\n";
    if (!checkSourceSettings()) return 21;
    std::cerr << "checkStoppedAudition\n";
    if (!checkStoppedAudition()) return 23;
    std::cerr << "checkImport\n";
    if (!checkImport(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("heaven-align-import-" + juce::Uuid().toString()))) return 1;
    std::cerr << "checkLaneAlignment\n";
    if (!checkLaneAlignment({})) return 19;
    std::cerr << "Checking Tune before Align, source recall and latency compensation\n";
    if (!checkAddTune()) return 26;
    const auto sourceOwner = std::make_unique<vocalstack::Processor>();
    auto& processor = *sourceOwner;
    PlayHead clock;
    processor.setPlayHead(&clock);
    processor.prepareToPlay(rate, blockSize);
    processor.alignSession().arm();
    constexpr int start = 2 * int(rate);
    double beat = 4;
    for (int i = 0; i < 100; ++i)
    {
        const auto bpm = i < 50 ? 120.0 : 90.0;
        process(processor, clock, start + i * blockSize, beat, bpm, true);
        beat += (bpm / 60.0) * (blockSize / rate);
    }
    process(processor, clock, start + 100 * blockSize, beat, 90.0, false);
    processor.alignSession().waitIdle();
    auto edits = processor.referenceViewCallbacks();
    if (!edits.setReference()) return 1;
    auto snapshot = edits.snapshot();
    const auto& original = snapshot.lanes.front().clips.front();
    if (original.beat != 4.0 || std::abs(original.beats - 1.75) > 1e-8
        || original.sourceWarp.size() != 1 || original.samples->size() != 48000) return 2;
    if (!edits.transfer("local", original.id, "local", 8.0, true)
        || !edits.split("local", 5.0) || !edits.erase("local", 8.5, 9.0)) return 3;
    processor.alignSession().waitIdle();
    if (!edits.transfer("local", original.id, "voice2", 12.0, true)) return 8;
    auto voice = edits.snapshot().lanes[1].clips;
    if (voice.size() != 1 || voice[0].beat != 12.0 || voice[0].samples != original.samples) return 9;
    if (!edits.fade("voice2", voice[0].id, false, 0.25, 0.5)) return 10;
    voice = edits.snapshot().lanes[1].clips;
    if (std::abs(voice[0].fadeIn - 0.25) > 1e-8 || std::abs(voice[0].curveIn - 0.5) > 1e-8) return 11;
    if (!edits.undo() || edits.snapshot().lanes[1].clips[0].fadeIn != -1) return 12;
    if (!edits.draw("voice3", 16.0, 17.0, "local", original.id)) return 13;
    auto drawn = edits.snapshot().lanes[2].clips;
    if (drawn.size() != 1 || drawn[0].beat != 16.0 || drawn[0].beats != 1.0) return 14;
    if (!edits.undo() || !edits.snapshot().lanes[2].clips.empty()) return 15;
    const auto detail = std::string("detail/voice2/") + voice[0].id;
    if (!edits.split(detail, 0.5)) return 17;
    voice = edits.snapshot().lanes[1].clips;
    if (!voice[0].container || voice[0].events.size() != 2 || voice[0].events[1].beat != 0.5) return 18;

    juce::MemoryBlock state;
    processor.getStateInformation(state);
    const auto reopenedOwner = std::make_unique<vocalstack::Processor>();
    auto& reopened = *reopenedOwner;
    reopened.prepareToPlay(rate, blockSize);
    reopened.setStateInformation(state.getData(), int(state.getSize()));
    reopened.alignSession().waitIdle();
    const auto local = reopened.referenceViewCallbacks().snapshot().lanes.front().clips;
    if (local.size() != 4 || local[0].beat != 4.0 || local[1].beat != 5.0
        || local[2].beat != 8.0 || local[3].beat != 9.0 || *local[0].samples != *original.samples) return 4;

    const auto recalledVoice = reopened.referenceViewCallbacks().snapshot().lanes[1].clips;
    if (recalledVoice.size() != 1 || recalledVoice[0].beat != 12.0 || !recalledVoice[0].container
        || recalledVoice[0].events.size() != 2
        || *recalledVoice[0].events[0].samples != *original.samples) return 16;
    if (!reopened.alignSession().hasReferenceGuide() || !reopened.alignSession().readyTake()) return 5;
    if (reopened.getLatencySamples() != processor.getLatencySamples()) return 6;
    processor.setPlayHead(nullptr);
    if (!checkStoppedPlayhead(processor)) return 22;
    const auto storage = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("heaven-align-host-test-" + juce::Uuid().toString());
    const bool sharedWorks = checkShared(storage);
    storage.deleteRecursively();
    if (!sharedWorks) return 7;
    std::cout << "Host transport capture, tempo anchors, edit/copy, project recall, and Local/Shared/peer guide selection passed\n";
    return 0;
}
