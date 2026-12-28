#pragma once

#include <signalsmith-stretch/signalsmith-stretch.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace heaven::align {

struct ReferenceClip {
    std::string id;
    double beat = 0.0, beats = 0.0;
    double sourceOffset = 0.0, sourceDuration = 0.0;
    unsigned sampleRate = 0;
    std::shared_ptr<const std::vector<float>> samples;
    // Relative beat and absolute seconds in the recorded asset. Empty means an affine mapping.
    std::vector<std::pair<double, double>> sourceWarp;
    std::shared_ptr<const std::vector<float>> rightSamples;
    double fadeIn = -1, fadeOut = -1, curveIn = 0, curveOut = 0;
    bool muted = false, container = false;
    std::vector<ReferenceClip> events;
    std::shared_ptr<const ReferenceClip> aligned;
    bool useAligned = false;
    bool versionOverride = false;
    std::vector<std::pair<double, double>> backingWarp;
    bool tunedForAlignment = false;
    bool tuneOnly = false; // Older processed versions were always aligned.
    bool operator==(const ReferenceClip&) const = default;
};

using ReferenceLane = std::vector<ReferenceClip>;

inline bool hasAlignedReference(const ReferenceClip& clip) {
    return clip.aligned || std::any_of(clip.events.begin(), clip.events.end(),
        [](const auto& event) { return bool(event.aligned); });
}
inline bool hasTunedAlignment(const ReferenceClip& clip) {
    if (clip.aligned) return clip.aligned->tunedForAlignment;
    return std::any_of(clip.events.begin(), clip.events.end(), [](const auto& event) {
        return event.aligned && event.aligned->tunedForAlignment;
    });
}
inline bool hasTimingAlignment(const ReferenceClip& clip) {
    if (clip.aligned) return !clip.aligned->tuneOnly;
    return std::any_of(clip.events.begin(), clip.events.end(), [](const auto& event) {
        return event.aligned && !event.aligned->tuneOnly;
    });
}

inline ReferenceLane clipEvents(const ReferenceClip& clip) {
    if (clip.container) return clip.events;
    auto event = clip;
    event.beat = 0;
    event.fadeIn = event.fadeOut = -1;
    event.muted = false;
    return {event};
}

inline double sourceSecondsAt(const ReferenceClip& clip, double relativeBeat) {
    if (relativeBeat <= 0.0) return clip.sourceOffset;
    if (relativeBeat >= clip.beats) return clip.sourceOffset + clip.sourceDuration;
    const auto& warp = clip.sourceWarp;
    const auto upper = std::upper_bound(warp.begin(), warp.end(), relativeBeat,
        [](double beat, const auto& point) { return beat < point.first; });
    const std::pair<double, double> before = upper == warp.begin()
        ? std::pair{0.0, clip.sourceOffset} : *std::prev(upper);
    const std::pair<double, double> after = upper == warp.end()
        ? std::pair{clip.beats, clip.sourceOffset + clip.sourceDuration} : *upper;
    return std::lerp(before.second, after.second, (relativeBeat - before.first) / (after.first - before.first));
}

inline std::vector<std::pair<double, double>> referenceBackingWarp(const ReferenceClip& clip) {
    if (!clip.backingWarp.empty()) return clip.backingWarp;
    if (clip.sourceWarp.empty()) return {};
    auto knots = clip.sourceWarp;
    if (knots.front().first > 0.0) knots.insert(knots.begin(), {0.0, clip.sourceOffset});
    if (knots.back().first < clip.beats) knots.emplace_back(clip.beats, clip.sourceOffset + clip.sourceDuration);
    return knots;
}

