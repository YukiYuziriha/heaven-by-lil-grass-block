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
};

using ReferenceLane = std::vector<ReferenceClip>;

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

inline bool validReferenceClip(const ReferenceClip& clip) {
    if (clip.id.empty() || !clip.samples || clip.samples->empty() || clip.sampleRate == 0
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
    return true;
}

// Keep the intersection in timeline coordinates and refer to the same underlying recording.
inline ReferenceClip referenceSlice(const ReferenceClip& clip, double firstBeat, double lastBeat) {
    const double first = std::max(firstBeat, clip.beat);
    const double last = std::min(lastBeat, clip.beat + clip.beats);
    if (!(last > first)) return {};
    const double left = first - clip.beat, right = last - clip.beat;
    ReferenceClip result{clip.id, first, last - first, sourceSecondsAt(clip, left), 0.0, clip.sampleRate, clip.samples};
    result.sourceDuration = sourceSecondsAt(clip, right) - result.sourceOffset;
    for (const auto& [beat, seconds] : clip.sourceWarp)
        if (beat > left && beat < right) result.sourceWarp.emplace_back(beat - left, seconds);
    return result;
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

namespace timelineDetail {

struct ClipInput {
    const ReferenceClip& clip;
    unsigned rate;
    int start = 0;
    int length = 0;

    float operator[](int i) const { return sample(i); }

    float sample(int i) const {
        const auto& data = *clip.samples;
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
inline std::vector<float> renderClip(const ReferenceClip& clip, int frames, unsigned rate,
                                    const std::function<double(double)>& beatToSeconds) {
    const auto clipTime = beatToSeconds(clip.beat);
    const auto duration = beatToSeconds(clip.beat + clip.beats) - clipTime;
    const double sourceFrames = clip.sourceDuration * rate;
    if (!(sourceFrames > 0.0 && sourceFrames < std::numeric_limits<int>::max() / 2.0)) return {};
    ClipInput input{clip, rate, 0, std::max(1, int(std::round(sourceFrames)))};
    std::vector<float> output(size_t(frames), 0.0f);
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
        for (int i = 0; i < frames; ++i) output[size_t(i)] = input.sample(i);
        return output;
    }

    struct MonoInput {
        ClipInput channel;
        const ClipInput& operator[](int) const { return channel; }
    };
    // Signalsmith needs lookahead only while generating this offline buffer.
    signalsmith::stretch::SignalsmithStretch<float> stretch(0);
    const int window = std::max(16, std::min(int(rate / 10), std::min(input.length, frames)));
    stretch.configure(1, window, std::max(4, window * 2 / 5));
    const int latency = stretch.outputLatency(), lookahead = stretch.inputLatency();
    int consumed = lookahead + position(latency);
    if (consumed == lookahead) ++consumed;
    stretch.outputSeek(MonoInput{input}, consumed);
    for (int frame = 0; frame < frames;) {
        const int count = std::min(block, frames - frame);
        const int next = std::max(consumed, lookahead + position(int64_t(frame) + count + latency));
        auto view = input;
        view.start = consumed;
        float* out[] = {output.data() + frame};
        stretch.process(MonoInput{view}, next - consumed, out, count);
        consumed = next;
        frame += count;
    }
    return output;
}

} // namespace timelineDetail

// beatToSeconds must provide the project tempo map at every requested beat.
// Call off the audio thread. An empty result indicates an invalid range or mapping.
inline std::vector<float> renderReference(const ReferenceLane& lane, double firstBeat, double lastBeat, unsigned rate,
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

    std::vector<float> output(size_t(last - first), 0.0f);
    for (const auto& clip : lane) {
        if (clip.beat >= lastBeat || clip.beat + clip.beats <= firstBeat || !validReferenceClip(clip)) continue;
        int64_t clipFirst = 0, clipLast = 0;
        if (!frameAt(clip.beat, clipFirst) || !frameAt(clip.beat + clip.beats, clipLast)
            || clipLast < clipFirst || clipLast - clipFirst >= std::numeric_limits<int>::max()) return {};
        const auto begin = std::max(first, clipFirst), end = std::min(last, clipLast);
        if (begin >= end) continue;
        auto rendered = timelineDetail::renderClip(clip, int(clipLast - clipFirst), rate, beatToSeconds);
        if (rendered.empty()) return {};
        std::copy_n(rendered.data() + (begin - clipFirst), end - begin, output.data() + (begin - first));
    }
    return output;
}

} // namespace heaven::align
