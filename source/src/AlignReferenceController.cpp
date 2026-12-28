#include "AlignReferenceController.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <optional>

namespace vocalstack {
namespace {

using namespace heaven::align;

bool sameLane(const ReferenceLane& a, const ReferenceLane& b)
{
    return a == b;
}

bool extraVoice(const std::string& id)
{
    return id.size() == 6 && id.starts_with("voice") && id.back() >= '2' && id.back() <= '8';
}

std::optional<size_t> voiceSlot(const std::string& id)
{
    if (id == "local") return 0;
    if (extraVoice(id)) return size_t(id.back() - '1');
    return {};
}

void resolveVersion(ReferenceClip& clip, bool inherited)
{
    const bool choice = clip.versionOverride ? clip.useAligned : inherited;
    const bool eventOverrides = std::any_of(clip.events.begin(), clip.events.end(),
        [](const auto& event) { return event.versionOverride; });
    if (eventOverrides) clip.aligned.reset();
    for (auto& event : clip.events) resolveVersion(event, choice);
    clip.useAligned = choice && hasAlignedReference(clip);
}

juce::File exportFile()
{
    const auto folder = juce::File::getSpecialLocation(juce::File::userMusicDirectory)
        .getChildFile("HEAVEN Aligned Takes");
    if (folder.createDirectory().failed()) return {};
    return folder.getChildFile("HEAVEN Reference " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H%M%S")
        + " " + juce::Uuid().toString().substring(0, 8) + ".wav");
}

std::shared_ptr<const ReferenceClip> processAudio(const ReferenceClip& original, double origin,
    const ReferenceLane& guide, const TempoMap& clock, unsigned rate, const Settings& settings,
    const std::optional<AlignTuneSnapshot>& tune, const std::atomic<bool>& cancel)
{
    const auto& input = original.aligned ? *original.aligned : original;
    if (cancel.load() || !input.samples) return {};
    if (tune && original.aligned) {
        // Pitch correction does not change the existing timing map or the
        // backing asset's sample rate. Keep the aligned version's metadata.
        auto version = std::make_shared<ReferenceClip>(input);
        auto left = *input.samples;
        auto right = input.rightSamples ? *input.rightSamples : left;
        if (!renderAlignTune(left, right, input.sampleRate, *tune, cancel)) return {};
        version->samples = std::make_shared<const std::vector<float>>(std::move(left));
        version->rightSamples = std::make_shared<const std::vector<float>>(std::move(right));
        version->tunedForAlignment = true;
        return version;
    }

    auto source = input;
    source.beat = original.beat + origin;
    source.aligned.reset();
    source.useAligned = false;
    source.fadeIn = source.fadeOut = -1;
    source.muted = false;
    const auto seconds = [&clock](double beat) { return clock.secondsAt(beat); };
    const double last = source.beat + source.beats;
    const auto duration = seconds(last) - seconds(source.beat);
    if (!(duration > 0) || duration * rate > ReferenceStore::maxAssetSamples()) return {};

    auto dub = renderReferenceStereo({source}, source.beat, last, rate, seconds);
    const auto makeVersion = [&](auto left, auto right) -> std::shared_ptr<const ReferenceClip> {
        const auto durationPCM = double(left.size()) / rate;
        auto version = std::make_shared<ReferenceClip>(ReferenceClip{original.id + "/aligned", 0, original.beats, 0,
            durationPCM, rate, std::make_shared<const std::vector<float>>(std::move(left)), {},
            std::make_shared<const std::vector<float>>(std::move(right))});
        version->tunedForAlignment = tune.has_value() || input.tunedForAlignment;
        version->tuneOnly = tune.has_value();
        for (const auto& point : clock.observations()) {
            if (point.beat <= source.beat || point.beat >= last) continue;
            const double offset = seconds(point.beat) - seconds(source.beat);
            if (offset > 0 && offset < durationPCM) version->sourceWarp.emplace_back(point.beat - source.beat, offset);
        }
        if (version->sourceWarp.size() > 20000 || !validReferenceClip(*version) || cancel.load()) return {};
        return version;
    };
    if (tune) {
        if (!renderAlignTune(dub.first, dub.second, rate, *tune, cancel)) return {};
        return makeVersion(std::move(dub.first), std::move(dub.second));
    }
    auto reference = renderReferenceStereo(guide, source.beat, last, rate, seconds);
    const auto energy = [](const auto& pcm) {
        return std::inner_product(pcm.begin(), pcm.end(), pcm.begin(), 0.0);
    };
    const auto& g = energy(reference.first) >= energy(reference.second) ? reference.first : reference.second;
    const bool right = energy(dub.second) > energy(dub.first);
    const auto& d = right ? dub.second : dub.first;
    if (energy(g) < 1e-8 || energy(d) < 1e-8 || cancel.load()) return {};

    const auto ga = analyze(g, rate, rangeHz(settings.guideRange), settings.pitchEdit || settings.usePitchInAlignment);
    const auto da = analyze(d, rate, rangeHz(settings.dubRange), settings.usePitchInAlignment);
    std::vector<float> map, leftPCM, rightPCM;
    auto& main = right ? rightPCM : leftPCM;
    auto& linked = right ? leftPCM : rightPCM;
    if (!timeMap(ga, da, settings, map, &cancel) || map.empty()
        || !wsola(d, map, ga.hop, g.size(), rate, settings.renderQuality,
                  main, &cancel, right ? &dub.first : &dub.second, &linked)) return {};
    if (settings.pitchEdit) {
        const auto output = analyze(main, rate, rangeHz(settings.dubRange), true);
        main = psola(main, rate, ga.hop, output.pitch, pitchRatios(ga.pitch, output.pitch, settings), settings, &linked);
    }
    if (settings.levelEdit) {
        const auto db = levelGain(g, main, rate, ga.hop, settings);
        for (size_t i = 0; i < main.size(); ++i) {
            const float frame = float(i) / float(ga.hop);
            const size_t k = std::min(size_t(frame), db.size() - 1);
            const auto gain = std::pow(10.0f, std::lerp(db[k], db[std::min(k + 1, db.size() - 1)], frame - float(k)) / 20.0f);
            main[i] *= gain;
            linked[i] *= gain;
        }
    }
    if (settings.softLimiting)
        for (auto* channel : {&main, &linked})
            for (float& sample : *channel) {
                const auto magnitude = std::abs(sample);
                if (magnitude > 0.9f) sample = std::copysign(0.9f + 0.1f * std::tanh((magnitude - 0.9f) / 0.1f), sample);
            }
    return makeVersion(std::move(leftPCM), std::move(rightPCM));
}

} // namespace

AlignReferenceController::AlignReferenceController(Session& s, std::function<void()> changedCallback, juce::File storage,
                                                   std::function<void(size_t)> importedVoiceCallback,
                                                   std::function<std::optional<AlignTuneSnapshot>()> getTune)
    : session(s), changed(std::move(changedCallback)), importedVoice(std::move(importedVoiceCallback)),
      tuneSnapshot(std::move(getTune)), store(std::move(storage)) {}

AlignReferenceController::~AlignReferenceController()
{
    alive->store(false, std::memory_order_release);
    cancelRenders.store(true, std::memory_order_release);
    { std::lock_guard lock(mutex); clearRenders(); }
    alignment.removeAllJobs(true, -1);
    exports.removeAllJobs(true, -1);
}

void AlignReferenceController::observeTransport(double beat, double bpm, int64_t sample,
                                                double rate, bool playing) noexcept
{
    if (std::isfinite(rate) && rate > 0.0) renderRate.store(rate, std::memory_order_relaxed);
    if (!std::isfinite(beat) || !std::isfinite(bpm) || bpm <= 0.0 || rate <= 0.0) return;
    playheadBeat.store(beat, std::memory_order_relaxed);
    observedTransport.store(true, std::memory_order_relaxed);
    const double seconds = double(sample) / rate;
    const auto predicted = lastTransport.beat + (seconds - lastTransport.seconds) * lastTransport.bpm / 60.0;
    const bool tempoChanged = std::abs(lastTransport.bpm - bpm) > 1e-6;
    if (!tempoChanged && (!playing || std::abs(beat - predicted) < 1e-5)) return;
    const auto slot = clockQueue.write(1);
    if (slot.blockSize1 != 0)
    {
        lastTransport = {beat, seconds, bpm};
        pendingClock[size_t(slot.startIndex1)] = lastTransport;
    }
}

void AlignReferenceController::observeMeter(int numerator, int denominator, double barStart, int64_t bar) noexcept
{
    if (numerator <= 0 || denominator <= 0 || !std::isfinite(barStart)) return;
    barStartBeat.store(barStart, std::memory_order_relaxed);
    beatUnit.store(4.0 / denominator, std::memory_order_relaxed);
    barNumber.store(bar, std::memory_order_relaxed);
    beatsPerBar.store(numerator, std::memory_order_relaxed);
}

void AlignReferenceController::drainClock()
{
    const auto incoming = clockQueue.read(clockQueue.getNumReady());
    incoming.forEach([&](int i) {
        if ((!hostMode || !authoritativeHostTempo) && tempo.observe(pendingClock[size_t(i)])) ++revision;
    });
}

bool AlignReferenceController::refreshStore()
{
    if (store.groupId().isEmpty()) return false;
    ReferenceStore::Snapshot next;
    if (!store.read(next)) return false;
    const bool sharedChanged = !sameLane(next.shared, sharedSnapshot.shared);
    const bool peersChanged = !std::equal(next.peers.begin(), next.peers.end(),
        sharedSnapshot.peers.begin(), sharedSnapshot.peers.end(), [](const auto& a, const auto& b) {
            return a.id == b.id && sameLane(a.lane, b.lane);
        });
    if (sharedChanged || peersChanged) ++revision;
    sharedSnapshot = std::move(next);
    if (!findLane(activeLane)) activeLane = shared ? "shared" : "local";
    updateGuide();
    return sharedChanged;
}

void AlignReferenceController::tick()
{
    bool sharedChanged = false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        drainClock();
        if (hostMode || store.groupId().isEmpty()) return;
        const auto now = juce::Time::getMillisecondCounter();
        if (now - lastHeartbeat >= 2500)
        {
            if (!store.heartbeat()) store.publishLocal(local);
            lastHeartbeat = now;
        }
        if (now - lastRefresh >= 500)
        {
            sharedChanged = refreshStore();
            lastRefresh = now;
        }
    }
    if (sharedChanged) changed();
}

