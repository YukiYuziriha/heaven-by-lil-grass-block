#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "ARAAlignRender.h"
#include "PluginProcessor.h"

#include <thread>
#include <atomic>
#include <optional>
#include <bit>
#include <numeric>

namespace heaven::ara {
using namespace juce;
using namespace heaven::align;

static Mapping mapping(const ARAPlaybackRegion& region) {
    return { region.getStartInPlaybackTime(), region.getDurationInPlaybackTime(),
             region.getStartInAudioModificationTime(), region.getDurationInAudioModificationTime() };
}

struct Render {
    Mapping range;
    std::shared_ptr<const Audio> pcm;
    uint64_t sourceFingerprint = 0, contextFingerprint = 0;
    double sourceRate = 0;
};
class Context final : public ARAMusicalContext {
public:
    using ARAMusicalContext::ARAMusicalContext;
    TempoMap tempo;
    uint64_t fingerprint = 0;
    void refresh() noexcept {
        try {
            TempoMap map;
            uint64_t hash = 14695981039346656037ull;
            ARA::PlugIn::HostContentReader<ARA::kARAContentTypeTempoEntries> reader(this);
            if (reader && reader.getEventCount() >= 2 && size_t(reader.getEventCount()) <= TempoMap::maxPoints) {
                for (int i = 0; i < reader.getEventCount(); ++i) {
                    const auto point = reader.getDataForEvent(i);
                    const int before = i == reader.getEventCount() - 1 ? i - 1 : i;
                    const auto a = reader.getDataForEvent(before);
                    const auto b = reader.getDataForEvent(before + 1);
                    const double bpm = 60.0 * (b.quarterPosition - a.quarterPosition) / (b.timePosition - a.timePosition);
                    map.observe({point.quarterPosition, point.timePosition, bpm});
                    hash ^= std::bit_cast<uint64_t>(point.quarterPosition); hash *= 1099511628211ull;
                    hash ^= std::bit_cast<uint64_t>(point.timePosition); hash *= 1099511628211ull;
                }
            }
            fingerprint = map.observations().empty() ? 0 : hash;
            tempo = std::move(map);
        } catch (...) {
            tempo = {};
            fingerprint = 0;
        }
    }
};
static const Context* regionContext(const ARAPlaybackRegion& region) noexcept {
    if (auto* sequence = region.getRegionSequence()) return sequence->getMusicalContext<Context>();
    return nullptr;
}
static uint64_t contextFingerprint(const ARAPlaybackRegion& region) noexcept {
    if (const auto* context = regionContext(region)) return context->fingerprint;
    return 0;
}
class Source final : public ARAAudioSource {
public:
    using ARAAudioSource::ARAAudioSource;
    std::shared_ptr<const Audio> audio;
};
class Modification final : public ARAAudioModification {
public:
    Modification(ARAAudioSource* source, ARA::ARAAudioModificationHostRef ref, const Modification* clone)
        : ARAAudioModification(source, ref, clone) {}
    String owner;
    Render render;
    std::atomic<int> assignedRenderers{0};
};
static const Audio* validRender(const ARAPlaybackRegion& region) noexcept {
    const auto* mod = region.getAudioModification<Modification>();
    const auto* source = mod->getAudioSource<Source>()->audio.get();
    const auto& render = mod->render;
    if (!render.pcm || !source || mod->owner.isEmpty() || mod->getPlaybackRegions().size() != 1 || region.isTimestretchEnabled()) return nullptr;
    return render.sourceFingerprint == source->fingerprint && render.sourceRate == source->rate
        && render.contextFingerprint == contextFingerprint(region) && render.range == mapping(region) ? render.pcm.get() : nullptr;
}

static std::shared_ptr<const Audio> readSource(Source& source) {
    try {
        const auto count = source.getSampleCount();
        if (count < 1 || count > maxFrames || source.getChannelCount() < 1 || source.getChannelCount() > 2
            || !(source.getSampleRate() >= 8000 && source.getSampleRate() <= 384000)) return {};
        ARAAudioSourceReader reader(&source);
        AudioBuffer<float> buffer(source.getChannelCount(), int(count));
        if (!reader.read(&buffer, 0, int(count), 0, true, true)) return {};
        auto audio = std::make_shared<Audio>();
        audio->rate = source.getSampleRate();
        audio->left.assign(buffer.getReadPointer(0), buffer.getReadPointer(0) + count);
        if (buffer.getNumChannels() == 2)
            audio->right.assign(buffer.getReadPointer(1), buffer.getReadPointer(1) + count);
        uint64_t fingerprint = 14695981039346656037ull;
        for (const auto* channel : {&audio->left, &audio->right})
            for (const float sample : *channel) {
                fingerprint ^= std::bit_cast<uint32_t>(sample);
                fingerprint *= 1099511628211ull;
            }
        audio->fingerprint = fingerprint;
        return audio;
    } catch (...) { return {}; }
}


// Model writers run on the ARA editing thread. Playback takes a bounded read
// admission without owning a mutex; writers wait only off the audio thread.
class ModelGate {
public:
    bool enterRead() noexcept {
        if (writing.load()) return false;
        readers.fetch_add(1);
        if (!writing.load()) return true;
        readers.fetch_sub(1);
        return false;
    }
    void leaveRead() noexcept { readers.fetch_sub(1); }
    void enterWrite() {
        if (depth++ != 0) return;
        writing.store(true);
        while (readers.load() != 0) std::this_thread::yield();
    }
    void leaveWrite() noexcept { if (--depth == 0) writing.store(false); }
private:
    int depth = 0;
    std::atomic<bool> writing{false};
    std::atomic<int> readers{0};
};

static std::string regionKey(const ARAPlaybackRegion& region, bool guide) {
    const auto* modification = region.getAudioModification<Modification>();
    const auto* source = modification->getAudioSource<Source>();
    if (!source->audio || modification->getPlaybackRegions().size() != 1 || region.isTimestretchEnabled()) return {};
    const auto range = mapping(region);
    if (!range.straight()) return {};
    // Include the complete source slice and host position in the binding version.
    const String identity = String(modification->getPersistentID()) + "|" + String(source->getPersistentID());
    String data = String::toHexString((int64) source->audio->fingerprint)
        + "|" + String(source->audio->rate, 8) + "|" + String(int64(source->audio->left.size()))
        + "|" + String::toHexString((int64) contextFingerprint(region))
        + "|" + String(range.start, 14) + "|" + String(range.duration, 14)
        + "|" + String(range.sourceStart, 14) + "|" + String(range.sourceDuration, 14);
    return ((guide ? "ara-guide-" : "ara-dub-") + String::toHexString(identity.hashCode64())
        + "-" + String::toHexString(data.hashCode64())).toStdString();
}
static bool uniquelyAssigned(const ARAPlaybackRegion* region) noexcept {
    const auto* modification = region->getAudioModification<Modification>();
    return modification->getPlaybackRegions().size() == 1
        && modification->assignedRenderers.load(std::memory_order_acquire) == 1;
}
class Controller;
class Playback final : public ARAPlaybackRenderer {
public:
    Playback(ARA::PlugIn::DocumentController* dc, ModelGate& gateIn)
        : ARAPlaybackRenderer(dc), gate(gateIn) {}
    ~Playback() override {
        // ARA allows a host to destroy a renderer without removing its assignments first.
        for (auto* region : getPlaybackRegions())
            region->getAudioModification<Modification>()->assignedRenderers.fetch_sub(1, std::memory_order_release);
    }
    void didAddPlaybackRegion(ARA::PlugIn::PlaybackRegion* region) noexcept override {
        region->getAudioModification<Modification>()->assignedRenderers.fetch_add(1, std::memory_order_release);
    }
    void willRemovePlaybackRegion(ARA::PlugIn::PlaybackRegion* region) noexcept override {
        region->getAudioModification<Modification>()->assignedRenderers.fetch_sub(1, std::memory_order_release);
    }
    void prepareToPlay(double rate, int, int, AudioProcessor::ProcessingPrecision, AlwaysNonRealtime) override {
        sampleRate = rate;
    }
    void configure(const std::vector<std::string>& ids, const String& owner) {
        std::vector<Replacement> next;
        for (auto* region : getPlaybackRegions()) {
            auto key = regionKey(*region, false);
            if (!key.empty() && std::find(ids.begin(), ids.end(), key) != ids.end()) {
                auto* source = region->getAudioModification<Modification>()->getAudioSource<Source>();
                next.push_back({region, mapping(*region), source->audio->fingerprint,
                    contextFingerprint(*region), source->audio->rate});
            }
        }
        gate.enterWrite();
        instanceOwner = owner;
        for (const auto& bound : next) {
            auto* mod = bound.region->getAudioModification<Modification>();
            if (mod->owner.isEmpty()) mod->owner = owner;
        }
        replacements = std::move(next);
        gate.leaveWrite();
    }
    bool setReady(bool ready, bool allowRemote, AudioBuffer<float>* dry) noexcept {
        replacementRequested = ready;
        remoteRequested = allowRemote;
        dryBuffer = dry;
        replacementReady = dryReady = false;
        return ready;
    }
    bool isReplacing() const noexcept { return replacementReady; }
    bool hasDry() const noexcept { return dryReady; }
    const Audio* remoteRender(const ARAPlaybackRegion& region) const noexcept {
        if (!remoteRequested || region.getAudioModification<Modification>()->owner == instanceOwner
            || !uniquelyAssigned(&region)) return nullptr;
        return validRender(region);
    }
    bool validateReplacements() const noexcept {
        if (!replacementRequested) return false;
        for (const auto& bound : replacements) {
            if (std::find(getPlaybackRegions().begin(), getPlaybackRegions().end(), bound.region) == getPlaybackRegions().end()
                || !uniquelyAssigned(bound.region)) return false;
            const auto* mod = bound.region->getAudioModification<Modification>();
            const auto* source = mod->getAudioSource<Source>();
            if (mod->owner != instanceOwner || !source->audio || source->audio->fingerprint != bound.fingerprint || source->audio->rate != bound.sourceRate || mapping(*bound.region) != bound.range
                || bound.region->isTimestretchEnabled() || contextFingerprint(*bound.region) != bound.contextFingerprint) return false;
        }
        return !replacements.empty();
    }
    bool processBlock(AudioBuffer<float>& buffer, AudioProcessor::Realtime,
                      const AudioPlayHead::PositionInfo& position) noexcept override {
        if (!position.getTimeInSamples() || !(sampleRate > 0) || !gate.enterRead()) return true;
        const auto release = ScopeGuard{[this] { gate.leaveRead(); }};
        const auto begin = *position.getTimeInSamples();
        if (!position.getIsPlaying()) return true;
        const bool canPreserveDry = dryBuffer && dryBuffer->getNumSamples() >= buffer.getNumSamples()
            && dryBuffer->getNumChannels() >= buffer.getNumChannels();
        replacementReady = canPreserveDry && validateReplacements();
        remoteRequested &= canPreserveDry;
        const bool hasRemote = std::any_of(getPlaybackRegions().begin(), getPlaybackRegions().end(), [&](auto* region) { return remoteRender(*region) != nullptr; });
        if (replacementReady || hasRemote) dryBuffer->clear(0, buffer.getNumSamples());
        bool rendered = false;
        for (auto* region : getPlaybackRegions()) {
            auto* mod = region->getAudioModification<Modification>();
            const auto* original = mod->getAudioSource<Source>()->audio.get();

            const auto range = mapping(*region);
            const auto song = region->getSampleRange(sampleRate);
            const auto from = std::max<int64>(0, song.getStart() - begin);
            const auto to = std::min<int64>(buffer.getNumSamples(), song.getEnd() - begin);
            if (from >= to || !(range.duration > 0)) continue;
            // The full processor consumes the edited voice from its immutable AlignPlayback.
            // Silence only those exact host regions once that playback is current.
            const bool replaced = replacementReady && std::any_of(replacements.begin(), replacements.end(), [&](const auto& bound) {
                return bound.region == region && bound.range == range && original && bound.fingerprint == original->fingerprint;
            });
            if (!original) continue;
            const auto* remote = remoteRender(*region);
            dryReady |= replaced || remote != nullptr;
            if (!rendered) { buffer.clear(); rendered = true; }
            for (int c = 0; c < buffer.getNumChannels(); ++c) {
                auto* samples = buffer.getWritePointer(c);
                for (auto i = from; i < to; ++i) {
                    const double time = double(begin + i - song.getStart()) / sampleRate;
                    const double sourceTime = range.sourceStart + time * range.sourceDuration / range.duration;
                    const float left = original->sample(c, sourceTime);
                    const float value = buffer.getNumChannels() == 1 && !original->right.empty()
                        ? 0.5f * (left + original->sample(1, sourceTime)) : left;
                    if (replacementReady || hasRemote) dryBuffer->addSample(c, int(i), value);
                    if (!replaced) {
                        if (remote) {
                            const float aligned = remote->sample(c, time);
                            samples[i] += buffer.getNumChannels() == 1 && !remote->right.empty()
                                ? 0.5f * (aligned + remote->sample(1, time)) : aligned;
                        } else samples[i] += value;
                    }
                }
            }
        }
        return true;
    }
    using ARAPlaybackRenderer::processBlock;
private:
    struct Replacement { ARAPlaybackRegion* region; Mapping range; uint64_t fingerprint, contextFingerprint; double sourceRate; };
    std::vector<Replacement> replacements;
    String instanceOwner;
    bool replacementRequested = false, replacementReady = false, remoteRequested = false, dryReady = false;
    AudioBuffer<float>* dryBuffer = nullptr;
    ModelGate& gate;
    double sampleRate = 0;
};

class Controller final : public ARADocumentControllerSpecialisation {
public:
    Controller(const ARA::PlugIn::PlugInEntry* entry, const ARA::ARADocumentControllerHostInstance* instance)
        : ARADocumentControllerSpecialisation(entry, instance) {}

