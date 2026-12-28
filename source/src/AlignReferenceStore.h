#pragma once

#include "AlignTimeline.h"

#include <juce_data_structures/juce_data_structures.h>

#include <cmath>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace heaven::align {

// All operations run off the audio thread. The per-group lock protects manifest
// updates and PCM garbage collection across independently hosted instances.
class ReferenceStore {
public:
    static constexpr int maxAssetSamples() { return maxSamples; }
    struct Peer {
        juce::String id, label;
        ReferenceLane lane;
    };

    struct Snapshot {
        ReferenceLane shared;
        std::vector<Peer> peers;
    };

    explicit ReferenceStore(juce::File directory = {})
        : root(directory != juce::File{} ? std::move(directory)
            : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                .getChildFile("lil grass block/HEAVEN/Align References")) {}

    ~ReferenceStore() { setGroup({}); }

    static juce::String newId() { return juce::Uuid().toString(); }

    bool setGroup(juce::String token) {
        token = token.trim().toLowerCase();
        if (token.isNotEmpty() && !isId(token)) return false;
        std::lock_guard lock(mutex);
        if (token == group) return true;
        if (token.isNotEmpty() && !root.getChildFile(token).createDirectory().wasOk()) return false;
        if (group.isNotEmpty() && !locked([&](const juce::File& dir) {
            if (const auto file = peerFile(dir); file.existsAsFile() && !file.deleteFile()) return false;
            collectUnused(dir);
            return true;
        })) return false;
        group = std::move(token);
        publicationExpected = false;
        audioCache.clear();
        return true;
    }

    juce::String groupId() const {
        std::lock_guard lock(mutex);
        return group;
    }

    juce::String instanceId() const { return instance; }

    bool read(Snapshot& output) const {
        std::lock_guard lock(mutex);
        Snapshot next;
        if (!locked([&](const juce::File& dir) {
            const auto shared = sharedFile(dir);
            if (shared.existsAsFile() && !readManifest(dir, shared, next.shared)) return false;

            bool expired = false;
            for (const auto& file : dir.findChildFiles(juce::File::findFiles, false, "local-*.xml")) {
                if (!live(file)) {
                    expired |= file.deleteFile();
                    continue;
                }
                if (file == peerFile(dir)) continue;
                Peer peer;
                peer.id = file.getFileNameWithoutExtension().fromFirstOccurrenceOf("local-", false, false);
                if (readManifest(dir, file, peer.lane, &peer.label))
                    next.peers.push_back(std::move(peer));
            }
            if (expired) collectUnused(dir);
            return true;
        })) return false;
        output = std::move(next);
        return true;
    }

    bool editShared(const std::function<bool(ReferenceLane&)>& edit) {
        std::lock_guard lock(mutex);
        return locked([&](const juce::File& dir) {
            const auto shared = sharedFile(dir);
            ReferenceLane lane;
            if (shared.existsAsFile() && !readManifest(dir, shared, lane)) return false;
            if (!edit(lane)) return false;
            return writeManifest(dir, shared, lane, {});
        });
    }

    bool seedSharedIfMissing(const ReferenceLane& fallback) {
        std::lock_guard lock(mutex);
        return locked([&](const juce::File& dir) {
            const auto shared = sharedFile(dir);
            return shared.existsAsFile() || writeManifest(dir, shared, fallback, {});
        });
    }

    bool publishLocal(const ReferenceLane& lane, const juce::String& label = {}) {
        std::lock_guard lock(mutex);
        publicationExpected = !lane.empty();
        return locked([&](const juce::File& dir) {
            const auto file = peerFile(dir);
            if (lane.empty()) {
                if (file.existsAsFile() && !file.deleteFile()) return false;
                collectUnused(dir);
                return true;
            }
            return writeManifest(dir, file, lane, label);
        });
    }

    bool heartbeat() {
        std::lock_guard lock(mutex);
        return locked([&](const juce::File& dir) {
            const auto file = peerFile(dir);
            return file.existsAsFile() ? file.setLastModificationTime(juce::Time::getCurrentTime()) : !publicationExpected;
        });
    }