const AlignReferenceController::ReferenceLane* AlignReferenceController::findLane(const std::string& id) const
{
    if (extraVoice(id)) return &voices[id.back() - '2'];
    if (id.starts_with("detail/")) {
        const auto sep = id.find('/', 7);
        if (sep == std::string::npos) return nullptr;
        if (const auto* parent = findLane(id.substr(7, sep - 7)))
            for (const auto& clip : *parent)
                if (clip.id == id.substr(sep + 1)) {
                    detailCache = clipEvents(clip);
                    return &detailCache;
                }
        return nullptr;
    }
    if (id == "local") return &local;
    if (id == "shared") return &sharedSnapshot.shared;
    for (const auto& peer : sharedSnapshot.peers)
        if (peer.id.toStdString() == id && peer.id != store.instanceId()) return &peer.lane;
    return nullptr;
}

void AlignReferenceController::updateGuide()
{
    const auto* lane = findLane(activeLane);
    if (!lane || lane->empty())
    {
        if (lastGuide.empty()) return;
        lastGuide.clear();
        session.setReferenceGuide({});
        return;
    }
    if (sameLane(lastGuide, *lane)) return;
    lastGuide = *lane;
    session.setReferenceGuide([reference = lastGuide](const Session::CaptureTiming& timing, unsigned rate, size_t count) {
        if (!(timing.beats > 0.0)) return std::vector<float>{};
        ReferenceClip clock;
        clock.beats = timing.beats;
        clock.sourceDuration = double(count) / rate;
        clock.sourceWarp = timing.sourceWarp;
        auto stereo = renderReferenceStereo(reference, timing.beat, timing.beat + timing.beats, rate,
            [&clock, &timing](double beat) {
                const double relative = beat - timing.beat;
                if (relative < 0.0 || relative > timing.beats)
                    return relative * clock.sourceDuration / timing.beats;
                return sourceSecondsAt(clock, relative);
            });
        const auto energy = [](const auto& channel) {
            return std::inner_product(channel.begin(), channel.end(), channel.begin(), 0.0);
        };
        auto& audio = energy(stereo.first) >= energy(stereo.second) ? stereo.first : stereo.second;
        if (std::none_of(audio.begin(), audio.end(), [](float v) { return std::abs(v) > 1e-5f; }))
            return std::vector<float>{};
        audio.resize(count);
        return std::move(audio);
    });
}

ReferenceViewSnapshot AlignReferenceController::snapshot()
{
    // The processor may hold its control lock while saving our state. Do not
    // acquire it from inside the reference lock.
    const bool tuneAvailable = tuneSnapshot && tuneSnapshot().has_value();
    std::lock_guard<std::mutex> lock(mutex);
    ReferenceViewSnapshot result;
    result.tuneAvailable = tuneAvailable;
    result.shared = shared;
    result.group = store.groupId().toStdString();
    result.activeLane = activeLane;
    result.revision = revision;
    result.viewport = viewport;
    result.viewportRestoreRevision = viewportRestoreRevision;
    result.playheadBeat = playheadBeat.load(std::memory_order_relaxed);
    result.barStartBeat = barStartBeat.load(std::memory_order_relaxed);
    result.beatUnit = beatUnit.load(std::memory_order_relaxed);
    result.barNumber = barNumber.load(std::memory_order_relaxed);
    result.beatsPerBar = beatsPerBar.load(std::memory_order_relaxed);
    result.canSetReference = bool(session.referenceCapture().samples);
    result.lanes.push_back({"local", "Voice 1", local, true});
    for (size_t i = 0; i < voices.size(); ++i)
        result.lanes.push_back({"voice" + std::to_string(i + 2), "Voice " + std::to_string(i + 2), voices[i], true});
    if (hostMode)
        for (size_t i = 0; i < hostLaneNames.size(); ++i)
            if (hostLaneNames[i].isNotEmpty()) result.lanes[i].name += " / " + hostLaneNames[i].toStdString();
    if (hostMode) result.lanes.insert(result.lanes.end(), overflowHostLanes.begin(), overflowHostLanes.end());
    else result.lanes.push_back({"shared", "Shared", sharedSnapshot.shared, true});
    if (!hostMode) for (const auto& peer : sharedSnapshot.peers)
        if (peer.id != store.instanceId())
            result.lanes.push_back({peer.id.toStdString(), peer.label.isNotEmpty() ? peer.label.toStdString()
                : "Local " + peer.id.substring(0, 6).toStdString(), peer.lane, false});
    for (auto& lane : result.lanes) {
        lane.reference = lane.id == voiceReference;
        if (const auto slot = voiceSlot(lane.id)) lane.useAligned = alignedVoices[*slot];
        lane.hasAligned = std::any_of(lane.clips.begin(), lane.clips.end(), hasAlignedReference);
        if (const auto status = renders.find(lane.id); status != renders.end()) {
            lane.aligning = status->second.working;
            lane.alignmentMessage = status->second.message;
        }
        for (auto& clip : lane.clips) resolveVersion(clip, lane.useAligned);
    }
    return result;
}

bool AlignReferenceController::changeGroup(const juce::String& id, bool seed)
{
    if (hostMode) return false;
    auto oldShared = seed ? sharedSnapshot.shared : ReferenceLane{};
    const auto previousGroup = store.groupId();
    if (!store.setGroup(id)) return false;
    if (id.isNotEmpty() &&
        ((seed && !oldShared.empty() && !store.seedSharedIfMissing(oldShared)) || !store.publishLocal(local)))
    {
        if (store.setGroup(previousGroup) && previousGroup.isNotEmpty()) store.publishLocal(local);
        return false;
    }
    ++revision;
    sharedSnapshot = {};
    if (id.isNotEmpty())
        refreshStore();
    return true;
}

bool AlignReferenceController::setMode(bool enabled)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (enabled && store.groupId().isEmpty() && !changeGroup(ReferenceStore::newId(), false)) return false;
    shared = enabled;
    activeLane = shared ? "shared" : "local";
    updateGuide();
    return true;
}

bool AlignReferenceController::join(const std::string& id)
{
    const auto group = juce::String(id).trim();
    std::lock_guard<std::mutex> lock(mutex);
    if (group.isEmpty() || !changeGroup(group, false)) return false;
    shared = true;
    activeLane = "shared";
    updateGuide();
    return true;
}

bool AlignReferenceController::selectLane(const std::string& id)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!findLane(id)) return false;
    if (id == "shared" && store.groupId().isEmpty() && !changeGroup(ReferenceStore::newId(), false)) return false;
    activeLane = id;
    if (id == "local" || id == "shared") shared = id == "shared";
    updateGuide();
    return true;
}

