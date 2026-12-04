#pragma once

#include "SpatialEq.h"
#include "SpatialEqView.h"

#include <cstdint>
#include <mutex>
#include <optional>

// Silent measurement on a private filter instance. Request and delivery are message-thread only.
class SpatialEqResponse final : private juce::Thread, private juce::AsyncUpdater {
public:
    static constexpr auto motionSlotStart = vocalstack::SpatialEqSettings::bandCount;
    using Revision = std::uint64_t;
    using Delivery = std::function<void(std::size_t, Revision, const SpatialEqView::Samples&)>;

    SpatialEqResponse(double sampleRate, double lowHz, double highHz, Delivery delivery);
    ~SpatialEqResponse() override;
    Revision request(std::size_t slot, const vocalstack::SpatialEqBandSettings& band);
    void discard(std::size_t slot);

private:
    struct Request {
        Revision revision;
        vocalstack::SpatialEqBandSettings band;
    };
    struct Result {
        Revision revision;
        SpatialEqView::Samples samples;
    };

    void run() override;
    void handleAsyncUpdate() override;

    const double sampleRate, lowHz, highHz;
    const Delivery deliver;
    Revision nextRevision = 0;
    std::mutex mutex;
    // A second lane per band keeps motion measurements independent of authored edits.
    std::array<Revision, 2 * motionSlotStart> latest{};
    std::array<std::optional<Request>, 2 * motionSlotStart> pending;
    std::array<std::optional<Result>, 2 * motionSlotStart> ready;
};
