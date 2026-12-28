#pragma once

#include "AlignReferenceStore.h"
#include "AlignReferenceViewModel.h"
#include "AlignTakeExport.h"
#include "AlignTempoMap.h"
#include "AlignTuneRender.h"
#include "HostAlignAudio.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <optional>
#include <unordered_map>

namespace vocalstack {

class AlignReferenceController
{
public:
    using Session = heaven::align::Session;
    using ReferenceLane = heaven::align::ReferenceLane;

    explicit AlignReferenceController(Session&, std::function<void()> changed, juce::File storage = {},
                                      std::function<void(size_t)> importedVoice = {},
                                      std::function<std::optional<AlignTuneSnapshot>()> tuneSnapshot = {});
    ~AlignReferenceController();

    // A stopped host can report PPQ without a sample clock or tempo.
    void observePlayhead(double beat) noexcept {
        if (std::isfinite(beat)) playheadBeat.store(beat, std::memory_order_relaxed);
    }
    void observeTransport(double beat, double bpm, int64_t sample, double rate, bool playing) noexcept;
    void observeMeter(int numerator, int denominator, double barStart, int64_t bar) noexcept;
    void tick();
    bool copyVoiceLanes(uint64_t&, std::array<ReferenceLane, 8>&, heaven::align::TempoMap* = nullptr);
    ReferenceViewCallbacks callbacks();
    struct HostRegionGroup { juce::String name; ReferenceLane clips; std::string sequenceKey; };
    bool syncHostGroups(std::vector<HostRegionGroup>, const std::unordered_map<std::string, std::string>& versions,
                        const std::vector<std::string>& live, size_t& overflow);
    juce::String importHostRegions(ReferenceLane, bool guide, juce::String laneName, bool* succeeded = nullptr);
    juce::String importHostGroups(std::vector<HostRegionGroup>, bool guide, bool* succeeded = nullptr);
    void invalidateHostGuide();
    void setHostMode(bool);
    void setHostTempo(heaven::align::TempoMap);
    using SavedLanes = std::array<ReferenceLane, 17>;
    struct SaveSnapshot {
        juce::ValueTree metadata;
        SavedLanes lanes;
        juce::ValueTree encode(hostAlign::Writer* = nullptr);
    };
    static juce::Identifier savedLaneType(size_t index);
    void refreshForSave();
    SaveSnapshot snapshotForSave();
    juce::ValueTree save();
    void restore(const juce::ValueTree&, SavedLanes* decoded = nullptr);

private:
    void drainClock();
    bool refreshStore();
    void updateGuide();
    ReferenceViewSnapshot snapshot();
    bool setMode(bool);
    bool join(const std::string&);
    bool selectLane(const std::string&);
    bool setReference();
    bool setVoiceReference(const std::string&);
    enum class RenderAction { align, tune };
    void process(RenderAction, const std::string&, const std::string&, std::function<void(juce::String)>);
    ReferenceLane audibleLane(const std::string&) const;
    bool edit(const std::string&, const std::function<bool(ReferenceLane&)>&);
    bool transfer(const std::string&, const std::string&, const std::string&, double, bool);
    void render(const std::string&, double, double, std::function<void(juce::File)>, const std::string& clipId = {});
    const ReferenceLane* findLane(const std::string&) const;
    bool changeGroup(const juce::String&, bool seed);

    Session& session;
    std::function<void()> changed;
    std::function<void(size_t)> importedVoice;
    std::function<std::optional<AlignTuneSnapshot>()> tuneSnapshot;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::mutex mutex;
    heaven::align::ReferenceStore store;
    heaven::align::ReferenceStore::Snapshot sharedSnapshot;
    ReferenceLane local, lastGuide;
    std::array<ReferenceLane, 7> voices;
    std::array<bool, 8> alignedVoices{};
    struct History { ReferenceLane first; std::array<ReferenceLane, 7> rest; std::array<bool, 8> aligned; };
    std::vector<History> history;
    History dormant{};
    std::vector<History> dormantHistory;
    std::string dormantReference = "local", dormantActive = "local";
    bool hostMode = false, dormantShared = false;
    std::array<juce::String, 8> hostLaneNames;
    std::array<std::string, 8> hostLaneKeys;
    std::unordered_map<std::string, std::string> hostSourceVersions;
    std::vector<ReferenceViewLane> overflowHostLanes;
    void swapModeBanks();
    bool editLane(const std::string&, const std::function<bool(ReferenceLane&)>&);
    mutable ReferenceLane detailCache;
    std::string activeLane = "local";
    std::string voiceReference = "local";
    uint64_t referenceRevision = 0, nextRenderJob = 0;
    struct RenderStatus {
        uint64_t job = 0;
        bool working = false;
        juce::String message;
        std::shared_ptr<std::atomic<bool>> cancel;
    };
    std::unordered_map<std::string, RenderStatus> renders;
    void clearRenders();
    heaven::align::ReferenceClip latestImport;
    bool shared = false;
    uint64_t revision = 0;
    ReferenceViewport viewport;
    uint64_t viewportRestoreRevision = 0;
    uint32_t lastRefresh = 0, lastHeartbeat = 0;
    heaven::align::TempoMap tempo;
    bool authoritativeHostTempo = false;
    std::atomic<bool> observedTransport{false};
    std::atomic<double> playheadBeat{0.0}, renderRate{48000.0};
    std::atomic<double> barStartBeat{0.0}, beatUnit{1.0};
    std::atomic<int64_t> barNumber{0};
    std::atomic<int> beatsPerBar{4};
    heaven::align::TempoPoint lastTransport{0.0, 0.0, 0.0};
    std::array<heaven::align::TempoPoint, 513> pendingClock{};
    juce::AbstractFifo clockQueue{int(pendingClock.size())};
    juce::ThreadPool exports{1};
    juce::ThreadPool alignment{1};
    std::atomic<bool> cancelRenders{false};
};

} // namespace vocalstack