bool AlignReferenceController::edit(const std::string& id, const std::function<bool(ReferenceLane&)>& action)
{
    const auto sep = id.starts_with("detail/") ? id.find('/', 7) : std::string::npos;
    const auto parent = sep == std::string::npos ? id : id.substr(7, sep - 7);
    if (parent == "shared") return editLane(id, action);
    History before{local, voices, alignedVoices};
    if (!editLane(id, action)) return false;
    if (history.size() >= 32) history.erase(history.begin());
    history.push_back(std::move(before));
    return true;
}

AlignReferenceController::ReferenceLane AlignReferenceController::audibleLane(const std::string& id) const
{
    if (id.starts_with("detail/")) {
        const auto sep = id.find('/', 7);
        if (sep == std::string::npos) return {};
        for (const auto& clip : audibleLane(id.substr(7, sep - 7)))
            if (clip.id == id.substr(sep + 1)) return clipEvents(clip);
        return {};
    }
    const auto* lane = findLane(id);
    if (!lane) return {};
    auto audible = *lane;
    const auto slot = voiceSlot(id);
    for (auto& clip : audible) resolveVersion(clip, slot && alignedVoices[*slot]);
    return audible;
}

void AlignReferenceController::swapModeBanks()
{
    std::swap(local, dormant.first);
    std::swap(voices, dormant.rest);
    std::swap(alignedVoices, dormant.aligned);
    std::swap(history, dormantHistory);
    std::swap(voiceReference, dormantReference);
    std::swap(activeLane, dormantActive);
    std::swap(shared, dormantShared);
    // Pending edits are scoped to one acquisition mode.
    clearRenders();
    ++referenceRevision;
    ++revision;
    latestImport = {};
    hostMode = !hostMode;
}
void AlignReferenceController::setHostTempo(heaven::align::TempoMap map)
{
    std::lock_guard lock(mutex);
    if (!hostMode || map.observations().empty()) return;
    tempo = std::move(map);
    authoritativeHostTempo = true;
    ++revision;
}
void AlignReferenceController::setHostMode(bool enabled)
{
    {
        std::lock_guard lock(mutex);
        if (hostMode == enabled) return;
        swapModeBanks();
        authoritativeHostTempo = false;
        if (!hostMode && store.groupId().isNotEmpty()) store.publishLocal(local);
        updateGuide();
    }
    changed();
}

void AlignReferenceController::invalidateHostGuide()
{
    std::lock_guard lock(mutex);
    if (!hostMode) return;
    ++referenceRevision;
    ++revision;
}

juce::String AlignReferenceController::importHostRegions(ReferenceLane clips, bool guide, juce::String laneName, bool* succeeded)
{
    return importHostGroups({{std::move(laneName), std::move(clips)}}, guide, succeeded);
}
juce::String AlignReferenceController::importHostGroups(std::vector<HostRegionGroup> groups, bool guide, bool* succeeded)
{
    if (succeeded) *succeeded = false;
    std::erase_if(groups, [](const auto& group) { return group.clips.empty(); });
    if (groups.empty()) return "No readable host regions selected.";
    if (guide && groups.size() > 1) return "Select regions from one reference track.";
    size_t count = 0;
    std::vector<size_t> importedSlots;
    {
        std::lock_guard lock(mutex);
        drainClock();
        if (!hostMode) return "Switch to ARA mode first.";
        if (!authoritativeHostTempo && !observedTransport.load(std::memory_order_relaxed) && tempo.observations().empty())
            return "No host tempo map available. Play the DAW briefly before binding regions.";
        const auto preferred = voiceSlot(activeLane);
        if (!preferred) return "Select a voice lane before importing host regions.";
        const auto beatAt = [this](double seconds) {
            double lo = -1.0, hi = 1.0;
            while (tempo.secondsAt(lo) > seconds && lo > -1e9) lo *= 2;
            while (tempo.secondsAt(hi) < seconds && hi < 1e9) hi *= 2;
            for (int i = 0; i < 50; ++i) {
                const auto mid = (lo + hi) / 2;
                if (tempo.secondsAt(mid) < seconds) lo = mid; else hi = mid;
            }
            return (lo + hi) / 2;
        };
        const auto bindingKey = [](const std::string& id) { return id.substr(0, id.rfind('-')); };
        std::array<ReferenceLane, 8> pending;
        pending[0] = local;
        std::copy(voices.begin(), voices.end(), pending.begin() + 1);
        auto names = hostLaneNames;
        std::array<bool, 8> used{};
        for (auto& group : groups) {
            std::optional<size_t> destination;
            for (const auto& clip : group.clips)
                for (size_t slot = 0; slot < pending.size(); ++slot)
                    if (std::any_of(pending[slot].begin(), pending[slot].end(), [&](const auto& old) { return bindingKey(old.id) == bindingKey(clip.id); })) {
                        if (destination && *destination != slot) return "Selected regions already belong to different voice lanes.";
                        destination = slot;
                    }
            if (!destination && importedSlots.empty()) destination = preferred;
            if (!destination)
                for (size_t slot = 0; slot < pending.size(); ++slot)
                    if (!used[slot] && names[slot] == group.name && names[slot].isNotEmpty()) { destination = slot; break; }
            if (!destination)
                for (size_t delta = 0; delta < pending.size(); ++delta) {
                    const size_t slot = (*preferred + delta) % pending.size();
                    if (!used[slot] && pending[slot].empty()) { destination = slot; break; }
                }
            if (!destination || used[*destination]) return "No free voice lane for every selected host track.";
            auto& lane = pending[*destination];
            for (auto& clip : group.clips) {
                const auto start = clip.beat;
                const auto duration = clip.beats;
                const auto first = beatAt(start);
                clip.beats = beatAt(start + duration) - first;
                clip.beat = first;
                for (const auto& point : tempo.observations())
                    if (point.beat > first + 1e-8 && point.beat < first + clip.beats - 1e-8)
                        clip.sourceWarp.emplace_back(point.beat - first, clip.sourceOffset + (point.seconds - start) * clip.sourceDuration / duration);
                ++count;
                if (std::any_of(lane.begin(), lane.end(), [&](const auto& old) { return old.id == clip.id; })) continue;
                std::erase_if(lane, [&](const auto& old) { return bindingKey(old.id) == bindingKey(clip.id); });
                if (std::any_of(lane.begin(), lane.end(), [&](const auto& old) {
                        return old.beat < clip.beat + clip.beats && clip.beat < old.beat + old.beats;
                    }) || !addReferenceClip(lane, clip)) return "Host regions overlap existing audio in a voice lane. Choose an empty lane.";
            }
            names[*destination] = group.name;
            used[*destination] = true;
            importedSlots.push_back(*destination);
        }
        if (history.size() >= 32) history.erase(history.begin());
        history.push_back({local, voices, alignedVoices});
        local = std::move(pending[0]);
        std::move(pending.begin() + 1, pending.end(), voices.begin());
        hostLaneNames = std::move(names);
        latestImport = groups.back().clips.back();
        if (guide) {
            const auto slot = importedSlots.front();
            voiceReference = slot ? "voice" + std::to_string(slot + 1) : "local";
            ++referenceRevision;
        }
        ++revision;
        if (!hostMode && store.groupId().isNotEmpty()) store.publishLocal(local);
        updateGuide();
    }
    if (!guide && importedVoice)
        for (const auto slot : importedSlots) importedVoice(slot);
    changed();
    if (succeeded) *succeeded = true;
    return juce::String(int(count)) + (guide ? " host reference region(s)." : " host dub region(s) in " + juce::String(int(importedSlots.size())) + " lane(s).");
}

