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
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceScope;
    if (!checkImport(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("heaven-align-import-" + juce::Uuid().toString()))) return 1;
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
    const auto storage = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("heaven-align-host-test-" + juce::Uuid().toString());
    const bool sharedWorks = checkShared(storage);
    storage.deleteRecursively();
    if (!sharedWorks) return 7;
    std::cout << "Host transport capture, tempo anchors, edit/copy, project recall, and Local/Shared/peer guide selection passed\n";
    return 0;
}