inline bool validReferenceClip(const ReferenceClip& clip) {
    if (clip.aligned && (clip.aligned->container || clip.aligned->aligned || clip.aligned->beat != 0
        || clip.aligned->beats != clip.beats || !validReferenceClip(*clip.aligned))) return false;
    if (!std::isfinite(clip.fadeIn) || !std::isfinite(clip.fadeOut)
        || !(std::abs(clip.curveIn) <= 1 && std::abs(clip.curveOut) <= 1)) return false;
    if (clip.container) {
        double end = -std::numeric_limits<double>::infinity();
        for (const auto& event : clip.events) {
            if (event.container || event.beat < end || !validReferenceClip(event)) return false;
            end = event.beat + event.beats;
        }
        return !clip.id.empty() && std::isfinite(clip.beat) && std::isfinite(clip.beat + clip.beats) && clip.beats > 0;
    }
    if (clip.id.empty() || !clip.samples || clip.samples->empty() || clip.sampleRate == 0
        || (clip.rightSamples && clip.rightSamples->size() != clip.samples->size())
        || !std::isfinite(clip.beat) || !std::isfinite(clip.beat + clip.beats)
        || clip.beats <= 0.0 || clip.beat + clip.beats <= clip.beat
        || !(clip.sourceOffset >= 0.0) || !(clip.sourceDuration > 0.0)
        || !(clip.sourceOffset + clip.sourceDuration <= (double(clip.samples->size()) + 0.5) / clip.sampleRate))
        return false;
    double previousBeat = -1.0, previousTime = -1.0;
    const double end = clip.sourceOffset + clip.sourceDuration;
    for (const auto& [beat, seconds] : clip.sourceWarp) {
        if (!(beat > previousBeat && beat >= 0.0 && beat <= clip.beats
            && seconds > previousTime && seconds >= clip.sourceOffset && seconds <= end)) return false;
        if ((beat == 0.0 && seconds != clip.sourceOffset) || (beat == clip.beats && seconds != end)
            || (beat > 0.0 && seconds <= clip.sourceOffset) || (beat < clip.beats && seconds >= end)) return false;
        previousBeat = beat;
        previousTime = seconds;
    }
    if (!clip.backingWarp.empty()) {
        if (clip.backingWarp.size() < 2) return false;
        previousBeat = -std::numeric_limits<double>::infinity();
        previousTime = -1.0;
        for (const auto& [beat, seconds] : clip.backingWarp) {
            if (!std::isfinite(beat) || !(beat > previousBeat && seconds > previousTime
                && seconds >= 0.0 && seconds <= (double(clip.samples->size()) + 0.5) / clip.sampleRate)) return false;
            previousBeat = beat;
            previousTime = seconds;
        }
    }
    return true;
}

// Keep the intersection in timeline coordinates and refer to the same underlying recording.
inline ReferenceClip referenceSlice(const ReferenceClip& clip, double firstBeat, double lastBeat) {
    const double originalEnd = clip.beat + clip.beats;
    const double first = std::max(firstBeat, clip.beat);
    const double last = std::min(lastBeat, originalEnd);
    if (!(last > first)) return {};
    if (first == clip.beat && last == originalEnd) return clip;
    const double left = first - clip.beat;
    const double right = last == originalEnd ? clip.beats : last - clip.beat;
    auto result = clip;
    result.beat = first;
    result.beats = last - first;
    if (clip.aligned && (left != 0.0 || right != clip.beats)) {
        auto version = referenceSlice(*clip.aligned, left, right);
        version.beat = 0.0;
        version.beats = result.beats;
        if (!validReferenceClip(version)) return {};
        result.aligned = std::make_shared<const ReferenceClip>(std::move(version));
    }
    if (left > 0) result.fadeIn = -1;
    if (right < clip.beats) result.fadeOut = -1;
    if (clip.container) {
        for (auto& event : result.events) event.beat -= left;
        return result;
    }
    result.backingWarp = referenceBackingWarp(clip);
    for (auto& marker : result.backingWarp) marker.first -= left;
    result.sourceOffset = sourceSecondsAt(clip, left);
    result.sourceWarp.clear();
    result.sourceDuration = sourceSecondsAt(clip, right) - result.sourceOffset;
    for (const auto& [beat, seconds] : clip.sourceWarp)
        if (beat > left && beat < right) result.sourceWarp.emplace_back(beat - left, seconds);
    return result;
}