bool AlignReferenceController::syncHostGroups(std::vector<HostRegionGroup> groups,
    const std::unordered_map<std::string, std::string>& versions, const std::vector<std::string>& live, size_t& overflow)
{
    const auto key = [](const std::string& id) {
        if (!id.starts_with("ara-")) return std::string{};
        const auto first = id.find('-', 4), last = id.rfind('-');
        return first != std::string::npos && last > first ? id.substr(first + 1, last - first - 1) : std::string{};
    };
    bool didChange = false;
    {
        std::lock_guard lock(mutex);
        drainClock();
        if (!hostMode || (!authoritativeHostTempo && !observedTransport.load(std::memory_order_relaxed) && tempo.observations().empty())) return false;
        const auto beatAt = [this](double seconds) {
            double lo = -1.0, hi = 1.0;
            while (tempo.secondsAt(lo) > seconds && lo > -1e9) lo *= 2;
            while (tempo.secondsAt(hi) < seconds && hi < 1e9) hi *= 2;
            for (int i = 0; i < 50; ++i) {
                const auto mid = (lo + hi) / 2;
                if (tempo.secondsAt(mid) < seconds) lo = mid; else hi = mid;
            }
            return (lo + hi) / 2;
        };
        std::array<ReferenceLane, 8> old, next;
        old[0] = local;
        std::copy(voices.begin(), voices.end(), old.begin() + 1);
        auto names = hostLaneNames;
        auto laneKeys = hostLaneKeys;
        std::array<bool, 8> used{};
        std::unordered_map<std::string, std::string> nextVersions;
        std::vector<ReferenceViewLane> extra;
        for (size_t slot = 0; slot < old.size(); ++slot)
            for (const auto& clip : old[slot]) {
                const auto binding = key(clip.id);
                if (binding.empty()) next[slot].push_back(clip);
                else if (std::find(live.begin(), live.end(), binding) != live.end()
                    && !std::any_of(groups.begin(), groups.end(), [&](const auto& group) {
                        return std::any_of(group.clips.begin(), group.clips.end(), [&](const auto& current) { return key(current.id) == binding; });
                    })) {
                    // A host may temporarily revoke sample access. Retain the edit until the item is available again.
                    next[slot].push_back(clip);
                    if (const auto found = hostSourceVersions.find(clip.id); found != hostSourceVersions.end()) nextVersions.emplace(*found);
                }
            }
        for (auto& group : groups) {
            std::optional<size_t> preferred;
            for (size_t slot = 0; slot < old.size() && !preferred; ++slot)
                if (!used[slot] && std::any_of(old[slot].begin(), old[slot].end(), [&](const auto& existing) {
                    return !key(existing.id).empty() && std::any_of(group.clips.begin(), group.clips.end(), [&](const auto& current) { return key(existing.id) == key(current.id); });
                })) preferred = slot;
            if (!preferred) for (size_t slot = 0; slot < old.size(); ++slot)
                if (!used[slot] && laneKeys[slot] == group.sequenceKey && !group.sequenceKey.empty()) { preferred = slot; break; }
            if (!preferred) for (size_t slot = 0; slot < old.size(); ++slot)
                if (!used[slot] && next[slot].empty()) { preferred = slot; break; }
            ReferenceLane lane;
            for (auto clip : group.clips) {
                const auto start = clip.beat, duration = clip.beats;
                clip.beat = beatAt(start);
                clip.beats = beatAt(start + duration) - clip.beat;
                for (const auto& point : tempo.observations())
                    if (point.beat > clip.beat + 1e-8 && point.beat < clip.beat + clip.beats - 1e-8)
                        clip.sourceWarp.emplace_back(point.beat - clip.beat, clip.sourceOffset + (point.seconds - start) * clip.sourceDuration / duration);
                const auto version = versions.find(clip.id);
                for (const auto& laneBefore : old) {
                    const auto prior = std::find_if(laneBefore.begin(), laneBefore.end(), [&](const auto& existing) { return key(existing.id) == key(clip.id); });
                    if (prior == laneBefore.end()) continue;
                    const auto previousVersion = hostSourceVersions.find(prior->id);
                    const bool exact = prior->id.substr(prior->id.rfind('-')) == clip.id.substr(clip.id.rfind('-'));
                    const bool moved = version != versions.end() && previousVersion != hostSourceVersions.end()
                        && version->second == previousVersion->second && std::abs(prior->beats - clip.beats) < 1e-8;
                    if (exact || moved) {
                        const auto id = clip.id;
                        const auto beat = clip.beat;
                        clip = *prior; clip.id = id; clip.beat = beat;
                    }
                    break;
                }
                if (version != versions.end()) nextVersions[clip.id] = version->second;
                if (validReferenceClip(clip)) lane.push_back(std::move(clip));
            }
            std::sort(lane.begin(), lane.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
            bool fits = bool(preferred);
            if (fits) {
                auto combined = next[*preferred];
                for (const auto& clip : lane) {
                    if (std::any_of(combined.begin(), combined.end(), [&](const auto& prior) { return prior.beat < clip.beat + clip.beats && clip.beat < prior.beat + prior.beats; })) { fits = false; break; }
                    combined.push_back(clip);
                }
                if (fits) {
                    std::sort(combined.begin(), combined.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
                    next[*preferred] = std::move(combined);
                    names[*preferred] = group.name; laneKeys[*preferred] = group.sequenceKey; used[*preferred] = true;
                }
            }
            if (!fits) extra.push_back({"ara-overflow-" + std::to_string(extra.size()), group.name.toStdString(), std::move(lane), false});
        }
        for (size_t slot = 0; slot < old.size(); ++slot)
            if (!used[slot] && next[slot].empty()) { names[slot].clear(); laneKeys[slot].clear(); }
        overflow = extra.size();
        didChange = next != old || names != hostLaneNames || laneKeys != hostLaneKeys || extra.size() != overflowHostLanes.size();
        if (!didChange) for (size_t i = 0; i < extra.size(); ++i)
            if (extra[i].clips != overflowHostLanes[i].clips || extra[i].name != overflowHostLanes[i].name) { didChange = true; break; }
        hostSourceVersions = std::move(nextVersions);
        if (didChange) {
            if (viewport.visibleBeats <= 0.0 && std::all_of(old.begin(), old.end(), [](const auto& lane) { return lane.empty(); })) ++viewportRestoreRevision;
            if (!voiceSlot(activeLane)) activeLane = "local";
            local = std::move(next[0]);
            std::move(next.begin() + 1, next.end(), voices.begin());
            hostLaneNames = std::move(names); hostLaneKeys = std::move(laneKeys); overflowHostLanes = std::move(extra);
            history.clear(); clearRenders();
            if (const auto slot = voiceSlot(voiceReference); !slot || (slot.value() == 0 ? local.empty() : voices[*slot - 1].empty())) {
                if (!local.empty()) voiceReference = "local";
                else for (size_t i = 0; i < voices.size(); ++i) if (!voices[i].empty()) { voiceReference = "voice" + std::to_string(i + 2); break; }
            }
            ++referenceRevision; ++revision;
            updateGuide();
        }
    }
    if (didChange) changed();
    return true;
}

bool AlignReferenceController::copyVoiceLanes(uint64_t& previous, std::array<ReferenceLane, 8>& out, TempoMap* clock)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (previous == revision) return false;
    previous = revision;
    out[0] = audibleLane("local");
    for (size_t i = 1; i < out.size(); ++i) out[i] = audibleLane("voice" + std::to_string(i + 1));
    if (clock) *clock = tempo;
    return true;
}

bool AlignReferenceController::editLane(const std::string& id, const std::function<bool(ReferenceLane&)>& action)
{
    if (id.starts_with("detail/")) {
        const auto sep = id.find('/', 7);
        if (sep == std::string::npos) return false;
        return editLane(id.substr(7, sep - 7), [&](ReferenceLane& parent) {
            for (auto& clip : parent) {
                if (clip.id != id.substr(sep + 1)) continue;
                auto events = clipEvents(clip);
                if (!action(events)) return false;
                if (clip.id.starts_with("ara-"))
                    for (const auto& event : events)
                        if (event.beat < -1e-8 || event.beat + event.beats > clip.beats + 1e-8) return false;
                auto result = clip;
                result.container = true;
                result.events = std::move(events);
                if (!clip.container) result.aligned.reset();
                result.samples.reset();
                result.rightSamples.reset();
                result.sourceWarp.clear();
                result.backingWarp.clear();
                if (!validReferenceClip(result)) return false;
                clip = std::move(result);
                return true;
            }
            return false;
        });
    }
    if (id == "local" || extraVoice(id))
    {
        auto& dst = id == "local" ? local : voices[id.back() - '2'];
        auto candidate = dst;
        if (!action(candidate)) return false;
        for (const auto& clip : dst) {
            if (!clip.id.starts_with("ara-")) continue;
            const auto match = std::find_if(candidate.begin(), candidate.end(), [&](const auto& item) { return item.id == clip.id; });
            // Host owns the outer item placement and extent. The detail editor can change its events.
            if (match == candidate.end() || match->beat != clip.beat || match->beats != clip.beats) return false;
        }
        dst = std::move(candidate);
        ++revision;
        if (!hostMode && store.groupId().isNotEmpty()) store.publishLocal(local);
        updateGuide();
        return true;
    }
    if (id != "shared" || hostMode) return false;
    if (store.groupId().isEmpty() && !changeGroup(ReferenceStore::newId(), false)) return false;
    if (!store.editShared(action)) return false;
    refreshStore();
    return true;
}

bool AlignReferenceController::setVoiceReference(const std::string& id)
{
    std::lock_guard lock(mutex);
    if (!voiceSlot(id)) return false;
    if (voiceReference == id) return true;
    voiceReference = id;
    ++referenceRevision;
    ++revision;
    return true;
}

bool AlignReferenceController::setReference()
{
    std::lock_guard<std::mutex> lock(mutex);
    const auto capture = session.referenceCapture();
    if (!capture.samples || capture.timing.beats <= 0.0) return false;
    const auto dst = shared ? "shared" : "local";
    return edit(dst, [&](ReferenceLane& lane) {
        return addReferenceClip(lane, {juce::Uuid().toString().toStdString(), capture.timing.beat, capture.timing.beats, 0.0,
            double(capture.samples->size()) / capture.rate, capture.rate, capture.samples, capture.timing.sourceWarp});
    });
}

bool AlignReferenceController::transfer(const std::string& sourceId, const std::string& clipId,
    const std::string& targetId, double beat, bool copy)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!std::isfinite(beat)) return false;
    if (sourceId == targetId && !copy)
        return edit(sourceId, [&](auto& lane) { return moveReferenceClip(lane, clipId, beat); });
    const auto* source = findLane(sourceId);
    if (!source) return false;
    const auto clip = std::find_if(source->begin(), source->end(), [&](const auto& item) { return item.id == clipId; });
    if (clip == source->end()) return false;
    if (!copy && clip->id.starts_with("ara-")) return false;
    auto duplicate = *clip;
    duplicate.id = juce::Uuid().toString().toStdString();
    duplicate.beat = beat;
    if (copy) return edit(targetId, [&](auto& lane) { return addReferenceClip(lane, std::move(duplicate)); });
    if ((extraVoice(sourceId) || sourceId == "local") && (extraVoice(targetId) || targetId == "local")) {
        return edit(targetId, [&](auto& lane) {
            if (!addReferenceClip(lane, duplicate)) return false;
            auto& from = sourceId == "local" ? local : voices[sourceId.back() - '2'];
            std::erase_if(from, [&](const auto& item) { return item.id == clipId; });
            return true;
        });
    }
    if (sourceId == "local" && targetId == "shared")
    {
        if (!edit("shared", [&](auto& lane) { return addReferenceClip(lane, duplicate); })) return false;
        return edit("local", [&](auto& lane) {
            std::erase_if(lane, [&](const auto& item) { return item.id == clipId; });
            return true;
        });
    }
    if (sourceId == "shared" && targetId == "local")
    {
        auto candidate = local;
        if (!addReferenceClip(candidate, std::move(duplicate)) || !edit("shared", [&](auto& lane) {
            return std::erase_if(lane, [&](const auto& item) {
                return item.id == clipId && item.beat == clip->beat && item.beats == clip->beats;
            }) != 0;
        })) return false;
        return edit("local", [&](auto& lane) { lane = std::move(candidate); return true; });
    }
    return false;
}