    bool registerOwner(String& owner, const std::shared_ptr<int>& token) {
        const auto key = owner.toStdString();
        std::erase_if(liveOwners, [&](const auto& pair) {
            auto current = pair.second.lock();
            return !current || (current == token && pair.first != key);
        });
        bool changed = false;
        if (auto existing = liveOwners.find(key); existing != liveOwners.end() && existing->second.lock() != token) {
            owner = Uuid().toString();
            changed = true;
        }
        liveOwners[owner.toStdString()] = token;
        return changed;
    }
    std::vector<std::string> publishedIds(const String& owner) {
        std::vector<std::string> result;
        if (getDocumentController()->isHostEditingDocument()) return result;
        for (auto* source : getDocument()->getAudioSources<Source>())
            for (auto* mod : source->getAudioModifications<Modification>()) {
                if (mod->owner != owner || mod->getPlaybackRegions().size() != 1) continue;
                auto* region = mod->getPlaybackRegions().front();
                if (validRender(*region) && uniquelyAssigned(region)) result.push_back(regionKey(*region, false));
            }
        std::sort(result.begin(), result.end());
        return result;
    }
    std::vector<std::string> ids(bool guide, const String& owner, bool ownedOnly = false) {
        std::vector<std::string> result;
        if (getDocumentController()->isHostEditingDocument()) return result;
        for (auto* source : getDocument()->getAudioSources<Source>())
            for (auto* mod : source->getAudioModifications<Modification>()) {
                if (!guide && ownedOnly && mod->owner != owner) continue;
                for (auto* region : mod->getPlaybackRegions()) {
                    if (!guide && !uniquelyAssigned(region)) continue;
                    auto id = regionKey(*region, guide);
                    if (!id.empty()) result.push_back(std::move(id));
                }
            }
        std::sort(result.begin(), result.end());
        return result;
    }
    void claim(const std::vector<std::string>& ids, const String& owner) {
        if (getDocumentController()->isHostEditingDocument()) return;
        std::vector<Modification*> changed;
        {
            gate.enterWrite();
            const auto leave = ScopeGuard{[this] { gate.leaveWrite(); }};
            for (auto* source : getDocument()->getAudioSources<Source>())
                for (auto* mod : source->getAudioModifications<Modification>()) {
                    if (mod->getPlaybackRegions().size() != 1) continue;
                    const auto id = regionKey(*mod->getPlaybackRegions().front(), false);
                    if (id.empty() || std::find(ids.begin(), ids.end(), id) == ids.end() || mod->owner == owner) continue;
                    if (mod->render.pcm) changed.push_back(mod);
                    mod->render = {};
                    mod->owner = owner;
                }
        }
        for (auto* mod : changed) notify(*mod);
    }
    bool publish(const String& owner, std::vector<vocalstack::Processor::AraPublication>& publications) {
        if (getDocumentController()->isHostEditingDocument()) return false;
        std::vector<Modification*> changed;
        for (auto* source : getDocument()->getAudioSources<Source>())
            for (auto* mod : source->getAudioModifications<Modification>()) {
                if (mod->owner.isNotEmpty() && mod->owner != owner) continue;
                auto* region = mod->getPlaybackRegions().size() == 1 ? mod->getPlaybackRegions().front() : nullptr;
                const auto id = region && uniquelyAssigned(region) ? regionKey(*region, false) : std::string{};
                auto publication = std::find_if(publications.begin(), publications.end(), [&](const auto& candidate) { return !id.empty() && candidate.id == id; });
                if (publication == publications.end()) {
                    if (mod->owner == owner && mod->render.pcm) {
                        gate.enterWrite(); mod->render = {}; gate.leaveWrite();
                        changed.push_back(mod);
                    }
                    continue;
                }
                const auto range = mapping(*region);
                if (publication->left.empty() || publication->left.size() != publication->right.size() || publication->left.size() > size_t(maxFrames)
                    || !(publication->rate >= 8000 && publication->rate <= 384000)
                    || std::abs(double(publication->left.size()) / publication->rate - range.duration) > 2.0 / publication->rate) continue;
                if (const auto* current = validRender(*region); current && current->fingerprint == publication->fingerprint && mod->owner == owner) continue;
                auto pcm = std::make_shared<Audio>();
                pcm->rate = publication->rate;
                pcm->fingerprint = publication->fingerprint;
                pcm->left = std::move(publication->left);
                pcm->right = std::move(publication->right);
                gate.enterWrite();
                mod->owner = owner;
                mod->render = {range, std::move(pcm), source->audio->fingerprint, contextFingerprint(*region), source->audio->rate};
                gate.leaveWrite();
                changed.push_back(mod);
            }
        for (auto* mod : changed) notify(*mod);
        return true;
    }
protected:
    void willBeginEditing(ARADocument*) override { gate.enterWrite(); }
    void didEndEditing(ARADocument* document) override {
        for (auto* context : document->getMusicalContexts<Context>()) context->refresh();
        gate.leaveWrite();
    }
    ARAMusicalContext* doCreateMusicalContext(ARADocument* document, ARA::ARAMusicalContextHostRef ref) override {
        return new Context(document, ref);
    }
    ARAAudioSource* doCreateAudioSource(ARADocument* document, ARA::ARAAudioSourceHostRef ref) override {
        return new Source(document, ref);
    }
    ARAAudioModification* doCreateAudioModification(ARAAudioSource* source, ARA::ARAAudioModificationHostRef ref,
                                                   const ARAAudioModification* clone) noexcept override {
        return new Modification(source, ref, static_cast<const Modification*>(clone));
    }
    ARAPlaybackRenderer* doCreatePlaybackRenderer() noexcept override { return new Playback(getDocumentController(), gate); }
    void didEnableAudioSourceSamplesAccess(ARAAudioSource* source, bool enabled) override {
        if (!enabled) return;
        auto& current = *static_cast<Source*>(source);
        auto audio = readSource(current);
        gate.enterWrite(); current.audio = std::move(audio); gate.leaveWrite();
    }
    void willUpdateAudioSourceProperties(ARAAudioSource* source, ARAAudioSource::PropertiesPtr properties) override {
        if (source->getSampleCount() == properties->sampleCount && source->getSampleRate() == properties->sampleRate
            && source->getChannelCount() == properties->channelCount) return;
        auto& current = *static_cast<Source*>(source);
        gate.enterWrite();
        current.audio.reset();
        for (auto* mod : current.getAudioModifications<Modification>()) mod->render = {};
        gate.leaveWrite();
    }
    void doUpdateAudioSourceContent(ARAAudioSource* source, ARAContentUpdateScopes scope) override {
        if (!scope.affectSamples()) return;
        auto& current = *static_cast<Source*>(source);
        auto updated = current.isSampleAccessEnabled() ? readSource(current) : nullptr;
        gate.enterWrite();
        current.audio = std::move(updated);
        for (auto* mod : current.getAudioModifications<Modification>()) mod->render = {};
        gate.leaveWrite();
    }
    bool doStoreObjectsToStream(ARAOutputStream& out, const ARAStoreObjectsFilter* filter) noexcept override {
        const auto& mods = filter->getAudioModificationsToStore<Modification>();
        if (!out.writeInt(1) || !out.writeInt64(int64(mods.size()))) return false;
        for (auto* mod : mods) {
            if (!out.writeString(mod->getPersistentID()) || !out.writeString(mod->getAudioSource()->getPersistentID())
                || !out.writeString(mod->owner) || !out.writeBool(bool(mod->render.pcm))) return false;
            if (!mod->render.pcm) continue;
            const auto& r = mod->render;
            if (!out.writeDouble(r.range.start) || !out.writeDouble(r.range.duration)
                || !out.writeDouble(r.range.sourceStart) || !out.writeDouble(r.range.sourceDuration)
                || !out.writeInt64(std::bit_cast<int64>(r.sourceFingerprint))
                || !out.writeInt64(std::bit_cast<int64>(r.contextFingerprint))
                || !out.writeDouble(r.sourceRate) || !out.writeInt64(std::bit_cast<int64>(r.pcm->fingerprint))
                || !writeAudio(out, *r.pcm)) return false;
        }
        return true;
    }
    bool doRestoreObjectsFromStream(ARAInputStream& in, const ARARestoreObjectsFilter* filter) noexcept override {
        try {
            if (in.readInt() != 1) return false;
            struct Restored { Modification* mod; String owner; Render render; };
            std::vector<Restored> pending;
            const auto count = in.readInt64();
            if (count < 0 || count > 10000) return false;
            for (int64 i = 0; i < count; ++i) {
                const auto id = in.readString();
                const auto sourceId = in.readString();
                auto owner = in.readString();
                auto* mod = filter->getAudioModificationToRestoreStateWithID<Modification>(id.toRawUTF8());
                Render render;
                if (in.readBool()) {
                    render.range = {in.readDouble(), in.readDouble(), in.readDouble(), in.readDouble()};
                    render.sourceFingerprint = std::bit_cast<uint64_t>(in.readInt64());
                    render.contextFingerprint = std::bit_cast<uint64_t>(in.readInt64());
                    render.sourceRate = in.readDouble();
                    const auto fingerprint = std::bit_cast<uint64_t>(in.readInt64());
                    if (!render.range.straight() || !(render.sourceRate >= 8000 && render.sourceRate <= 384000)) return false;
                    auto pcm = readAudio(in, render.range.duration);
                    if (!pcm) return false;
                    pcm->fingerprint = fingerprint;
                    render.pcm = std::move(pcm);
                }
                if (mod && (sourceId == String(mod->getAudioSource()->getPersistentID())
                            || filter->getAudioSourceToRestoreStateWithID(sourceId.toRawUTF8()) == mod->getAudioSource()))
                    pending.push_back({mod, std::move(owner), std::move(render)});
            }
            if (in.failed()) return false;
            gate.enterWrite();
            for (auto& item : pending) {
                item.mod->owner = std::move(item.owner);
                item.mod->render = std::move(item.render);
            }
            gate.leaveWrite();
            return true;
        } catch (...) { return false; }
    }
private:
    static void notify(Modification& mod) {
        mod.notifyContentChanged(ARAContentUpdateScopes::samplesAreAffected(), true);
        for (auto* region : mod.getPlaybackRegions()) region->notifyContentChanged(ARAContentUpdateScopes::samplesAreAffected(), true);
    }
    ModelGate gate;
    std::unordered_map<std::string, std::weak_ptr<int>> liveOwners;
};

} // namespace heaven::ara

