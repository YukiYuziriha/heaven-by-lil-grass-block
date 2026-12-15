#pragma once

namespace vocalstack {

// JUCE's setter has no result. CLAP can report a rejected host state.
class HostStateLoader {
public:
    virtual ~HostStateLoader() = default;
    virtual bool loadHostState(const void*, int) = 0;
};

} // namespace vocalstack