void AlignReferenceController::render(const std::string& id, double first, double last,
                                     std::function<void(juce::File)> complete, const std::string& clipId)
{
    ReferenceLane lane;
    TempoMap clock;
    {
        std::lock_guard<std::mutex> lock(mutex);
        drainClock();
        lane = audibleLane(id);
        if (!clipId.empty()) {
            std::erase_if(lane, [&](const auto& clip) { return clip.id != clipId; });
            if (!lane.empty()) { first = lane.front().beat; last = first + lane.front().beats; }
            else first = last = 0;
        }
        if (id.starts_with("detail/")) {
            const auto slash = id.find('/', 7);
            if (slash != std::string::npos)
                if (const auto* parent = findLane(id.substr(7, slash - 7)))
                    for (const auto& clip : *parent) if (clip.id == id.substr(slash + 1)) {
                        first += clip.beat;
                        last += clip.beat;
                        for (auto& event : lane) event.beat += clip.beat;
                    }
        }
        clock = tempo;
    }
    const auto rate = unsigned(renderRate.load(std::memory_order_relaxed));
    exports.addJob([lane = std::move(lane), clock = std::move(clock), first, last, rate, done = std::move(complete)]() {
        juce::File result;
        try {
            auto audio = renderReferenceStereo(lane, first, last, rate, [&clock](double beat) { return clock.secondsAt(beat); });
            if (!audio.first.empty())
                if (const auto path = exportFile(); path != juce::File{} && writeAlignedStereoWav(audio.first, audio.second, rate, path)) result = path;
        } catch (const std::exception&) {
            // An oversized or unwritable render leaves the selection available to retry.
        }
        juce::MessageManager::callAsync([done, result] { done(result); });
    });
}

void AlignReferenceController::process(RenderAction action, const std::string& lane, const std::string& clipId,
                                        std::function<void(juce::String)> done)
{
    const auto sep = lane.starts_with("detail/") ? lane.find('/', 7) : std::string::npos;
    const auto parentId = sep == std::string::npos ? lane : lane.substr(7, sep - 7);
    const auto containerId = sep == std::string::npos ? std::string{} : lane.substr(sep + 1);
    ReferenceLane original, guide, targets;
    TempoMap clock;
    std::string guideId;
    double origin = 0;
    uint64_t guideRevision = 0, job = 0;
    const bool tuning = action == RenderAction::tune;
    const auto tune = tuning && tuneSnapshot ? tuneSnapshot() : std::optional<AlignTuneSnapshot>{};
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    juce::String error;
    {
        std::lock_guard lock(mutex);
        drainClock();
        if (tuning && !tune) error = "Enable a connected Tune effect with a nonzero Mix.";
        else if (parentId == voiceReference) error = "Choose another reference before processing this lane.";
        else if (!voiceSlot(parentId) && parentId != "shared") error = "Select a clip on an editable lane.";
        else if (const auto* found = findLane(parentId)) original = *found;
        if (error.isEmpty()) {
            if (!tuning) {
                guideId = voiceReference;
                guideRevision = referenceRevision;
                guide = audibleLane(guideId);
            }
            if (const auto* found = findLane(lane)) targets = *found;
            if (!clipId.empty()) std::erase_if(targets, [&](const auto& clip) { return clip.id != clipId; });
            if (sep != std::string::npos)
                for (const auto& container : original)
                    if (container.id == containerId) origin = container.beat;
            if (targets.empty()) error = "There are no audio clips to process.";
            else if (!tuning && guide.empty()) error = "The reference lane has no audio.";
        }
        if (error.isEmpty()) {
            clock = tempo;
            job = ++nextRenderJob;
            auto& current = renders[parentId];
            if (current.cancel) current.cancel->store(true);
            current = {job, true, tuning ? "Tuning…" : "Aligning…", cancelled};
        } else if (!renders[parentId].working) {
            renders[parentId] = {0, false, error};
        }
        ++revision;
    }
    if (error.isNotEmpty()) {
        if (done) done(error);
        return;
    }

    const auto rate = unsigned(renderRate.load(std::memory_order_relaxed));
    const auto settings = session.settings();
    alignment.addJob([this, lane, parentId, clipId, original = std::move(original), guide = std::move(guide),
                      targets = std::move(targets), clock = std::move(clock), guideId, guideRevision,
                      job, origin, rate, settings, tune, cancelled, done = std::move(done)]() mutable {
        int rendered = 0, skipped = 0;
        juce::String message;
        ReferenceLane results;
        try {
            for (auto& clip : targets) {
                if (cancelled->load()) return;
                bool renderedClip = false;
                if (clip.container && !clip.aligned) {
                    for (auto& event : clip.events) {
                        if (event.beat >= clip.beats || event.beat + event.beats <= 0) continue;
                        if (auto version = processAudio(event, origin + clip.beat, guide, clock, rate, settings, tune, *cancelled)) {
                            event.aligned = std::move(version);
                            event.versionOverride = false;
                            renderedClip = true;
                        } else {
                            // Keep the entire old compound version on failure.
                            renderedClip = false;
                            ++skipped;
                            break;
                        }
                    }
                } else if (auto version = processAudio(clip, origin, guide, clock, rate, settings, tune, *cancelled)) {
                    clip.aligned = std::move(version);
                    // This aggregate result includes the whole old version.
                    for (auto& event : clip.events) event.versionOverride = false;
                    renderedClip = true;
                }
                if (!renderedClip) {
                    if (!clip.container || clip.events.empty()) ++skipped;
                    continue;
                }
                clip.useAligned = true;
                clip.versionOverride = !clipId.empty() || !voiceSlot(lane);
                results.push_back(std::move(clip));
                ++rendered;
            }
        } catch (const std::exception&) {
            results.clear();
            message = tune ? "Tune failed. Previous versions are still available."
                           : "Alignment failed. Previous versions are still available.";
        }
        bool attached = false;
        {
            std::lock_guard lock(mutex);
            const auto current = renders.find(parentId);
            if (current == renders.end() || current->second.job != job || cancelled->load() || cancelRenders.load()) return;
            const auto* destination = findLane(parentId);
            if (message.isEmpty()) {
                const bool guideChanged = !tune && (guideRevision != referenceRevision || guide != audibleLane(guideId));
                if (guideChanged || !destination || *destination != original) {
                    message = "Render discarded because the clips or reference changed.";
                } else if (rendered == 0) {
                    message = tune ? "No clips could be tuned."
                                   : "No clips could be aligned. Check for audible overlapping reference audio.";
                } else {
                    attached = edit(lane, [&](auto& clips) {
                        for (auto& clip : clips) {
                            const auto next = std::find_if(results.begin(), results.end(),
                                [&](const auto& result) { return result.id == clip.id; });
                            if (next != results.end()) clip = std::move(*next);
                        }
                        return true;
                    });
                    if (!attached) message = "Processed audio could not be saved.";
                    else if (clipId.empty())
                        if (const auto slot = voiceSlot(lane)) alignedVoices[*slot] = true;
                }
            }
            current->second.working = false;
            const auto resultLabel = tune ? " tuned" : " aligned";
            current->second.message = message.isNotEmpty() ? message : juce::String(rendered) + resultLabel;
            if (attached && skipped > 0) {
                message = juce::String(rendered) + resultLabel + ", " + juce::String(skipped) + " skipped.";
                if (!tune) message += " Check for audible overlapping reference audio.";
                current->second.message = message;
            }
            ++revision;
        }
        juce::MessageManager::callAsync([flag = alive, notify = changed, attached, done = std::move(done), message] {
            if (!flag->load(std::memory_order_acquire)) return;
            if (attached) notify();
            if (done) done(message);
        });
    });
}

