#pragma once

#include "AlignTimeline.h"
#include <juce_core/juce_core.h>

namespace vocalstack {

struct ReferencePlaybackVersions {
    bool original = false, processed = false;

    void include(const ReferencePlaybackVersions& other) {
        original |= other.original;
        processed |= other.processed;
    }
};

inline ReferencePlaybackVersions playbackVersions(const heaven::align::ReferenceClip& clip) {
    if (clip.useAligned && clip.aligned) return {false, true};
    if (!clip.container) return {true, false};

    ReferencePlaybackVersions versions;
    for (const auto& event : clip.events)
        if (event.beat < clip.beats && event.beat + event.beats > 0) versions.include(playbackVersions(event));
    return versions;
}

inline ReferencePlaybackVersions playbackVersions(const heaven::align::ReferenceLane& clips) {
    ReferencePlaybackVersions versions;
    for (const auto& clip : clips) versions.include(playbackVersions(clip));
    return versions;
}

struct ReferenceViewLane {
    std::string id, name;
    heaven::align::ReferenceLane clips;
    bool editable = false;
    bool reference = false, useAligned = false, hasAligned = false, aligning = false;
    juce::String alignmentMessage;
};

struct ReferenceViewport {
    double firstBeat = 0.0, visibleBeats = 0.0;
    int laneHeight = 0;
    bool operator==(const ReferenceViewport&) const = default;
};

struct ReferenceViewSnapshot {
    bool shared = false;
    std::string group;
    std::vector<ReferenceViewLane> lanes;
    double playheadBeat = 0.0;
    double barStartBeat = 0.0, beatUnit = 1.0;
    int64_t barNumber = 0;
    int beatsPerBar = 4;
    bool canSetReference = false;
    bool tuneAvailable = false;
    std::string activeLane;
    std::uint64_t revision = 0;
    ReferenceViewport viewport;
    std::uint64_t viewportRestoreRevision = 0;
};

struct ReferenceViewCallbacks {
    std::function<bool()> araAvailable;
    std::function<bool()> araMode;
    std::function<void(bool)> setAraMode;
    std::function<juce::String(bool)> importAraSelection;
    std::function<juce::String()> araDiscoveryStatus;
    std::function<void(size_t, double, double)> audition;
    std::function<void()> stopAudition;
    std::function<bool()> auditionActive;
    std::function<bool()> monitorEnabled;
    std::function<void(bool)> setMonitor;
    std::function<bool(const std::string&, const std::string&, bool, double, double)> fade;
    std::function<bool(const std::string&, const std::string&)> mute;
    std::function<bool()> undo;
    std::function<void(const std::string&, const std::string&, std::function<void(juce::String)>)> alignClip;
    std::function<void(const std::string&, const std::string&, std::function<void(juce::String)>)> tuneClip;
    std::function<bool(const std::string&, const std::string&, bool)> useAligned;
    std::function<bool(const std::string&, bool)> useLaneAligned;
    std::function<bool(const std::string&)> setVoiceReference;
    std::function<void(const std::string&, std::function<void(juce::String)>)> alignLane;
    std::function<void(const std::string&, std::function<void(juce::String)>)> tuneLane;
    std::function<bool(const std::string&, const std::vector<std::string>&)> joinClips;
    std::function<bool(const std::string&, const std::vector<double>&)> splitMany;
    std::function<void(const std::string&, const std::string&, std::function<void(juce::File)>)> renderClip;
    std::function<bool(const std::string&, double, double, const std::string&, const std::string&)> draw;
    std::function<double()> readBeat;
    std::function<ReferenceViewSnapshot()> snapshot;
    std::function<void(ReferenceViewport, std::uint64_t)> saveViewport;
    std::function<void(bool)> setShared;
    std::function<bool(const std::string&)> join;
    std::function<bool()> setReference;
    std::function<bool(const std::string&, double, double)> erase;
    std::function<bool(const std::string&, double)> split;
    std::function<bool(const std::string&, const std::string&, double, double, bool)> resize;
    std::function<bool(const std::string&, const std::string&, const std::string&, double, bool)> transfer;
    std::function<void(const std::string&, double, double, std::function<void(juce::File)>)> render;
    std::function<void()> leaveWithNewGroup;
    std::function<void(const std::string&)> selectReferenceLane;
    std::function<void(const std::string&, double, juce::StringArray, std::function<void(juce::String)>)> importFiles;
};

} // namespace vocalstack