namespace vocalstack {
using namespace heaven::ara;
juce::String Processor::importAraSelection(bool asGuide) {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    if (!araMode.load()) return "Switch to ARA mode first.";
    registerAraOwner();
    auto* view = getEditorView();
    auto* renderer = getPlaybackRenderer<Playback>();
    if (!view && !renderer) return "This instance is not connected to an ARA document.";
    auto* document = view ? view->getDocumentController() : renderer->getDocumentController();
    if (document->isHostEditingDocument()) return "Wait for the host to finish editing.";
    auto* controller = juce::ARADocumentControllerSpecialisation::getSpecialisedDocumentController<Controller>(document);
    std::vector<juce::ARAPlaybackRegion*> regions;
    if (view) regions = view->getViewSelection().getEffectivePlaybackRegions<juce::ARAPlaybackRegion>();
    if (regions.empty() && renderer) regions = renderer->getPlaybackRegions();
    std::vector<AlignReferenceController::HostRegionGroup> groups;
    std::vector<const juce::ARARegionSequence*> sequences;
    std::vector<std::string> claims;
    size_t otherRendererCount = 0, skipped = 0;
    const Context* selectedContext = nullptr;
    for (auto* region : regions) {
        const bool local = renderer && std::find(renderer->getPlaybackRegions().begin(), renderer->getPlaybackRegions().end(), region) != renderer->getPlaybackRegions().end();
        if (!asGuide && !uniquelyAssigned(region)) { ++skipped; continue; }
        const auto id = regionKey(*region, asGuide);
        if (id.empty()) { ++skipped; continue; }
        auto* context = regionContext(*region);
        if (selectedContext && context && context->fingerprint != selectedContext->fingerprint)
            return "Selected host regions do not share the same musical timeline.";
        if (context) selectedContext = context;
        auto* source = region->getAudioModification<Modification>()->getAudioSource<Source>();
        const auto data = source->audio;
        const auto map = mapping(*region);
        const auto first = size_t(std::max(0.0, std::floor(map.sourceStart * data->rate)));
        const auto last = size_t(std::min(double(data->left.size()), std::ceil((map.sourceStart + map.sourceDuration) * data->rate) + 1));
        if (first >= last) { ++skipped; continue; }
        const auto left = std::make_shared<const std::vector<float>>(data->left.begin() + first, data->left.begin() + last);
        const auto right = data->right.empty() ? nullptr : std::make_shared<const std::vector<float>>(data->right.begin() + first, data->right.begin() + last);
        const auto* sequence = region->getRegionSequence();
        auto selected = std::find(sequences.begin(), sequences.end(), sequence);
        const size_t groupIndex = size_t(selected - sequences.begin());
        if (selected == sequences.end()) {
            sequences.push_back(sequence);
            groups.push_back({sequence ? juce::convertOptionalARAString(sequence->getName(), "Host track") : "Host track", {}});
        }
        groups[groupIndex].clips.push_back({id, map.start, map.duration, map.sourceStart - double(first) / data->rate, map.sourceDuration, unsigned(data->rate), left, {}, right});
        if (!asGuide) {
            claims.push_back(id);
            if (!local) ++otherRendererCount;
        }
    }
    if (groups.empty() && skipped) return "Selected regions are unreadable, unsupported, or lack a unique ARA playback role.";
    if (selectedContext) alignReference.setHostTempo(selectedContext->tempo);
    bool succeeded = false;
    auto message = alignReference.importHostGroups(std::move(groups), asGuide, &succeeded);
    if (succeeded && !asGuide) {
        controller->claim(claims, araOwnerId);
        if (otherRendererCount) message += " " + juce::String(int(otherRendererCount)) + " on other playback roles.";
    }
    if (succeeded && skipped) message += " " + juce::String(int(skipped)) + " unsupported or unassigned skipped.";
    if (succeeded) araPreviousGuideIds = araDocumentIds(true);
    return message;
}
std::vector<std::string> Processor::araPlaybackIds() {
    auto* renderer = getPlaybackRenderer<Playback>();
    std::vector<std::string> result;
    if (!renderer || renderer->getDocumentController()->isHostEditingDocument()) return result;
    for (auto* region : renderer->getPlaybackRegions()) {
        if (!uniquelyAssigned(region)) continue;
        const auto& owner = region->getAudioModification<Modification>()->owner;
        if (owner.isNotEmpty() && owner != araOwnerId) continue;
        auto id = regionKey(*region, false);
        if (!id.empty()) result.push_back(std::move(id));
    }
    std::sort(result.begin(), result.end());
    return result;
}
void Processor::configureAraReplacement(const std::vector<std::string>& ids) {
    if (auto* renderer = getPlaybackRenderer<Playback>(); renderer && !renderer->getDocumentController()->isHostEditingDocument())
        renderer->configure(ids, araOwnerId);
}
bool Processor::araReplacementApplied() const noexcept {
    if (auto* renderer = getPlaybackRenderer<Playback>()) return renderer->isReplacing();
    return false;
}
bool Processor::araDryAvailable() const noexcept {
    if (auto* renderer = getPlaybackRenderer<Playback>()) return renderer->hasDry();
    return false;
}
bool Processor::prepareAraReplacement(bool ready, bool allowDocumentRenders) noexcept {
    if (auto* renderer = getPlaybackRenderer<Playback>()) return renderer->setReady(ready, allowDocumentRenders, &araDry);
    return false;
}
static Controller* controllerOf(Processor& processor) {
    if (auto* view = processor.getEditorView())
        return juce::ARADocumentControllerSpecialisation::getSpecialisedDocumentController<Controller>(view->getDocumentController());
    if (auto* renderer = processor.getPlaybackRenderer())
        return juce::ARADocumentControllerSpecialisation::getSpecialisedDocumentController<Controller>(renderer->getDocumentController());
    return nullptr;
}
std::vector<std::string> Processor::araDocumentIds(bool guide) {
    if (auto* controller = controllerOf(*this)) return controller->ids(guide, araOwnerId);
    return {};
}
std::vector<std::string> Processor::araOwnedDocumentIds() {
    if (auto* controller = controllerOf(*this)) return controller->ids(false, araOwnerId, true);
    return {};
}
void Processor::syncAraDocument() {
    auto* controller = controllerOf(*this);
    if (!controller || controller->getDocumentController()->isHostEditingDocument()) return;
    auto* document = controller->getDocument();
    if (!document) return;
    std::vector<AlignReferenceController::HostRegionGroup> groups;
    std::vector<std::string> signature, live;
    std::unordered_map<std::string, std::string> versions;
    const Context* timeline = nullptr;
    size_t unreadable = 0, count = 0;
    auto sequences = document->getRegionSequences<juce::ARARegionSequence>();
    std::stable_sort(sequences.begin(), sequences.end(), [](auto* a, auto* b) { return a->getOrderIndex() < b->getOrderIndex(); });
    for (auto* sequence : sequences) {
        const auto name = juce::convertOptionalARAString(sequence->getName(), "Host track");
        const auto sequenceKey = std::to_string(sequence->getOrderIndex()) + "|" + name.toStdString();
        AlignReferenceController::HostRegionGroup group{name, {}, sequenceKey};
        std::vector<AlignReferenceController::HostRegionGroup> overlaps;
        for (auto* region : sequence->getPlaybackRegions<juce::ARAPlaybackRegion>()) {
            auto* mod = region->getAudioModification<Modification>();
            if (mod->assignedRenderers.load(std::memory_order_acquire) == 0) continue;
            const auto* source = mod->getAudioSource<Source>();
            const auto identity = String(mod->getPersistentID()) + "|" + String(source->getPersistentID());
            live.push_back(String::toHexString(identity.hashCode64()).toStdString());
            const auto id = regionKey(*region, false);
            auto* context = regionContext(*region);
            if (!uniquelyAssigned(region) || id.empty() || (timeline && context && timeline->fingerprint != context->fingerprint)) {
                ++unreadable; signature.push_back(sequenceKey + "|unavailable|" + live.back()); continue;
            }
            if (context) timeline = context;
            const auto data = source->audio;
            const auto map = mapping(*region);
            const auto left = std::shared_ptr<const std::vector<float>>(data, &data->left);
            const auto right = data->right.empty() ? nullptr : std::shared_ptr<const std::vector<float>>(data, &data->right);
            // Alias the immutable source cache. The existing clip mapping trims the source slice.
            heaven::align::ReferenceClip clip{id, map.start, map.duration, map.sourceStart, map.sourceDuration, unsigned(data->rate), left, {}, right};
            String version = String::toHexString((int64)data->fingerprint) + "|" + String(data->rate, 8)
                + "|" + String(map.sourceStart, 14) + "|" + String(map.sourceDuration, 14) + "|" + String::toHexString((int64)contextFingerprint(*region));
            versions.emplace(id, version.toStdString());
            const auto fits = [&](const auto& lane) { return std::none_of(lane.clips.begin(), lane.clips.end(), [&](const auto& prior) {
                return prior.beat < clip.beat + clip.beats && clip.beat < prior.beat + prior.beats;
            }); };
            if (fits(group)) group.clips.push_back(std::move(clip));
            else {
                auto destination = std::find_if(overlaps.begin(), overlaps.end(), fits);
                if (destination == overlaps.end()) {
                    const auto suffix = " / " + juce::String(int(overlaps.size() + 2));
                    overlaps.push_back({name + suffix, {}, sequenceKey + suffix.toStdString()});
                    destination = std::prev(overlaps.end());
                }
                destination->clips.push_back(std::move(clip));
            }
            signature.push_back(sequenceKey + "|" + id); ++count;
        }
        if (!group.clips.empty()) groups.push_back(std::move(group));
        for (auto& overlap : overlaps) groups.push_back(std::move(overlap));
    }
    if (!timeline || timeline->tempo.observations().empty()) signature.push_back("transport-tempo|" + std::to_string(hostTempo.load()));
    std::sort(signature.begin(), signature.end());
    if (araDiscoverySynced && signature == araDiscoverySignature) return;
    if (timeline && !timeline->tempo.observations().empty()) alignReference.setHostTempo(timeline->tempo);
    size_t overflow = 0;
    if (!alignReference.syncHostGroups(std::move(groups), versions, live, overflow)) {
        araDiscoveryStatus = "Waiting for the host timeline. Play the DAW briefly if needed.";
        return;
    }
    araDiscoverySignature = std::move(signature);
    araDiscoverySynced = true;
    araDiscoveryStatus = juce::String(int(count)) + " host clip(s) synced. Choose REF on the reference lane.";
    if (unreadable) araDiscoveryStatus += " " + juce::String(int(unreadable)) + " unavailable.";
    if (overflow) araDiscoveryStatus += " " + juce::String(int(overflow)) + " read-only lane(s).";
}
bool Processor::claimAraLane(const std::string& laneId, const std::string& clipId) {
    if (!araMode.load()) return true;
    auto* controller = controllerOf(*this);
    if (!controller || controller->getDocumentController()->isHostEditingDocument()) return false;
    std::string parent = laneId, target = clipId;
    if (laneId.starts_with("detail/")) {
        const auto separator = laneId.find('/', 7);
        if (separator == std::string::npos) return false;
        parent = laneId.substr(7, separator - 7); target = laneId.substr(separator + 1);
    }
    const auto snapshot = alignReference.callbacks().snapshot();
    for (size_t slot = 0; slot < snapshot.lanes.size() && slot < 8; ++slot) {
        const auto& lane = snapshot.lanes[slot];
        if (lane.id != parent) continue;
        std::vector<std::string> ids;
        bool localTarget = false;
        for (const auto& clip : lane.clips) if (clip.id.starts_with("ara-dub-") && (target.empty() || target == clip.id)) {
            ids.push_back(clip.id);
            if (auto* renderer = getPlaybackRenderer<Playback>())
                localTarget |= std::any_of(renderer->getPlaybackRegions().begin(), renderer->getPlaybackRegions().end(), [&](auto* region) { return regionKey(*region, false) == clip.id; });
        }
        controller->claim(ids, araOwnerId);
        if (localTarget) activateRecordedVoice(slot);
        return true;
    }
    return false;
}
std::vector<std::string> Processor::araPublishedIds() {
    if (auto* controller = controllerOf(*this)) return controller->publishedIds(araOwnerId);
    return {};
}
void Processor::registerAraOwner() {
    if (auto* controller = controllerOf(*this); controller && controller->registerOwner(araOwnerId, araOwnerToken)) {
        alignPlaybackRevision = std::numeric_limits<uint64_t>::max();
        alignPlaybackGeneration.fetch_add(1, std::memory_order_release);
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
    }
}
bool Processor::publishAraAudio(std::vector<AraPublication>& publications) {
    if (auto* controller = controllerOf(*this)) return controller->publish(araOwnerId, publications);
    return false;
}
} // namespace vocalstack

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory() {
    return juce::ARADocumentControllerSpecialisation::createARAFactory<heaven::ara::Controller>();
}