void AlignReferenceController::clearRenders()
{
    for (auto& [lane, render] : renders)
        if (render.cancel) render.cancel->store(true);
    renders.clear();
}

ReferenceViewCallbacks AlignReferenceController::callbacks()
{
    ReferenceViewCallbacks cb;
    cb.readBeat = [this] { return playheadBeat.load(std::memory_order_relaxed); };
    cb.snapshot = [this] { return snapshot(); };
    cb.tuneClip = [this](const auto& lane, const auto& id, auto done) {
        process(RenderAction::tune, lane, id, std::move(done));
    };
    cb.tuneLane = [this](const auto& lane, auto done) {
        process(RenderAction::tune, lane, {}, std::move(done));
    };
    cb.saveViewport = [this](ReferenceViewport next, std::uint64_t restoreRevision) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (restoreRevision != viewportRestoreRevision || next == viewport) return;
            viewport = next;
        }
        changed();
    };
    cb.setShared = [this](bool on) { if (setMode(on)) changed(); };
    cb.join = [this](const std::string& id) { const bool ok = join(id); if (ok) changed(); return ok; };
    cb.selectReferenceLane = [this](const std::string& id) { if (selectLane(id)) changed(); };
    cb.leaveWithNewGroup = [this] {
        bool ok;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ok = changeGroup(ReferenceStore::newId(), true);
        }
        if (ok) changed();
    };
    cb.setReference = [this] { const bool ok = setReference(); if (ok) changed(); return ok; };
    cb.importFiles = [this](const std::string& laneId, double beat, juce::StringArray paths,
                            std::function<void(juce::String)> done) {
        exports.addJob([this, laneId, beat, paths = std::move(paths), done = std::move(done)]() mutable {
            juce::String error;
            ReferenceLane clips;
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            for (const auto& path : paths) {
                const juce::File file(path);
                if (file.hasFileExtension("bwclip")) { error = "Render the clip in Bitwig and drop the resulting audio. A .bwclip can refer to multiple sources and edits."; break; }
                std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
                if (!reader || reader->lengthInSamples <= 0 || reader->lengthInSamples > ReferenceStore::maxAssetSamples()
                    || reader->sampleRate < 8000 || reader->sampleRate > 384000 || reader->numChannels == 0 || reader->numChannels > 2) {
                    error = "Could not read audio file: " + file.getFileName(); break;
                }
                const int frames = int(reader->lengthInSamples);
                juce::AudioBuffer<float> buffer(int(std::min(reader->numChannels, 2u)), frames);
                if (!reader->read(&buffer, 0, frames, 0, true, true)) { error = "Could not decode: " + file.getFileName(); break; }
                auto samples = std::make_shared<std::vector<float>>(size_t(frames));
                auto right = buffer.getNumChannels() == 2 ? std::make_shared<std::vector<float>>(size_t(frames)) : nullptr;
                for (int i = 0; i < frames; ++i) {
                    (*samples)[size_t(i)] = buffer.getSample(0, i);
                    if (right) (*right)[size_t(i)] = buffer.getSample(1, i);
                }
                clips.push_back({juce::Uuid().toString().toStdString(), 0, 0, 0,
                    double(frames) / reader->sampleRate, unsigned(reader->sampleRate), samples, {}, right});
            }
            if (error.isEmpty() && clips.empty()) error = "No audio files were provided.";
            if (error.isEmpty()) {
                std::lock_guard<std::mutex> lock(mutex);
                drainClock();
                double cursor = std::max(0.0, beat);
                for (auto& clip : clips) {
                    clip.beat = cursor;
                    const double target = tempo.secondsAt(cursor) + clip.sourceDuration;
                    double lo = cursor, hi = cursor + std::max(1.0, clip.sourceDuration * 8.0);
                    while (tempo.secondsAt(hi) < target && hi - cursor < 1e9) hi = cursor + 2.0 * (hi - cursor);
                    for (int i = 0; i < 50; ++i) { const auto mid = (lo + hi) * 0.5; if (tempo.secondsAt(mid) < target) lo = mid; else hi = mid; }
                    clip.beats = hi - cursor;
                    cursor = hi;
                }
                if (!std::isfinite(beat) || !edit(laneId, [&](auto& lane) {
                    auto copy = lane;
                    for (const auto& clip : clips) if (!addReferenceClip(copy, clip)) return false;
                    lane = std::move(copy);
                    return true;
                })) error = "Could not add audio to this lane.";
                else latestImport = clips.back();
            }
            juce::MessageManager::callAsync([done = std::move(done), error, flag = alive, notify = changed,
                                             slot = voiceSlot(laneId), activate = importedVoice] {
                if (!flag->load(std::memory_order_acquire)) return;
                if (error.isEmpty()) {
                    if (slot && activate) activate(*slot);
                    notify();
                }
                if (done) done(error);
            });
        });
    };
    cb.useAligned = [this](const std::string& lane, const std::string& id, bool enabled) {
        {
            std::lock_guard lock(mutex);
            if (!edit(lane, [&](auto& clips) {
                for (auto& clip : clips)
                    if (clip.id == id && hasAlignedReference(clip)) {
                        clip.versionOverride = true;
                        clip.useAligned = enabled;
                        for (auto& event : clip.events) event.versionOverride = false;
                        return true;
                    }
                return false;
            })) return false;
        }
        changed();
        return true;
    };
    cb.alignClip = [this](const std::string& lane, const std::string& id, std::function<void(juce::String)> done) {
        if (!id.empty()) process(RenderAction::align, lane, id, std::move(done));
    };
    cb.alignLane = [this](const std::string& lane, std::function<void(juce::String)> done) {
        process(RenderAction::align, lane, {}, std::move(done));
    };
    cb.setVoiceReference = [this](const std::string& lane) {
        const auto ok = setVoiceReference(lane);
        if (ok) changed();
        return ok;
    };
    cb.useLaneAligned = [this](const std::string& lane, bool enabled) {
        const auto slot = voiceSlot(lane);
        if (!slot) return false;
        {
            std::lock_guard lock(mutex);
            if (alignedVoices[*slot] == enabled) {
                const auto* clips = findLane(lane);
                if (!clips) return false;
                if (std::none_of(clips->begin(), clips->end(), [](const auto& clip) {
                    return clip.versionOverride || std::any_of(clip.events.begin(), clip.events.end(),
                        [](const auto& event) { return event.versionOverride; });
                })) return true;
            }
            if (!edit(lane, [&](auto& clips) {
                alignedVoices[*slot] = enabled;
                for (auto& clip : clips) {
                    clip.versionOverride = false;
                    for (auto& event : clip.events) event.versionOverride = false;
                }
                return true;
            })) return false;
        }
        changed();
        return true;
    };
    cb.undo = [this] {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (history.empty()) return false;
            local = std::move(history.back().first);
            voices = std::move(history.back().rest);
            alignedVoices = history.back().aligned;
            history.pop_back();
            ++revision;
            if (!hostMode && store.groupId().isNotEmpty()) store.publishLocal(local);
            updateGuide();
        }
        changed();
        return true;
    };
    cb.fade = [this](const std::string& id, const std::string& key, bool right, double width, double curve) {
        if (!std::isfinite(width) || !std::isfinite(curve)) return false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!edit(id, [&](ReferenceLane& lane) {
                for (auto it = lane.begin(); it != lane.end(); ++it) {
                    if (it->id != key) continue;
                    auto apply = [&](ReferenceClip& clip, bool out) {
                        (out ? clip.fadeOut : clip.fadeIn) = std::clamp(width, -1.0, clip.beats * 0.5);
                        (out ? clip.curveOut : clip.curveIn) = std::clamp(curve, -1.0, 1.0);
                    };
                    apply(*it, right);
                    if (right && it + 1 != lane.end() && (it + 1)->beat - it->beat - it->beats <= 0.1)
                        apply(*(it + 1), false);
                    if (!right && it != lane.begin() && it->beat - (it - 1)->beat - (it - 1)->beats <= 0.1)
                        apply(*(it - 1), true);
                    return true;
                }
                return false;
            })) return false;
        }
        changed();
        return true;
    };
    cb.mute = [this](const std::string& id, const std::string& key) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!edit(id, [&](ReferenceLane& lane) {
                for (auto& clip : lane)
                    if (clip.id == key) { clip.muted = !clip.muted; return true; }
                return false;
            })) return false;
        }
        changed();
        return true;
    };
    cb.draw = [this](const std::string& id, double first, double last, const std::string& from, const std::string& key) {
        if (!(last > first) || !std::isfinite(last - first)) return false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ReferenceClip seed;
            const bool detail = id.starts_with("detail/");
            if (detail && key.empty() && latestImport.samples) seed = latestImport;
            if (seed.id.empty()) if (const auto* lane = findLane(from))
                for (const auto& clip : *lane) if (clip.id == key) seed = clip;
            if (detail && seed.id.empty()) {
                const auto* lane = findLane(id);
                if (!lane || lane->empty()) return false;
                seed = lane->back();
            }
            if (!key.empty() && seed.id.empty()) return false;
            ReferenceClip result;
            result.id = juce::Uuid().toString().toStdString();
            result.container = true;
            result.beat = first;
            result.beats = last - first;
            if (seed.beats > 0) {
                const auto events = clipEvents(seed);
                const int repetitions = detail && key.empty() ? 1 : 4096;
                if (repetitions != 1 && result.beats / seed.beats > repetitions) return false;
                for (int i = 0; i * seed.beats < result.beats && i < repetitions; ++i) {
                    const double offset = i * seed.beats;
                    for (const auto& event : events) {
                        auto piece = referenceSlice(event, 0, std::min(seed.beats, result.beats - offset));
                        if (!validReferenceClip(piece)) continue;
                        piece.beat += offset;
                        piece.id = juce::Uuid().toString().toStdString();
                        result.events.push_back(std::move(piece));
                        if (result.events.size() > 4096) return false;
                    }
                }
            }
            if (!edit(id, [&](ReferenceLane& lane) {
                if (!detail) return addReferenceClip(lane, result);
                if (result.events.empty()) return false;
                for (auto event : result.events) {
                    event.beat += first;
                    if (!addReferenceClip(lane, std::move(event))) return false;
                }
                return true;
            })) return false;
        }
        changed();
        return true;
    };
    cb.resize = [this](const std::string& id, const std::string& clipId, double first, double last, bool stretch) {
        bool ok;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ok = edit(id, [&](auto& lane) {
                auto it = std::find_if(lane.begin(), lane.end(), [&](const auto& clip) { return clip.id == clipId; });
                if (it == lane.end()) return false;
                auto replacement = stretch ? heaven::align::stretchReferenceClip(*it, first, last)
                                           : heaven::align::resizeReferenceClip(*it, first, last);
                if (!heaven::align::validReferenceClip(replacement)) return false;
                for (const auto& other : lane)
                    if (other.id != clipId && replacement.beat < other.beat + other.beats
                        && other.beat < replacement.beat + replacement.beats) return false;
                auto copy = lane;
                std::erase_if(copy, [&](const auto& clip) { return clip.id == clipId; });
                if (!heaven::align::addReferenceClip(copy, std::move(replacement))) return false;
                lane = std::move(copy);
                return true;
            });
        }
        if (ok) changed();
        return ok;
    };
    cb.erase = [this](const std::string& id, double first, double last) {
        bool ok;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ok = edit(id, [&](auto& lane) {
                if (!(last > first)) return false;
                eraseReferenceRange(lane, first, last);
                return true;
            });
        }
        if (ok) changed();
        return ok;
    };
    cb.split = [this](const std::string& id, double beat) {
        bool ok;
        {
            std::lock_guard<std::mutex> lock(mutex);
            ok = edit(id, [&](auto& lane) {
                const auto* clip = findReferenceClip(lane, beat);
                if (!clip || beat <= clip->beat || beat >= clip->beat + clip->beats) return false;
                auto tail = referenceSlice(*clip, beat, clip->beat + clip->beats);
                tail.id = juce::Uuid().toString().toStdString();
                return addReferenceClip(lane, std::move(tail));
            });
        }
        if (ok) changed();
        return ok;
    };
    cb.splitMany = [this](const std::string& id, const std::vector<double>& beats) {
        bool ok;
        {
            std::lock_guard lock(mutex);
            ok = edit(id, [&](auto& lane) {
                bool cut = false;
                for (const double beat : beats) {
                    const auto* clip = findReferenceClip(lane, beat);
                    if (!clip || beat <= clip->beat || beat >= clip->beat + clip->beats) continue;
                    auto tail = referenceSlice(*clip, beat, clip->beat + clip->beats);
                    tail.id = juce::Uuid().toString().toStdString();
                    cut |= addReferenceClip(lane, std::move(tail));
                }
                return cut;
            });
        }
        if (ok) changed();
        return ok;
    };
    cb.joinClips = [this](const std::string& id, const std::vector<std::string>& clips) {
        bool ok;
        {
            std::lock_guard lock(mutex);
            ok = edit(id, [&](auto& lane) { return joinReferenceClips(lane, clips); });
        }
        if (ok) changed();
        return ok;
    };
    cb.transfer = [this](const std::string& source, const std::string& clip, const std::string& target, double beat, bool copy) {
        const bool ok = transfer(source, clip, target, beat, copy);
        if (ok) {
            if (source != target && importedVoice)
                if (const auto slot = voiceSlot(target)) importedVoice(*slot);
            changed();
        }
        return ok;
    };
    cb.renderClip = [this](const std::string& lane, const std::string& id, auto complete) {
        render(lane, 0, 0, std::move(complete), id);
    };
    cb.render = [this](const std::string& id, double first, double last, auto complete) {
        render(id, first, last, std::move(complete));
    };
    return cb;
}