// Extend using the local source-to-timeline rate at each edge. Source samples are
// retained by shared ownership, so linear clips can reveal their trimmed audio again.
inline ReferenceClip resizeReferenceClip(const ReferenceClip& clip, double first, double last) {
    if (!validReferenceClip(clip) || !std::isfinite(first) || !std::isfinite(last) || !(last > first)) return {};
    const auto resizeVersion = [&](ReferenceClip& result) {
        if (!clip.aligned) return;
        const auto relativeFirst = result.beat - clip.beat;
        const auto relativeLast = relativeFirst + result.beats;
        auto version = resizeReferenceClip(*clip.aligned, relativeFirst, relativeLast);
        if (std::abs(version.beat - relativeFirst) <= 1e-8 && std::abs(version.beats - result.beats) <= 1e-8) {
            version.beat = 0.0;
            version.beats = result.beats;
            if (validReferenceClip(version)) {
                result.aligned = std::make_shared<const ReferenceClip>(std::move(version));
                return;
            }
        }
        result.aligned.reset();
        if (!hasAlignedReference(result)) {
            result.useAligned = false;
            result.versionOverride = false;
        }
    };
    if (clip.container) {
        auto result = clip;
        for (auto& event : result.events) event.beat += clip.beat - first;
        result.beat = first;
        result.beats = last - first;
        resizeVersion(result);
        return result;
    }
    const auto backing = referenceBackingWarp(clip);
    const auto slope = [](const auto& a, const auto& b) { return (b.second - a.second) / (b.first - a.first); };
    const auto rate = clip.sourceDuration / clip.beats;
    const auto left = backing.empty() ? std::pair{0.0, clip.sourceOffset} : backing.front();
    const auto right = backing.empty() ? std::pair{clip.beats, clip.sourceOffset + clip.sourceDuration} : backing.back();
    const auto leftRate = backing.empty() ? rate : slope(backing[0], backing[1]);
    const auto rightRate = backing.empty() ? rate : slope(backing[backing.size() - 2], backing.back());
    const auto maximum = double(clip.samples->size()) / clip.sampleRate;
    first = std::max(first, clip.beat + left.first - left.second / leftRate);
    last = std::min(last, clip.beat + right.first + (maximum - right.second) / rightRate);
    if (!(last > first)) return {};
    const auto sourceAt = [&](double position) {
        const auto beat = position - clip.beat;
        if (beat <= left.first) return left.second + (beat - left.first) * leftRate;
        if (beat >= right.first) return right.second + (beat - right.first) * rightRate;
        if (backing.empty()) return left.second + beat * rate;
        const auto upper = std::upper_bound(backing.begin(), backing.end(), beat,
            [](double at, const auto& knot) { return at < knot.first; });
        const auto& prior = *std::prev(upper);
        return prior.second + (beat - prior.first) * slope(prior, *upper);
    };
    auto result = clip;
    result.beat = first;
    result.beats = last - first;
    result.sourceOffset = std::max(0.0, sourceAt(first));
    result.sourceDuration = sourceAt(last) - result.sourceOffset;
    result.sourceWarp.clear();
    result.backingWarp = backing;
    for (auto& [beat, seconds] : result.backingWarp) {
        beat += clip.beat - first;
        if (beat > 0.0 && beat < result.beats && seconds > result.sourceOffset
            && seconds < result.sourceOffset + result.sourceDuration)
            result.sourceWarp.emplace_back(beat, seconds);
    }
    resizeVersion(result);
    return validReferenceClip(result) ? result : ReferenceClip{};
}

inline ReferenceClip stretchReferenceClip(const ReferenceClip& clip, double first, double last) {
    if (!validReferenceClip(clip) || !std::isfinite(first) || !std::isfinite(last) || !(last > first)) return {};
    auto result = clip;
    result.beat = first;
    result.beats = last - first;
    if (clip.aligned)
        result.aligned = std::make_shared<ReferenceClip>(stretchReferenceClip(*clip.aligned, 0, result.beats));
    for (auto& event : result.events) {
        const double ratio = result.beats / clip.beats;
        event = stretchReferenceClip(event, event.beat * ratio, (event.beat + event.beats) * ratio);
    }
    for (auto& marker : result.sourceWarp) marker.first *= result.beats / clip.beats;
    for (auto& marker : result.backingWarp) marker.first *= result.beats / clip.beats;
    return validReferenceClip(result) ? result : ReferenceClip{};
}

inline const ReferenceClip* findReferenceClip(const ReferenceLane& lane, double beat) {
    const auto upper = std::upper_bound(lane.begin(), lane.end(), beat,
        [](double position, const ReferenceClip& clip) { return position < clip.beat; });
    if (upper == lane.begin()) return nullptr;
    const auto& clip = *std::prev(upper);
    return beat < clip.beat + clip.beats ? &clip : nullptr;
}