    static juce::ValueTree encodeLane(const ReferenceLane& lane, juce::Identifier type = "ReferenceLane") {
        juce::ValueTree tree(type);
        if (!encodeClips(tree, lane, [&](const std::string& key, const std::vector<float>& audio) {
            juce::MemoryOutputStream bytes;
            {
                juce::GZIPCompressorOutputStream zip(bytes, 3);
                if (!zip.write(audio.data(), audio.size() * sizeof(float))) return false;
            }
            juce::ValueTree entry("Audio");
            entry.setProperty("asset", juce::String(key), nullptr);
            entry.setProperty("count", static_cast<int>(audio.size()), nullptr);
            entry.setProperty("data", juce::Base64::toBase64(bytes.getData(), bytes.getDataSize()), nullptr);
            tree.appendChild(entry, nullptr);
            return true;
        })) return {};
        return tree;
    }

    static bool decodeLane(const juce::ValueTree& tree, ReferenceLane& lane) {
        if (!tree.isValid()) return false;
        std::unordered_map<std::string, Audio> audio;
        for (const auto& entry : tree) {
            if (!entry.hasType("Audio")) continue;
            const auto key = entry["asset"].toString();
            const auto count = int(entry["count"]);
            if (!isAssetKey(key) || count <= 0 || count > maxSamples) return false;
            juce::MemoryOutputStream encoded;
            if (!juce::Base64::convertFromBase64(encoded, entry["data"].toString())) return false;
            juce::MemoryInputStream compressed(encoded.getData(), encoded.getDataSize(), false);
            juce::GZIPDecompressorInputStream zip(&compressed, false);
            auto samples = std::make_shared<std::vector<float>>(size_t(count));
            const auto bytes = count * int(sizeof(float));
            char extra;
            if (zip.read(samples->data(), bytes) != bytes || zip.read(&extra, 1) != 0
                || assetKey(*samples) != key.toStdString()) return false;
            if (!audio.emplace(key.toStdString(), std::move(samples)).second) return false;
        }
        return decodeClips(tree, lane, [&](const juce::String& key) -> Audio {
            const auto found = audio.find(key.toStdString());
            return found == audio.end() ? Audio{} : found->second;
        });
    }

    template <class IdentifyAudio>
    static juce::ValueTree encodeProjectLane(const ReferenceLane& lane, juce::Identifier type, IdentifyAudio identify) {
        juce::ValueTree tree(type);
        if (!encodeClips(tree, lane, [](const auto&, const auto&) { return true; }, identify)) return {};
        return tree;
    }

    template <class LoadAudio>
    static bool decodeProjectLane(const juce::ValueTree& tree, ReferenceLane& lane, LoadAudio load) {
        return decodeClips(tree, lane, load);
    }

private:
    using Audio = std::shared_ptr<const std::vector<float>>;
    static constexpr int maxSamples = 120 * 384000;
    static constexpr juce::int64 peerLeaseMs = 30000;

    static bool isId(const juce::String& s) {
        return s.length() == 32 && s.containsOnly("0123456789abcdef");
    }

    static bool isAssetKey(const juce::String& s) {
        return s.isNotEmpty() && s.length() <= 16 && s.containsOnly("0123456789abcdef");
    }

    static std::string assetKey(const std::vector<float>& samples) {
        uint64_t hash = 14695981039346656037ull;
        const auto* data = reinterpret_cast<const unsigned char*>(samples.data());
        for (size_t i = 0; i < samples.size() * sizeof(float); ++i)
            hash = (hash ^ data[i]) * 1099511628211ull;
        return juce::String::toHexString(static_cast<juce::int64>(hash)).toStdString();
    }

    static bool validClip(const ReferenceClip& clip) {
        return validReferenceClip(clip) && (clip.container || (clip.sampleRate >= 8000 && clip.sampleRate <= 384000
            && clip.samples && clip.samples->size() <= size_t(maxSamples))) && clip.sourceWarp.size() <= 20000 && clip.backingWarp.size() <= 20002;
    }

    struct IdentifyByContent {
        std::string operator()(const Audio& audio) const { return assetKey(*audio); }
    };