juce::ValueTree AlignReferenceController::save()
{
    refreshForSave();
    return snapshotForSave().encode();
}

void AlignReferenceController::refreshForSave()
{
    std::lock_guard lock(mutex);
    if (!hostMode) refreshStore();
}

juce::Identifier AlignReferenceController::savedLaneType(size_t index)
{
    if (index == 0) return "Local";
    if (index == 8) return "Shared";
    if (index >= 9) return juce::Identifier("ARAVoice" + juce::String(int(index - 8)));
    return juce::Identifier("Voice" + juce::String(int(index + 1)));
}

juce::ValueTree AlignReferenceController::SaveSnapshot::encode(hostAlign::Writer* writer)
{
    if (!metadata.isValid()) return {};
    for (size_t i = 0; i < lanes.size(); ++i) {
        if (i != 0 && lanes[i].empty()) continue;
        const auto type = savedLaneType(i);
        auto lane = writer
            ? ReferenceStore::encodeProjectLane(lanes[i], type, [&](const auto& audio) { return writer->add(audio).toStdString(); })
            : ReferenceStore::encodeLane(lanes[i], type);
        if (!lane.isValid()) {
            if (writer) return {};
            continue;
        }
        metadata.appendChild(lane, nullptr);
    }
    return metadata;
}