// Ranges are half-open. Cutting the middle of a clip gives the right-hand piece a new ID.
inline void eraseReferenceRange(ReferenceLane& lane, double firstBeat, double lastBeat, std::string_view reservedId = {}) {
    if (!(lastBeat > firstBeat)) return;
    ReferenceLane edited;
    edited.reserve(lane.size() + 2);
    for (const auto& clip : lane) {
        if (clip.beat >= lastBeat || clip.beat + clip.beats <= firstBeat) {
            edited.push_back(clip);
            continue;
        }
        const bool keepLeft = clip.beat < firstBeat;
        if (keepLeft) edited.push_back(referenceSlice(clip, clip.beat, firstBeat));
        if (lastBeat < clip.beat + clip.beats) {
            auto right = referenceSlice(clip, lastBeat, clip.beat + clip.beats);
            if (keepLeft) {
                right.id += "/split";
                while (right.id == reservedId
                    || std::any_of(lane.begin(), lane.end(), [&](const auto& existing) { return existing.id == right.id; })
                    || std::any_of(edited.begin(), edited.end(), [&](const auto& existing) { return existing.id == right.id; }))
                    right.id += "/split";
            }
            edited.push_back(std::move(right));
        }
    }
    lane.swap(edited);
}

inline bool addReferenceClip(ReferenceLane& lane, ReferenceClip clip) {
    if (!validReferenceClip(clip) || std::any_of(lane.begin(), lane.end(),
        [&](const auto& existing) { return existing.id == clip.id; })) return false;
    eraseReferenceRange(lane, clip.beat, clip.beat + clip.beats, clip.id);
    const auto place = std::lower_bound(lane.begin(), lane.end(), clip.beat,
        [](const ReferenceClip& existing, double beat) { return existing.beat < beat; });
    lane.insert(place, std::move(clip));
    return true;
}

inline bool moveReferenceClip(ReferenceLane& lane, const std::string& id, double targetBeat) {
    const auto original = std::find_if(lane.begin(), lane.end(), [&](const auto& clip) { return clip.id == id; });
    if (original == lane.end()) return false;
    if (original->beat == targetBeat) return true;
    auto moved = *original;
    moved.beat = targetBeat;
    if (!validReferenceClip(moved)) return false;
    lane.erase(original);
    return addReferenceClip(lane, std::move(moved));
}

inline bool joinReferenceClips(ReferenceLane& lane, const std::vector<std::string>& ids) {
    auto first = lane.end(), last = lane.end();
    size_t count = 0;
    for (auto it = lane.begin(); it != lane.end(); ++it) {
        if (std::find(ids.begin(), ids.end(), it->id) == ids.end()) continue;
        if (first == lane.end()) first = it;
        last = it;
        ++count;
    }
    if (count < 2 || size_t(std::distance(first, std::next(last))) != count) return false;

    ReferenceClip joined;
    joined.id = first->id;
    joined.beat = first->beat;
    joined.beats = last->beat + last->beats - first->beat;
    joined.container = true;
    for (auto it = first; it != std::next(last); ++it) {
        const auto origin = it->beat - joined.beat;
        auto events = it->container ? it->events : ReferenceLane{*it};
        auto append = [&](ReferenceClip event) {
            event.beat += origin;
            event.muted = event.muted || it->muted;
            while (std::any_of(joined.events.begin(), joined.events.end(),
                [&](const auto& existing) { return existing.id == event.id; })) event.id += "/join";
            joined.events.push_back(std::move(event));
        };
        for (auto& event : events) {
            if (!it->container) event.beat = 0.0;
            auto visible = referenceSlice(event, 0.0, it->beats);
            if (!validReferenceClip(visible)) continue;
            if (it->container && it->aligned && !visible.aligned) {
                auto aligned = referenceSlice(*it->aligned, visible.beat, visible.beat + visible.beats);
                aligned.beat = 0.0;
                if (validReferenceClip(aligned)) {
                    aligned.beats = visible.beats;
                    visible.aligned = std::make_shared<const ReferenceClip>(std::move(aligned));
                }
            }
            if (it->container && it->versionOverride && !visible.versionOverride) {
                visible.useAligned = it->useAligned;
                visible.versionOverride = true;
            }
            if (it->container && visible.beat == 0.0 && it->fadeIn >= 0.0) {
                visible.fadeIn = it->fadeIn;
                visible.curveIn = it->curveIn;
            }
            if (it->container && visible.beat + visible.beats == it->beats && it->fadeOut >= 0.0) {
                visible.fadeOut = it->fadeOut;
                visible.curveOut = it->curveOut;
            }
            append(std::move(visible));
        }
    }
    if (!validReferenceClip(joined)) return false;
    *first = std::move(joined);
    lane.erase(std::next(first), std::next(last));
    return true;
}