    template <class StoreAudio, class IdentifyAudio = IdentifyByContent>
    static bool encodeClips(juce::ValueTree& tree, const ReferenceLane& lane, StoreAudio store,
                            IdentifyAudio identify = {}, int depth = 0,
                            std::unordered_set<std::string>* sharedWritten = nullptr) {
        std::vector<const ReferenceClip*> clips;
        clips.reserve(lane.size());
        std::unordered_set<std::string> ids;
        for (const auto& clip : lane) {
            if (!validClip(clip) || !ids.insert(clip.id).second) return false;
            clips.push_back(&clip);
        }
        std::sort(clips.begin(), clips.end(), [](auto a, auto b) { return a->beat < b->beat; });
        for (size_t i = 1; i < clips.size(); ++i)
            if (clips[i - 1]->beat + clips[i - 1]->beats > clips[i]->beat + 1e-8) return false;

        std::unordered_map<const std::vector<float>*, std::string> keys;
        std::unordered_set<std::string> ownWritten;
        auto& written = sharedWritten ? *sharedWritten : ownWritten;
        for (const auto* entry : clips) {
            const auto& clip = *entry;
            juce::ValueTree item("Clip");
            item.setProperty("id", juce::String(clip.id), nullptr);
            if (clip.samples) {
                auto& key = keys[clip.samples.get()];
                if (key.empty()) key = identify(clip.samples);
                if (key.empty()) return false;
                if (written.insert(key).second && !store(key, *clip.samples)) return false;
                item.setProperty("asset", juce::String(key), nullptr);
            }
            if (clip.rightSamples) {
                auto& rightKey = keys[clip.rightSamples.get()];
                if (rightKey.empty()) rightKey = identify(clip.rightSamples);
                if (rightKey.empty()) return false;
                if (written.insert(rightKey).second && !store(rightKey, *clip.rightSamples)) return false;
                item.setProperty("rightAsset", juce::String(rightKey), nullptr);
            }
            item.setProperty("beat", clip.beat, nullptr);
            item.setProperty("beats", clip.beats, nullptr);
            item.setProperty("offset", clip.sourceOffset, nullptr);
            item.setProperty("duration", clip.sourceDuration, nullptr);
            item.setProperty("rate", int(clip.sampleRate), nullptr);
            item.setProperty("container", clip.container, nullptr);
            item.setProperty("fadeIn", clip.fadeIn, nullptr);
            item.setProperty("fadeOut", clip.fadeOut, nullptr);
            item.setProperty("curveIn", clip.curveIn, nullptr);
            item.setProperty("curveOut", clip.curveOut, nullptr);
            item.setProperty("muted", clip.muted, nullptr);
            if (clip.versionOverride) item.setProperty("version", clip.useAligned, nullptr);
            if (clip.tunedForAlignment) item.setProperty("tunedForAlignment", true, nullptr);
            if (clip.tuneOnly) item.setProperty("tuneOnly", true, nullptr);
            if (clip.aligned) {
                if (depth >= 2) return false;
                juce::ValueTree version("Aligned");
                version.setProperty("active", clip.useAligned, nullptr);
                if (!clip.versionOverride) version.setProperty("inherits", true, nullptr);
                if (!encodeClips(version, {*clip.aligned}, store, identify, depth + 1, &written)) return false;
                item.appendChild(version, nullptr);
            }
            if (!clip.events.empty()) {
                if (depth != 0 || !clip.container) return false;
                juce::ValueTree events("Events");
                if (!encodeClips(events, clip.events, store, identify, depth + 1, &written)) return false;
                item.appendChild(events, nullptr);
            }
            const auto writeWarp = [&](const auto& warp, const char* type) {
                for (const auto& [beat, second] : warp) {
                    juce::ValueTree knot(type);
                    knot.setProperty("beat", beat, nullptr);
                    knot.setProperty("second", second, nullptr);
                    item.appendChild(knot, nullptr);
                }
            };
            writeWarp(clip.sourceWarp, "Warp");
            writeWarp(clip.backingWarp, "BackingWarp");
            tree.appendChild(item, nullptr);
        }
        return true;
    }

