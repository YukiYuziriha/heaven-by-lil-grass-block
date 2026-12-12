#pragma once

#include "AlignReferenceStore.h"
#include "AlignReferenceViewModel.h"
#include "AlignTakeExport.h"
#include "AlignTempoMap.h"
#include <juce_audio_processors/juce_audio_processors.h>

namespace vocalstack {

class AlignReferenceController
{
public:
    using Session = heaven::align::Session;
    using ReferenceLane = heaven::align::ReferenceLane;

    explicit AlignReferenceController(Session&, std::function<void()> changed, juce::File storage = {});
    ~AlignReferenceController();

    void observeTransport(double beat, double bpm, int64_t sample, double rate, bool playing) noexcept;
    void observeMeter(int numerator, int denominator, double barStart, int64_t bar) noexcept;
    void tick();
    bool copyVoiceLanes(uint64_t&, std::array<ReferenceLane, 8>&);
    ReferenceViewCallbacks callbacks();
    juce::ValueTree save();
    void restore(const juce::ValueTree&);

private:
    void drainClock();
    bool refreshStore();
    void updateGuide();
    ReferenceViewSnapshot snapshot();
    bool setMode(bool);
    bool join(const std::string&);
    bool selectLane(const std::string&);
    bool setReference();
    bool edit(const std::string&, const std::function<bool(ReferenceLane&)>&);
    bool transfer(const std::string&, const std::string&, const std::string&, double, bool);
    void render(const std::string&, double, double, std::function<void(juce::File)>, const std::string& clipId = {});
    const ReferenceLane* findLane(const std::string&) const;
    bool changeGroup(const juce::String&, bool seed);

    Session& session;
    std::function<void()> changed;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::mutex mutex;
    heaven::align::ReferenceStore store;
    heaven::align::ReferenceStore::Snapshot sharedSnapshot;
    ReferenceLane local, lastGuide;
    std::array<ReferenceLane, 7> voices;
    struct History { ReferenceLane first; std::array<ReferenceLane, 7> rest; };
    std::vector<History> history;
    bool editLane(const std::string&, const std::function<bool(ReferenceLane&)>&);
    mutable ReferenceLane detailCache;
    std::string activeLane = "local";
    bool shared = false;
    uint64_t revision = 0;
    uint32_t lastRefresh = 0, lastHeartbeat = 0;
    heaven::align::TempoMap tempo;
    std::atomic<double> playheadBeat{0.0}, renderRate{48000.0};
    std::atomic<double> barStartBeat{0.0}, beatUnit{1.0};
    std::atomic<int64_t> barNumber{0};
    std::atomic<int> beatsPerBar{4};
    heaven::align::TempoPoint lastTransport{0.0, 0.0, 0.0};
    std::array<heaven::align::TempoPoint, 513> pendingClock{};
    juce::AbstractFifo clockQueue{int(pendingClock.size())};
    juce::ThreadPool exports{1};
};

} // namespace vocalstack