inline double referenceGridStep(double pixelsPerBeat, double beatUnit, int beatsPerBar) {
    for (double fraction : {0.0625, 0.125, 0.25, 0.5, 1.0})
        if (pixelsPerBeat * beatUnit * fraction >= 11.0) return beatUnit * fraction;
    const auto barLength = beatUnit * beatsPerBar;
    return barLength * std::pow(2.0, std::ceil(std::log2(std::max(1.0, 11.0 / (pixelsPerBeat * barLength)))));
}

namespace timelineDetail {

struct ClipInput {
    const ReferenceClip& clip;
    unsigned rate;
    int start = 0;
    int length = 0;
    bool right = false;

    float operator[](int i) const { return sample(i); }

    float sample(int i) const {
        const auto& data = *(right && clip.rightSamples ? clip.rightSamples : clip.samples);
        const int frame = start + i;
        if (frame < 0 || frame >= length) return 0.0f;
        const double index = (clip.sourceOffset + double(frame) / rate) * clip.sampleRate;
        const auto left = std::min(size_t(std::floor(index)), data.size() - 1);
        const float fraction = float(index - std::floor(index));
        if (fraction < 1e-5f || left + 1 == data.size()) return data[left];
        if (fraction > 1.0f - 1e-5f) return data[left + 1];
        return std::lerp(data[left], data[left + 1], fraction);
    }
};

// Render the whole clip before cropping so dragging a selection sounds identical to that range
// on the timeline. Feed the stretcher successive source spans without resetting across tempo events.
inline std::pair<std::vector<float>, std::vector<float>> renderClipStereo(const ReferenceClip& clip, int frames, unsigned rate,
                                    const std::function<double(double)>& beatToSeconds) {
    const auto clipTime = beatToSeconds(clip.beat);
    const auto duration = beatToSeconds(clip.beat + clip.beats) - clipTime;
    const double sourceFrames = clip.sourceDuration * rate;
    if (!(sourceFrames > 0.0 && sourceFrames < std::numeric_limits<int>::max() / 2.0)) return {};
    ClipInput input{clip, rate, 0, std::max(1, int(std::round(sourceFrames)))};
    std::vector<float> output(size_t(frames), 0.0f), rightOutput(size_t(frames), 0.0f);
    auto rightInput = input;
    rightInput.right = true;
    const auto position = [&](int64_t frame) {
        if (frame <= 0) return 0;
        if (frame >= frames) return input.length;
        const double time = clipTime + duration * frame / frames;
        double low = 0.0, high = clip.beats;
        for (int attempt = 0; attempt < 32; ++attempt) {
            const double mid = std::midpoint(low, high);
            if (beatToSeconds(clip.beat + mid) < time) low = mid;
            else high = mid;
        }
        const double seconds = sourceSecondsAt(clip, std::midpoint(low, high)) - clip.sourceOffset;
        return std::clamp(int(std::round(seconds * rate)), 0, input.length);
    };

    // Check along the clip so an even total duration cannot hide changes within the clip.
    constexpr int block = 192;
    bool identity = frames == input.length;
    const int checkInterval = std::clamp(frames / 8, 1, block);
    for (int64_t i = checkInterval; identity && i < frames; i += checkInterval)
        identity = position(i) == i;
    if (identity) {
        for (int i = 0; i < frames; ++i) { output[size_t(i)] = input.sample(i); rightOutput[size_t(i)] = rightInput.sample(i); }
        return {std::move(output), std::move(rightOutput)};
    }

    struct StereoInput {
        ClipInput left, right;
        const ClipInput& operator[](int channel) const { return channel == 0 ? left : right; }
    };
    // Signalsmith needs lookahead only while generating this offline buffer.
    signalsmith::stretch::SignalsmithStretch<float> stretch(0);
    const int window = std::max(16, std::min(int(rate / 10), std::min(input.length, frames)));
    stretch.configure(2, window, std::max(4, window * 2 / 5));
    const int latency = stretch.outputLatency(), lookahead = stretch.inputLatency();
    int consumed = lookahead + position(latency);
    if (consumed == lookahead) ++consumed;
    stretch.outputSeek(StereoInput{input, rightInput}, consumed);
    for (int frame = 0; frame < frames;) {
        const int count = std::min(block, frames - frame);
        const int next = std::max(consumed, lookahead + position(int64_t(frame) + count + latency));
        auto view = input;
        view.start = consumed;
        auto rightView = rightInput;
        rightView.start = consumed;
        float* out[] = {output.data() + frame, rightOutput.data() + frame};
        stretch.process(StereoInput{view, rightView}, next - consumed, out, count);
        consumed = next;
        frame += count;
    }
    return {std::move(output), std::move(rightOutput)};
}

} // namespace timelineDetail

