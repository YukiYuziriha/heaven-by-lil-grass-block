#include "ARAAlignRender.h"
#include <iostream>
#include <cstring>

using namespace heaven::ara;

namespace {
struct Clip {
    Mapping range;
    std::shared_ptr<const Audio> audio;
    bool canAlign = true;
};

struct MemoryArchive {
    std::vector<uint8_t> bytes;
    size_t position = 0;
    bool write(const void* data, size_t count) {
        const auto* begin = static_cast<const uint8_t*>(data);
        bytes.insert(bytes.end(), begin, begin + count);
        return true;
    }
    template<typename T> bool writeValue(T value) { return write(&value, sizeof(value)); }
    bool writeDouble(double value) { return writeValue(value); }
    bool writeInt64(int64_t value) { return writeValue(value); }
    bool writeBool(bool value) { return writeValue(uint8_t(value)); }
    int read(void* data, int count) {
        count = std::min(count, int(bytes.size() - position));
        std::memcpy(data, bytes.data() + position, size_t(count));
        position += size_t(count);
        return count;
    }
    template<typename T> T readValue() {
        T value {};
        read(&value, sizeof(value));
        return value;
    }
    double readDouble() { return readValue<double>(); }
    int64_t readInt64() { return readValue<int64_t>(); }
    bool readBool() { return readValue<uint8_t>() != 0; }
};
bool check(bool condition, const char* message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}
std::shared_ptr<Audio> fixture() {
    auto audio = std::make_shared<Audio>();
    audio->rate = 8000;
    audio->left.resize(12000);
    audio->right.resize(12000);
    for (size_t i = 0; i < audio->left.size(); ++i) {
        const double time = double(i) / audio->rate;
        const double envelope = 0.15 + 0.6 * std::pow(std::sin(19.0 * time), 4.0);
        const auto sample = float(envelope * std::sin(2.0 * 3.141592653589793 * (140.0 + 60.0 * time) * time));
        audio->left[i] = sample;
        audio->right[i] = sample * 0.5f;
    }
    return audio;
}
}

int main() {
    bool passed = true;
    Audio interpolated;
    interpolated.rate = 2;
    interpolated.left = {0, 1, 0};
    interpolated.right = {0, -1, 0};
    passed &= check(interpolated.sample(0, 0.25) == 0.5f, "fractional sample interpolation");
    passed &= check(interpolated.sample(1, 0.25) == -0.5f, "stereo sample interpolation");
    passed &= check(interpolated.sample(0, -0.1) == 0 && interpolated.sample(0, 1.5) == 0,
                    "out-of-range audio is silent");
    passed &= check(Mapping{3, 0.8, 0.1, 0.8}.straight() && !Mapping{3, 0.8, 0.1, 0.4}.straight(),
                    "straight versus stretched mapping");

    auto source = fixture();
    const Clip dub{{2.0, 0.9, 0.2, 0.9}, source};
    const Clip guide{{2.2, 0.5, 0.4, 0.5}, source};
    std::atomic<bool> cancel{false};
    const auto rendered = alignClip(guide, dub, cancel);
    passed &= check(rendered && rendered->left.size() == 7200 && rendered->right.size() == 7200,
                    "render preserves full trimmed target length and stereo channels");
    if (rendered) {
        const auto outside = [&](size_t i) {
            const auto time = dub.range.sourceStart + double(i) / source->rate;
            return rendered->left[i] == source->sample(0, time) && rendered->right[i] == source->sample(1, time);
        };
        passed &= check(outside(0) && outside(1599) && outside(5601) && outside(7199),
                        "original target is preserved outside guide overlap");
        bool finite = true;
        double channelError = 0;
        for (size_t i = 0; i < rendered->left.size(); ++i) {
            finite &= std::isfinite(rendered->left[i]) && std::isfinite(rendered->right[i]);
            channelError += std::abs(rendered->right[i] - 0.5f * rendered->left[i]);
        }
        passed &= check(finite && channelError < 0.001, "linked stereo mapping preserves channel relationship");
        passed &= check(energy(rendered->left) > 1, "identity timing retains audible content");
        MemoryArchive archive;
        passed &= check(writeAudio(archive, *rendered), "write aligned PCM archive");
        auto restored = readAudio(archive, dub.range.duration);
        passed &= check(restored && restored->rate == rendered->rate && restored->left == rendered->left
                        && restored->right == rendered->right, "archive PCM round-trips exactly");
        archive.bytes.pop_back();
        archive.position = 0;
        passed &= check(!readAudio(archive, dub.range.duration), "truncated archive is rejected");
    }
    auto disjoint = guide;
    disjoint.range.start = 7;
    passed &= check(!alignClip(disjoint, dub, cancel), "unalignable disjoint regions");
    cancel.store(true);
    passed &= check(!alignClip(guide, dub, cancel), "cancelled render is rejected");
    if (passed) std::cout << "ARA render mapping regression passed\n";
    return passed ? 0 : 1;
}
