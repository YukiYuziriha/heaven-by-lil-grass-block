#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace heaven::align {

struct TempoPoint
{
    double beat, seconds, bpm;
};

// Host positions arrive on the audio thread. The accumulated map is edited and
// snapshotted on the control thread, with seconds interpolated between observations.
class TempoMap
{
public:
    static constexpr size_t maxPoints = 32768;

    bool observe(TempoPoint point)
    {
        if (!std::isfinite(point.beat) || !std::isfinite(point.seconds)
            || !std::isfinite(point.bpm) || point.bpm <= 0.0) return false;
        auto next = std::lower_bound(points.begin(), points.end(), point.beat,
            [](const TempoPoint& known, double beat) { return known.beat < beat; });
        if (next != points.end() && std::abs(next->beat - point.beat) < 1e-8)
        {
            if (std::abs(next->seconds - point.seconds) < 0.002 && std::abs(next->bpm - point.bpm) < 1e-6) return false;
            next = points.erase(next, points.end());
        }
        if (next != points.begin())
        {
            const auto& prior = *std::prev(next);
            const auto predicted = prior.seconds + (point.beat - prior.beat) * 60.0 / prior.bpm;
            if (std::abs(prior.bpm - point.bpm) < 1e-6 && std::abs(predicted - point.seconds) < 0.002) return false;
            if (point.seconds <= prior.seconds)
                return false;
        }
        if (next != points.end())
        {
            const auto future = point.seconds + (next->beat - point.beat) * 60.0 / point.bpm;
            if (std::abs(future - next->seconds) >= 0.002)
                next = points.erase(next, points.end());
        }
        if (points.size() == maxPoints) return false;
        points.insert(next, point);
        return true;
    }

    double secondsAt(double beat) const
    {
        if (points.empty()) return beat * 0.5;
        const auto next = std::upper_bound(points.begin(), points.end(), beat,
            [](double target, const TempoPoint& point) { return target < point.beat; });
        if (next == points.begin())
            return next->seconds + (beat - next->beat) * 60.0 / next->bpm;
        const auto& prior = *std::prev(next);
        if (next == points.end())
            return prior.seconds + (beat - prior.beat) * 60.0 / prior.bpm;
        return prior.seconds + (next->seconds - prior.seconds) * (beat - prior.beat) / (next->beat - prior.beat);
    }

    const std::vector<TempoPoint>& observations() const { return points; }

private:
    std::vector<TempoPoint> points;
};

} // namespace heaven::align