struct ReferenceFadeEnvelope {
    double start, end, inEnd, outStart;
    double inCurve, outCurve;
};

inline double bendReferenceFade(double t, double curve) {
    return t + curve * t * (1 - t);
}

inline std::vector<ReferenceFadeEnvelope> referenceFadeEnvelopes(const ReferenceLane& lane) {
    std::vector<ReferenceFadeEnvelope> shapes;
    shapes.reserve(lane.size());
    for (const auto& clip : lane) {
        const double half = clip.beats * 0.5;
        shapes.push_back({clip.beat, clip.beat + clip.beats,
            clip.beat + std::clamp(clip.fadeIn, 0.0, half),
            clip.beat + clip.beats - std::clamp(clip.fadeOut, 0.0, half), clip.curveIn, clip.curveOut});
    }
    // Borrow hidden audio around a join. Both sides use one complementary ramp.
    for (size_t i = 1; i < lane.size(); ++i) {
        const auto& a = lane[i - 1];
        const auto& b = lane[i];
        const double edge = a.beat + a.beats, gap = b.beat - edge;
        if (gap < -1e-8 || gap > 0.1 || a.muted || b.muted || !validReferenceClip(a) || !validReferenceClip(b)) continue;
        const double requested = a.fadeOut >= 0 ? a.fadeOut : b.fadeIn >= 0 ? b.fadeIn : 0.024;
        if (requested <= 0) continue;
        const double half = std::min(a.beats, b.beats) * 0.5;
        const auto extension = [](const ReferenceClip& clip, double first, double last) {
            if (!(clip.useAligned && clip.aligned)) return resizeReferenceClip(clip, first, last);
            auto audible = *clip.aligned;
            audible.beat = clip.beat;
            return resizeReferenceClip(audible, first, last);
        };
        auto left = extension(a, a.beat, edge + half);
        auto right = extension(b, b.beat - half, b.beat + b.beats);
        if (!validReferenceClip(left) || !validReferenceClip(right)) continue;
        const double availableEnd = left.container ? (a.events.empty() ? edge :
            std::clamp(a.beat + a.events.back().beat + a.events.back().beats, edge, edge + half)) : left.beat + left.beats;
        const double availableStart = right.container ? (b.events.empty() ? b.beat :
            std::clamp(b.beat + b.events.front().beat, b.beat - half, b.beat)) : right.beat;
        const double width = std::min({requested, half, availableEnd - availableStart});
        if (width <= 1e-9) continue;
        const double start = std::max(availableStart, std::min(edge + (gap - width) * 0.5, availableEnd - width));
        auto& outgoing = shapes[i - 1];
        auto& incoming = shapes[i];
        outgoing.outStart = incoming.start = start;
        outgoing.end = incoming.inEnd = start + width;
        incoming.inCurve = outgoing.outCurve;
    }
    return shapes;
}