    template <class LoadAudio>
    static bool decodeClips(const juce::ValueTree& tree, ReferenceLane& output, LoadAudio load, int depth = 0) {
        ReferenceLane next;
        std::unordered_set<std::string> ids;
        for (const auto& item : tree) {
            if (!item.hasType("Clip")) continue;
            const auto key = item["asset"].toString();
            if (item.hasProperty("asset") && !isAssetKey(key)) return false;
            ReferenceClip clip;
            clip.id = item["id"].toString().toStdString();
            clip.beat = double(item["beat"]);
            clip.beats = double(item["beats"]);
            clip.sourceOffset = double(item["offset"]);
            clip.sourceDuration = double(item["duration"]);
            clip.sampleRate = unsigned(int(item["rate"]));
            if (item.hasProperty("asset") && !(clip.samples = load(key))) return false;
            if (item.hasProperty("rightAsset")) {
                const auto rightKey = item["rightAsset"].toString();
                if (!isAssetKey(rightKey) || !(clip.rightSamples = load(rightKey))) return false;
            }
            clip.container = bool(item.getProperty("container", false));
            clip.fadeIn = double(item.getProperty("fadeIn", -1.0));
            clip.fadeOut = double(item.getProperty("fadeOut", -1.0));
            clip.curveIn = double(item.getProperty("curveIn", 0.0));
            clip.curveOut = double(item.getProperty("curveOut", 0.0));
            clip.muted = bool(item.getProperty("muted", false));
            clip.versionOverride = item.hasProperty("version");
            clip.useAligned = bool(item.getProperty("version", false));
            clip.tunedForAlignment = bool(item.getProperty("tunedForAlignment", false));
            clip.tuneOnly = bool(item.getProperty("tuneOnly", false));
            if (item.getNumChildren() > 40004) return false;
            for (const auto& knot : item) {
                if (knot.hasType("Aligned")) {
                    ReferenceLane version;
                    if (depth >= 2 || clip.aligned || !decodeClips(knot, version, load, depth + 1)
                        || version.size() != 1 || version.front().aligned) return false;
                    clip.aligned = std::make_shared<ReferenceClip>(std::move(version.front()));
                    // Legacy clips already made their own Original/Aligned selection.
                    if (!item.hasProperty("version")) {
                        clip.versionOverride = !knot.hasProperty("inherits");
                        clip.useAligned = bool(knot.getProperty("active", false));
                    }
                    continue;
                }
                if (knot.hasType("Events")) {
                    if (depth != 0 || !clip.container || !clip.events.empty()
                        || !decodeClips(knot, clip.events, load, depth + 1)) return false;
                    continue;
                }
                if ((!knot.hasType("Warp") && !knot.hasType("BackingWarp"))
                    || !knot.hasProperty("beat") || !knot.hasProperty("second")) return false;
                auto& warp = knot.hasType("Warp") ? clip.sourceWarp : clip.backingWarp;
                warp.emplace_back(double(knot["beat"]), double(knot["second"]));
            }
            if (!validClip(clip) || !ids.insert(clip.id).second) return false;
            next.push_back(std::move(clip));
        }
        std::sort(next.begin(), next.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
        for (size_t i = 1; i < next.size(); ++i)
            if (next[i - 1].beat + next[i - 1].beats > next[i].beat + 1e-8) return false;
        output = std::move(next);
        return true;
    }

    bool locked(const std::function<bool(const juce::File&)>& operation) const {
        if (group.isEmpty()) return false;
        const auto dir = root.getChildFile(group);
#if JUCE_WINDOWS
        // JUCE opens output streams with GENERIC_WRITE and FILE_SHARE_READ.
        // Holding this file open excludes other writers and releases on process exit.
        // A filesystem lock also works when a host isolates its plugin processes.
        const auto lockFile = dir.getChildFile("writer.lock");
        const auto started = juce::Time::getMillisecondCounter();
        do {
            if (auto lock = lockFile.createOutputStream()) return operation(dir);
            juce::Thread::sleep(5);
        } while (juce::Time::getMillisecondCounter() - started < 500);
        return false;
#else
        // POSIX file locks are process-wide. Also serialize callers in this module.
        static std::mutex processMutex;
        std::lock_guard serial(processMutex);
        juce::InterProcessLock lock("heaven-align-" + juce::String::toHexString(dir.getFullPathName().hashCode64()));
        if (!lock.enter(500)) return false;
        return operation(dir);
#endif
    }

    juce::File peerFile(const juce::File& dir) const { return dir.getChildFile("local-" + instance + ".xml"); }
    static juce::File sharedFile(const juce::File& dir) { return dir.getChildFile("shared.xml"); }

    static bool live(const juce::File& file) {
        return juce::Time::currentTimeMillis() - file.getLastModificationTime().toMilliseconds() <= peerLeaseMs;
    }

    static juce::ValueTree loadManifest(const juce::File& file) {
        if (const auto xml = juce::XmlDocument::parse(file)) {
            const auto tree = juce::ValueTree::fromXml(*xml);
            if (tree.hasType("Lane")) return tree;
        }
        return {};
    }

    bool readManifest(const juce::File& dir, const juce::File& file, ReferenceLane& lane, juce::String* label = nullptr) const {
        const auto tree = loadManifest(file);
        if (!tree.isValid()) return false;
        if (label) *label = tree["label"].toString();
        return decodeClips(tree, lane, [&](const juce::String& key) -> Audio {
            auto& cached = audioCache[key.toStdString()];
            if (auto audio = cached.lock()) return audio;
            const auto pcm = dir.getChildFile(key + ".pcm");
            const auto bytes = pcm.getSize();
            constexpr auto sampleBytes = juce::int64(sizeof(float));
            if (bytes <= 0 || bytes % sampleBytes || bytes > juce::int64(maxSamples) * sampleBytes) return {};
            auto stream = pcm.createInputStream();
            if (!stream) return {};
            auto samples = std::make_shared<std::vector<float>>(size_t(bytes / sizeof(float)));
            if (stream->read(samples->data(), int(bytes)) != bytes || assetKey(*samples) != key.toStdString()) return {};
            cached = samples;
            return samples;
        });
    }

    bool writeManifest(const juce::File& dir, const juce::File& file, const ReferenceLane& lane, const juce::String& label) {
        juce::ValueTree tree("Lane");
        tree.setProperty("label", label, nullptr);
        const auto ok = encodeClips(tree, lane, [&](const std::string& key, const std::vector<float>& audio) {
            const auto pcm = dir.getChildFile(juce::String(key) + ".pcm");
            const auto bytes = audio.size() * sizeof(float);
            if (pcm.existsAsFile()) return pcm.getSize() == juce::int64(bytes);
            return replaceFile(pcm, [&](juce::OutputStream& out) { return out.write(audio.data(), bytes); });
        }) && replaceFile(file, [&](juce::OutputStream& out) {
            tree.createXml()->writeTo(out);
            return true;
        });
        collectUnused(dir);
        return ok;
    }

    template <class Write>
    static bool replaceFile(const juce::File& file, Write write) {
        // The group lock reserves this staging path. A short name keeps peer
        // manifests writable even when the host gives us a long data path.
        juce::TemporaryFile staged(file, file.getSiblingFile("write.tmp"));
        if (!staged.deleteTemporaryFile()) return false;
        {
            auto stream = staged.getFile().createOutputStream();
            if (!stream || !write(*stream)) return false;
            stream->flush();
            if (stream->getStatus().failed()) return false;
        }
        return staged.overwriteTargetFileWithTemporary();
    }

    void collectUnused(const juce::File& dir) const {
        std::unordered_set<std::string> used;
        for (const auto& manifest : dir.findChildFiles(juce::File::findFiles, false, "*.xml")) {
            const auto tree = loadManifest(manifest);
            if (!tree.isValid()) return; // A damaged manifest may still reference its PCM.
            std::function<void(const juce::ValueTree&)> collect = [&](const juce::ValueTree& node) {
                if (node.hasType("Clip")) {
                    if (node.hasProperty("asset")) used.insert(node["asset"].toString().toStdString());
                    if (node.hasProperty("rightAsset")) used.insert(node["rightAsset"].toString().toStdString());
                }
                for (const auto& child : node) collect(child);
            };
            collect(tree);
        }
        for (const auto& asset : dir.findChildFiles(juce::File::findFiles, false, "*.pcm")) {
            const auto key = asset.getFileNameWithoutExtension();
            if (isAssetKey(key) && !used.contains(key.toStdString()) && asset.deleteFile())
                audioCache.erase(key.toStdString());
        }
    }

    juce::File root;
    mutable std::mutex mutex;
    juce::String group;
    const juce::String instance = newId();
    bool publicationExpected = false;
    mutable std::unordered_map<std::string, std::weak_ptr<const std::vector<float>>> audioCache;
};

} // namespace heaven::align
