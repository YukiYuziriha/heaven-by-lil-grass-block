#pragma once

#include "AlignTimeline.h"
#include <juce_core/juce_core.h>

namespace vocalstack {

struct ReferenceViewLane {
    std::string id, name;
    heaven::align::ReferenceLane clips;
    bool editable = false;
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
    std::string activeLane;
    std::uint64_t revision = 0;
};

struct ReferenceViewCallbacks {
    std::function<bool(const std::string&, const std::string&, bool, double, double)> fade;
    std::function<bool(const std::string&, const std::string&)> mute;
    std::function<bool()> undo;
    std::function<void(const std::string&, const std::string&, std::function<void(juce::String)>)> alignClip;
    std::function<bool(const std::string&, const std::string&, bool)> useAligned;
    std::function<void(const std::string&, const std::string&, std::function<void(juce::File)>)> renderClip;
    std::function<bool(const std::string&, double, double, const std::string&, const std::string&)> draw;
    std::function<ReferenceViewSnapshot()> snapshot;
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
