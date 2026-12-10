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
        if (snapshot.lanes.size() != 3 || snapshot.lanes.back().editable) return false;
        const auto& peer = snapshot.lanes.back();
        if (peer.clips.size() != 1 || target.erase(peer.id, 0.0, 1.0)) return false;
        target.selectReferenceLane(peer.id);
        b->waitIdle();
        if (!b->hasReferenceGuide() || !b->readyTake()) return false;
        if (!target.transfer(peer.id, peer.clips.front().id, "shared", 0.0, true)) return false;
        target.setShared(true);
        b->waitIdle();
        if (!b->readyTake() || target.snapshot().lanes[1].clips.size() != 1) return false;
    }
    receiver.tick();
    if (target.snapshot().lanes.size() != 2 || target.snapshot().lanes[1].clips.size() != 1) return false;
    return true;
}
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceScope;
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