AlignReferenceController::SaveSnapshot AlignReferenceController::snapshotForSave()
{
    std::lock_guard<std::mutex> lock(mutex);
    drainClock();
    if (!hostMode && dormant.first.empty() && std::all_of(dormant.rest.begin(), dormant.rest.end(), [](const auto& lane) { return lane.empty(); })
        && viewport == ReferenceViewport{} && local.empty() && store.groupId().isEmpty()
        && activeLane == "local" && voiceReference == "local"
        && std::none_of(alignedVoices.begin(), alignedVoices.end(), [](bool enabled) { return enabled; })
        && std::all_of(voices.begin(), voices.end(), [](const auto& lane) { return lane.empty(); })) return {};
    juce::ValueTree state("AlignReference");
    if (viewport.visibleBeats > 0.0) {
        state.setProperty("firstBeat", viewport.firstBeat, nullptr);
        state.setProperty("visibleBeats", viewport.visibleBeats, nullptr);
    }
    if (viewport.laneHeight > 0) state.setProperty("laneHeight", viewport.laneHeight, nullptr);
    state.setProperty("group", store.groupId(), nullptr);
    state.setProperty("shared", hostMode ? dormantShared : shared, nullptr);
    state.setProperty("araShared", hostMode ? shared : dormantShared, nullptr);
    // Encode the manual and ARA banks independently. Old projects still use the original lane names.
    state.setProperty("hostMode", hostMode, nullptr);
    for (size_t i = 0; i < hostLaneNames.size(); ++i) {
        if (hostLaneNames[i].isNotEmpty()) state.setProperty("araName" + juce::String(int(i + 1)), hostLaneNames[i], nullptr);
        if (!hostLaneKeys[i].empty()) state.setProperty("araLaneKey" + juce::String(int(i + 1)), juce::String(hostLaneKeys[i]), nullptr);
    }
    for (const auto& [id, version] : hostSourceVersions) {
        juce::ValueTree item("ARASourceVersion"); item.setProperty("id", juce::String(id), nullptr); item.setProperty("version", juce::String(version), nullptr); state.appendChild(item, nullptr);
    }
    const auto& manualAligned = hostMode ? dormant.aligned : alignedVoices;
    const auto& araAligned = hostMode ? alignedVoices : dormant.aligned;
    state.setProperty("voiceReference", juce::String(hostMode ? dormantReference : voiceReference), nullptr);
    state.setProperty("araReference", juce::String(hostMode ? voiceReference : dormantReference), nullptr);
    state.setProperty("araActive", juce::String(hostMode ? activeLane : dormantActive), nullptr);
    for (size_t i = 0; i < alignedVoices.size(); ++i)
    {
        if (manualAligned[i]) state.setProperty("voiceAligned" + juce::String(int(i + 1)), true, nullptr);
        if (araAligned[i]) state.setProperty("araAligned" + juce::String(int(i + 1)), true, nullptr);
    }
    state.setProperty("active", juce::String(hostMode ? dormantActive : activeLane), nullptr);
    for (const auto& point : tempo.observations())
    {
        juce::ValueTree entry("Tempo");
        entry.setProperty("beat", point.beat, nullptr);
        entry.setProperty("seconds", point.seconds, nullptr);
        entry.setProperty("bpm", point.bpm, nullptr);
        state.addChild(entry, -1, nullptr);
    }
    SaveSnapshot snapshot{std::move(state), {}};
    snapshot.lanes.front() = hostMode ? dormant.first : local;
    const auto& manualVoices = hostMode ? dormant.rest : voices;
    std::copy(manualVoices.begin(), manualVoices.end(), snapshot.lanes.begin() + 1);
    snapshot.lanes[8] = sharedSnapshot.shared;
    snapshot.lanes[9] = hostMode ? local : dormant.first;
    const auto& araVoices = hostMode ? voices : dormant.rest;
    std::copy(araVoices.begin(), araVoices.end(), snapshot.lanes.begin() + 10);
    return snapshot;
}

void AlignReferenceController::restore(const juce::ValueTree& state, SavedLanes* decoded)
{
    std::lock_guard<std::mutex> lock(mutex);
    viewport = {};
    ++viewportRestoreRevision;
    const auto visibleBeats = double(state.getProperty("visibleBeats", 0.0));
    const auto firstBeat = double(state.getProperty("firstBeat", 0.0));
    if (std::isfinite(visibleBeats) && visibleBeats >= 0.25 && std::isfinite(firstBeat) && firstBeat >= 0.0) {
        viewport.visibleBeats = visibleBeats;
        viewport.firstBeat = firstBeat;
    }
    const auto laneHeight = int(state.getProperty("laneHeight", 0));
    if (laneHeight >= 47 && laneHeight <= 2200) viewport.laneHeight = laneHeight;
    history.clear();
    dormantHistory.clear();
    dormant = {};
    dormantShared = bool(state.getProperty("araShared", false));
    authoritativeHostTempo = false;
    for (size_t i = 0; i < hostLaneNames.size(); ++i) {
        hostLaneNames[i] = state.getProperty("araName" + juce::String(int(i + 1)), {}).toString();
        hostLaneKeys[i] = state.getProperty("araLaneKey" + juce::String(int(i + 1)), {}).toString().toStdString();
    }
    hostSourceVersions.clear(); overflowHostLanes.clear();
    for (const auto& item : state) if (item.hasType("ARASourceVersion"))
        hostSourceVersions[item.getProperty("id").toString().toStdString()] = item.getProperty("version").toString().toStdString();
    hostMode = false;
    dormantReference = state.getProperty("araReference", "local").toString().toStdString();
    dormantActive = state.getProperty("araActive", "local").toString().toStdString();
    for (size_t i = 0; i < dormant.aligned.size(); ++i)
        dormant.aligned[i] = bool(state.getProperty("araAligned" + juce::String(int(i + 1)), false));
    clearRenders();
    latestImport = {};
    ++referenceRevision;
    for (size_t i = 0; i < alignedVoices.size(); ++i)
        alignedVoices[i] = bool(state.getProperty("voiceAligned" + juce::String(int(i + 1)), false));
    const auto legacyReference = state.getProperty("active", "local");
    voiceReference = state.getProperty("voiceReference", legacyReference).toString().toStdString();
    if (!voiceSlot(voiceReference)) voiceReference = "local";
    voices = {};
    local.clear();
    ++revision;
    ReferenceLane fallback;
    if (decoded) {
        local = std::move(decoded->front());
        std::move(decoded->begin() + 1, decoded->begin() + 8, voices.begin());
        fallback = std::move((*decoded)[8]);
        dormant.first = std::move((*decoded)[9]);
        std::move(decoded->begin() + 10, decoded->end(), dormant.rest.begin());
    } else {
        ReferenceStore::decodeLane(state.getChildWithName(savedLaneType(0)), local);
        for (size_t i = 0; i < voices.size(); ++i)
            ReferenceStore::decodeLane(state.getChildWithName(savedLaneType(i + 1)), voices[i]);
        ReferenceStore::decodeLane(state.getChildWithName(savedLaneType(8)), fallback);
        ReferenceStore::decodeLane(state.getChildWithName(savedLaneType(9)), dormant.first);
        for (size_t i = 0; i < dormant.rest.size(); ++i)
            ReferenceStore::decodeLane(state.getChildWithName(savedLaneType(10 + i)), dormant.rest[i]);
    }
    const auto group = state.getProperty("group").toString();
    store.setGroup({});
    sharedSnapshot = {};
    sharedSnapshot.shared = fallback;
    if (group.isNotEmpty() && store.setGroup(group))
    {
        if (!fallback.empty()) store.seedSharedIfMissing(fallback);
        store.publishLocal(local);
        refreshStore();
    }
    shared = bool(state.getProperty("shared", false));
    activeLane = state.getProperty("active", shared ? "shared" : "local").toString().toStdString();
    if (!findLane(activeLane)) activeLane = shared ? "shared" : "local";
    if (bool(state.getProperty("hostMode", false))) {
        swapModeBanks();
    }
    tempo = {};
    for (const auto& entry : state)
        if (entry.hasType("Tempo"))
            tempo.observe({double(entry.getProperty("beat")), double(entry.getProperty("seconds")), double(entry.getProperty("bpm"))});
    updateGuide();
}

} // namespace vocalstack
