#pragma once

#include <juce_core/juce_core.h>
#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

namespace vocalstack::hostAlign {

using Audio = std::shared_ptr<const std::vector<float>>;
inline constexpr auto projectTag = "HeavenAudioProject";
inline constexpr uint32_t tailVersion = 1;
inline constexpr size_t maxStateBytes = (std::numeric_limits<int>::max)();
inline constexpr size_t assetHeaderSize = 12;
inline constexpr size_t maxAssetSamples = (maxStateBytes - assetHeaderSize) / sizeof(float);

// Trailing data after the binary XML terminator: version, asset count, then
// [sample count, checksum, IEEE float32 PCM] per asset. Asset IDs are one-based
// hexadecimal indices. Every integer and PCM sample is little-endian.
inline uint64_t checksum(const unsigned char* data, size_t size) {
    uint64_t hash = 14695981039346656037ull;
    for (; size >= 8; size -= 8, data += 8)
        hash = (hash ^ juce::ByteOrder::littleEndianInt64(data)) * 1099511628211ull;
    if (size != 0) hash = (hash ^ juce::ByteOrder::littleEndianInt(data)) * 1099511628211ull;
    return hash;
}

inline void writeLittle(unsigned char* destination, uint32_t value) {
    value = juce::ByteOrder::swapIfBigEndian(value);
    std::memcpy(destination, &value, sizeof(value));
}

class Writer {
public:
    juce::String add(const Audio& audio) {
        if (!audio || audio->empty() || audio->size() > maxAssetSamples) return {};
        const auto [entry, added] = indices.try_emplace(audio.get(), assets.size() + 1);
        if (added) assets.push_back(audio);
        return juce::String::toHexString(static_cast<juce::int64>(entry->second));
    }

    bool empty() const { return assets.empty(); }

    bool appendTo(juce::MemoryBlock& binary) const {
        auto total = binary.getSize();
        if (total > maxStateBytes - 8) return false;
        total += 8;
        for (const auto& audio : assets) {
            const auto bytes = assetHeaderSize + audio->size() * sizeof(float);
            if (bytes > maxStateBytes - total) return false;
            total += bytes;
        }
        const auto start = binary.getSize();
        binary.setSize(total);
        auto* output = static_cast<unsigned char*>(binary.getData()) + start;
        writeLittle(output, tailVersion);
        writeLittle(output + 4, static_cast<uint32_t>(assets.size()));
        output += 8;
        for (const auto& audio : assets) {
            const auto count = static_cast<uint32_t>(audio->size());
            const auto bytes = count * sizeof(float);
            writeLittle(output, count);
            auto* pcm = output + assetHeaderSize;
            if (juce::ByteOrder::isBigEndian()) {
                for (size_t i = 0; i < count; ++i) {
                    uint32_t bits;
                    std::memcpy(&bits, audio->data() + i, sizeof(bits));
                    writeLittle(pcm + i * sizeof(float), bits);
                }
            } else {
                std::memcpy(pcm, audio->data(), bytes);
            }
            const auto sum = checksum(pcm, bytes);
            writeLittle(output + 4, static_cast<uint32_t>(sum));
            writeLittle(output + 8, static_cast<uint32_t>(sum >> 32));
            output = pcm + bytes;
        }
        return true;
    }

private:
    std::unordered_map<const std::vector<float>*, size_t> indices;
    std::vector<Audio> assets;
};

class Reader {
public:
    bool open(const void* data, size_t size) {
        if (size < 9) return false;
        const auto* begin = static_cast<const unsigned char*>(data);
        const auto xmlSize = juce::ByteOrder::littleEndianInt(begin + 4);
        if (xmlSize == 0 || xmlSize > size - 9 || begin[8 + xmlSize] != 0) return false;
        auto* cursor = begin + 9 + xmlSize;
        const auto* end = begin + size;
        if (end - cursor < 8 || juce::ByteOrder::littleEndianInt(cursor) != tailVersion) return false;
        const auto count = juce::ByteOrder::littleEndianInt(cursor + 4);
        cursor += 8;
        if (count == 0 || count > size_t(end - cursor) / (assetHeaderSize + sizeof(float))) return false;
        for (uint32_t i = 0; i < count; ++i) {
            if (size_t(end - cursor) < assetHeaderSize) return false;
            const auto samples = juce::ByteOrder::littleEndianInt(cursor);
            const auto sum = juce::ByteOrder::littleEndianInt64(cursor + 4);
            cursor += assetHeaderSize;
            if (samples == 0 || samples > maxAssetSamples || samples > size_t(end - cursor) / sizeof(float)) return false;
            assets.push_back({cursor, samples, sum, {}});
            cursor += samples * sizeof(float);
        }
        return cursor == end;
    }

    Audio get(const juce::String& key) {
        if (key.isEmpty() || key.length() > 8) return {};
        const auto id = static_cast<uint32_t>(key.getHexValue32());
        if (id == 0 || id > assets.size() || key != juce::String::toHexString(static_cast<juce::int64>(id))) return {};
        auto& asset = assets[id - 1];
        if (asset.decoded) return asset.decoded;
        const auto bytes = asset.count * sizeof(float);
        if (checksum(asset.pcm, bytes) != asset.sum) return {};
        auto samples = std::make_shared<std::vector<float>>(asset.count);
        if (juce::ByteOrder::isBigEndian()) {
            for (size_t i = 0; i < asset.count; ++i) {
                const auto bits = juce::ByteOrder::littleEndianInt(asset.pcm + i * sizeof(float));
                std::memcpy(samples->data() + i, &bits, sizeof(bits));
            }
        } else {
            std::memcpy(samples->data(), asset.pcm, bytes);
        }
        return asset.decoded = std::move(samples);
    }

    bool allUsed() const {
        return std::all_of(assets.begin(), assets.end(), [](const auto& asset) { return bool(asset.decoded); });
    }

private:
    struct Asset {
        const unsigned char* pcm;
        size_t count;
        uint64_t sum;
        Audio decoded;
    };
    std::vector<Asset> assets;
};

} // namespace vocalstack::hostAlign