// beatToSeconds must provide the project tempo map at every requested beat.
// Call off the audio thread. An empty result indicates an invalid range or mapping.
inline std::pair<std::vector<float>, std::vector<float>> renderReferenceStereo(const ReferenceLane& lane, double firstBeat, double lastBeat, unsigned rate,
                                          const std::function<double(double)>& beatToSeconds) {
    if (!(lastBeat > firstBeat) || rate == 0 || rate > 768000 || !beatToSeconds) return {};
    const auto frameAt = [&](double beat, int64_t& frame) {
        const double exact = beatToSeconds(beat) * rate;
        if (!std::isfinite(exact) || std::abs(exact) >= double(std::numeric_limits<int64_t>::max()) / 2.0) return false;
        frame = std::llround(exact);
        return true;
    };
    int64_t first = 0, last = 0;
    if (!frameAt(firstBeat, first) || !frameAt(lastBeat, last)
        || last <= first || last - first >= std::numeric_limits<int>::max()) return {};

    std::vector<float> output(size_t(last - first), 0.0f), rightOutput(size_t(last - first), 0.0f);
    if (std::any_of(lane.begin(), lane.end(), [](const auto& clip) { return clip.useAligned && clip.aligned; })) {
        auto selected = lane;
        for (auto& clip : selected) {
            if (!(clip.useAligned && clip.aligned)) continue;
            auto version = *clip.aligned;
            version.beat = clip.beat;
            version.fadeIn = clip.fadeIn;
            version.fadeOut = clip.fadeOut;
            version.curveIn = clip.curveIn;
            version.curveOut = clip.curveOut;
            version.muted = clip.muted;
            clip = std::move(version);
        }
        return renderReferenceStereo(selected, firstBeat, lastBeat, rate, beatToSeconds);
    }
    const auto shapes = referenceFadeEnvelopes(lane);
    for (size_t i = 0; i < lane.size(); ++i) {
        const auto& original = lane[i];
        const auto& shape = shapes[i];
        if (shape.start >= lastBeat || shape.end <= firstBeat || original.muted || !validReferenceClip(original)) continue;
        const auto clip = (shape.start == original.beat && shape.end == original.beat + original.beats)
            ? original : resizeReferenceClip(original, shape.start, shape.end);
        if (!validReferenceClip(clip)) return {};
        int64_t clipFirst = 0, clipLast = 0, fadeInEnd = 0, fadeOutStart = 0;
        if (!frameAt(clip.beat, clipFirst) || !frameAt(clip.beat + clip.beats, clipLast)
            || !frameAt(shape.inEnd, fadeInEnd) || !frameAt(shape.outStart, fadeOutStart)
            || clipLast < clipFirst || clipLast - clipFirst >= std::numeric_limits<int>::max()) return {};
        const auto begin = std::max(first, clipFirst), end = std::min(last, clipLast);
        if (begin >= end) continue;
        auto events = clip.events;
        for (auto& event : events) event.beat += clip.beat;
        auto rendered = clip.container
            ? renderReferenceStereo(events, clip.beat, clip.beat + clip.beats, rate, beatToSeconds)
            : timelineDetail::renderClipStereo(clip, int(clipLast - clipFirst), rate, beatToSeconds);
        if (rendered.first.empty()) return {};
        for (auto frame = begin; frame < end; ++frame) {
            double gain = 1;
            if (frame < fadeInEnd) gain *= bendReferenceFade(double(frame - clipFirst) / (fadeInEnd - clipFirst), shape.inCurve);
            if (frame >= fadeOutStart) gain *= 1 - bendReferenceFade(double(frame - fadeOutStart) / (clipLast - fadeOutStart), shape.outCurve);
            output[size_t(frame - first)] += float(gain) * rendered.first[size_t(frame - clipFirst)];
            rightOutput[size_t(frame - first)] += float(gain) * rendered.second[size_t(frame - clipFirst)];
        }
    }
    return {std::move(output), std::move(rightOutput)};
}

inline std::vector<float> renderReference(const ReferenceLane& lane, double firstBeat, double lastBeat, unsigned rate,
                                          const std::function<double(double)>& beatToSeconds) {
    return renderReferenceStereo(lane, firstBeat, lastBeat, rate, beatToSeconds).first;
}

} // namespace heaven::align
