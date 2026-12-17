#pragma once
#include "AlignEngine.h"
#include <memory>
#include <numeric>

namespace heaven::ara {
using namespace heaven::align;

constexpr auto maxFrames = 20'000'000;
struct Audio {
    double rate = 0;
    uint64_t fingerprint = 0;
    std::vector<float> left, right;
    float sample(int channel, double seconds) const noexcept {
        const auto& data = channel == 0 || right.empty() ? left : right;
        const double frame = seconds * rate;
        if (!(frame >= 0 && frame < double(data.size()))) return 0;
        const auto index = size_t(frame);
        return std::lerp(data[index], data[std::min(index + 1, data.size() - 1)], float(frame - index));
    }
};

// Archive payload is shared by aligned and linked-guide PCM. The ARA
// document controller supplies the persistent object IDs and mapping.
template<typename Output>
bool writeAudio(Output& out, const Audio& audio) {
    return out.writeDouble(audio.rate) && out.writeInt64(int64_t(audio.left.size()))
        && out.writeBool(!audio.right.empty())
        && out.write(audio.left.data(), audio.left.size() * sizeof(float))
        && (audio.right.empty() || out.write(audio.right.data(), audio.right.size() * sizeof(float)));
}

template<typename Input>
std::shared_ptr<Audio> readAudio(Input& in, double duration) {
    auto audio = std::make_shared<Audio>();
    audio->rate = in.readDouble();
    const auto frames = in.readInt64();
    const bool stereo = in.readBool();
    if (!(audio->rate >= 8000 && audio->rate <= 384000) || frames < 1 || frames > maxFrames
        || !std::isfinite(duration) || std::abs(double(frames) / audio->rate - duration) > 1.0 / audio->rate) return {};
    audio->left.resize(size_t(frames));
    if (stereo) audio->right.resize(size_t(frames));
    const auto bytes = int(frames * sizeof(float));
    if (in.read(audio->left.data(), bytes) != bytes
        || (stereo && in.read(audio->right.data(), bytes) != bytes)) return {};
    const auto finite = [](const auto& channel) {
        return std::all_of(channel.begin(), channel.end(), [](float value) { return std::isfinite(value); });
    };
    return finite(audio->left) && finite(audio->right) ? audio : nullptr;
}

struct Mapping {
    double start = 0, duration = 0, sourceStart = 0, sourceDuration = 0;
    bool operator==(const Mapping&) const = default;
    bool straight() const {
        return std::isfinite(start) && std::isfinite(duration) && std::isfinite(sourceStart)
            && sourceStart >= 0 && duration > 0 && std::abs(duration - sourceDuration) < 0.00001;
    }
};
inline double energy(const std::vector<float>& audio) {
    return std::inner_product(audio.begin(), audio.end(), audio.begin(), 0.0);
}
template<typename Clip>
inline std::shared_ptr<const Audio> alignClip(const Clip& guide, const Clip& dub, const std::atomic<bool>& cancel) {
    if (!guide.canAlign || !dub.canAlign || !guide.audio || !dub.audio) return {};
    auto rate = unsigned(dub.audio->rate);
    const auto frames = dub.range.duration * rate;
    if (!(frames >= rate * 0.05 && frames <= maxFrames)) return {};
    const auto fullCount = size_t(std::llround(frames));
    const auto overlapStart = std::max(dub.range.start, guide.range.start);
    const auto overlapEnd = std::min(dub.range.start + dub.range.duration, guide.range.start + guide.range.duration);
    if (overlapEnd - overlapStart < 0.05) return {};
    const auto first = size_t(std::clamp(int64_t(std::llround((overlapStart - dub.range.start) * rate)), int64_t(0), int64_t(fullCount)));
    const auto last = size_t(std::clamp(int64_t(std::llround((overlapEnd - dub.range.start) * rate)), int64_t(first), int64_t(fullCount)));
    const auto count = last - first;
    if (count < rate * 0.05) return {};
    std::vector<float> guideLeft(count), guideRight(count), left(count), right(count);
    for (size_t i = 0; i < count; ++i) {
        if (cancel.load(std::memory_order_relaxed)) return {};
        const double offset = double(first + i) / rate;
        const double guideOffset = dub.range.start + offset - guide.range.start;
        if (guideOffset >= 0 && guideOffset < guide.range.duration) {
            guideLeft[i] = guide.audio->sample(0, guide.range.sourceStart + guideOffset);
            guideRight[i] = guide.audio->sample(1, guide.range.sourceStart + guideOffset);
        }
        left[i] = dub.audio->sample(0, dub.range.sourceStart + offset);
        right[i] = dub.audio->sample(1, dub.range.sourceStart + offset);
    }
    const auto& reference = energy(guideLeft) >= energy(guideRight) ? guideLeft : guideRight;
    const bool useRight = energy(right) > energy(left);
    const auto& primary = useRight ? right : left;
    if (energy(reference) < 1e-8 || energy(primary) < 1e-8) return {};
    Settings settings;
    auto ga = analyze(reference, rate, rangeHz(settings.guideRange), false);
    auto da = analyze(primary, rate, rangeHz(settings.dubRange), false);
    std::vector<float> map;
    auto output = std::make_shared<Audio>();
    output->rate = rate;
    auto& main = useRight ? output->right : output->left;
    auto& linked = useRight ? output->left : output->right;
    if (!timeMap(ga, da, settings, map, &cancel) || map.empty()
        || !wsola(primary, map, ga.hop, count, rate, settings.renderQuality, main, &cancel,
                  useRight ? &left : &right, &linked)) return {};
    auto composite = [&](std::vector<float>& rendered, int channel) {
        rendered.resize(count);
        std::vector<float> full(fullCount);
        const auto fade = std::min<size_t>(count / 2, size_t(rate * 0.005));
        for (size_t i = 0; i < full.size(); ++i) {
            const float original = dub.audio->sample(channel, dub.range.sourceStart + double(i) / rate);
            full[i] = original;
            if (i >= first && i < last) {
                const auto relative = i - first;
                float mix = 1.0f;
                if (first != 0 && relative < fade) mix = float(relative) / float(fade);
                if (last != fullCount && count - relative <= fade)
                    mix = std::min(mix, float(count - relative - 1) / float(fade));
                full[i] = std::lerp(original, rendered[relative], mix);
            }
        }
        rendered = std::move(full);
    };
    composite(output->left, 0);
    if (dub.audio->right.empty()) output->right.clear();
    else composite(output->right, 1);
    return output;
}

}
