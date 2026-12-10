#include "AlignReferenceController.h"

namespace vocalstack {
namespace {

using namespace heaven::align;

bool sameLane(const ReferenceLane& a, const ReferenceLane& b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const auto& x, const auto& y) {
        return x.id == y.id && x.beat == y.beat && x.beats == y.beats && x.sourceOffset == y.sourceOffset
            && x.sourceDuration == y.sourceDuration && x.sampleRate == y.sampleRate && x.sourceWarp == y.sourceWarp
            && x.samples == y.samples;
    });
}

juce::File exportFile()
{
    const auto folder = juce::File::getSpecialLocation(juce::File::userMusicDirectory)
        .getChildFile("HEAVEN Aligned Takes");
    if (folder.createDirectory().failed()) return {};
    return folder.getChildFile("HEAVEN Reference " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H%M%S")
        + " " + juce::Uuid().toString().substring(0, 8) + ".wav");
}

} // namespace

AlignReferenceController::AlignReferenceController(Session& s, std::function<void()> changedCallback, juce::File storage)
    : session(s), changed(std::move(changedCallback)), store(std::move(storage)) {}

AlignReferenceController::~AlignReferenceController()
{
    exports.removeAllJobs(true, -1);
}

void AlignReferenceController::observeTransport(double beat, double bpm, int64_t sample,
                                                double rate, bool playing) noexcept
{
    if (std::isfinite(rate) && rate > 0.0) renderRate.store(rate, std::memory_order_relaxed);
    if (!std::isfinite(beat) || !std::isfinite(bpm) || bpm <= 0.0 || rate <= 0.0) return;
    playheadBeat.store(beat, std::memory_order_relaxed);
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
    incoming.forEach([&](int i) { if (tempo.observe(pendingClock[size_t(i)])) ++revision; });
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
        if (store.groupId().isEmpty()) return;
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
        auto audio = renderReference(reference, timing.beat, timing.beat + timing.beats, rate,
            [&clock, &timing](double beat) {
                const double relative = beat - timing.beat;
                if (relative < 0.0 || relative > timing.beats)
                    return relative * clock.sourceDuration / timing.beats;
                return sourceSecondsAt(clock, relative);
            });
        if (std::none_of(audio.begin(), audio.end(), [](float v) { return std::abs(v) > 1e-5f; }))
            return std::vector<float>{};
        audio.resize(count);
        return audio;
    });
}

ReferenceViewSnapshot AlignReferenceController::snapshot()
{
    std::lock_guard<std::mutex> lock(mutex);
    ReferenceViewSnapshot result;
    result.shared = shared;
    result.group = store.groupId().toStdString();
    result.activeLane = activeLane;
    result.revision = revision;
    result.playheadBeat = playheadBeat.load(std::memory_order_relaxed);
    result.barStartBeat = barStartBeat.load(std::memory_order_relaxed);
    result.beatUnit = beatUnit.load(std::memory_order_relaxed);
    result.barNumber = barNumber.load(std::memory_order_relaxed);
    result.beatsPerBar = beatsPerBar.load(std::memory_order_relaxed);
    result.canSetReference = bool(session.referenceCapture().samples);
    result.lanes.push_back({"local", "Local", local, true});
    result.lanes.push_back({"shared", "Shared", sharedSnapshot.shared, true});
    for (const auto& peer : sharedSnapshot.peers)
        if (peer.id != store.instanceId())
            result.lanes.push_back({peer.id.toStdString(), peer.label.isNotEmpty() ? peer.label.toStdString()
                : "Local " + peer.id.substring(0, 6).toStdString(), peer.lane, false});
    return result;
}

bool AlignReferenceController::changeGroup(const juce::String& id, bool seed)
{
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
    if (id == "local")
    {
        if (!action(local)) return false;
        ++revision;
        if (store.groupId().isNotEmpty()) store.publishLocal(local);
        updateGuide();
        return true;
    }
    if (id != "shared") return false;
    if (store.groupId().isEmpty() && !changeGroup(ReferenceStore::newId(), false)) return false;
    if (!store.editShared(action)) return false;
    refreshStore();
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
    auto duplicate = *clip;
    duplicate.id = juce::Uuid().toString().toStdString();
    duplicate.beat = beat;
    if (copy) return edit(targetId, [&](auto& lane) { return addReferenceClip(lane, std::move(duplicate)); });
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
                                     std::function<void(juce::File)> complete)
{
    ReferenceLane lane;
    TempoMap clock;
    {
        std::lock_guard<std::mutex> lock(mutex);
        drainClock();
        if (const auto* found = findLane(id)) lane = *found;
        clock = tempo;
    }
    const auto rate = unsigned(renderRate.load(std::memory_order_relaxed));
    exports.addJob([lane = std::move(lane), clock = std::move(clock), first, last, rate, done = std::move(complete)]() {
        juce::File result;
        try {
            Session::Take take;
            take.sampleRate = rate;
            take.aligned = renderReference(lane, first, last, rate, [&clock](double beat) { return clock.secondsAt(beat); });
            if (!take.aligned.empty())
                if (const auto path = exportFile(); path != juce::File{} && writeAlignedWav(take, path)) result = path;
        } catch (const std::exception&) {
            // An oversized or unwritable render leaves the selection available to retry.
        }
        juce::MessageManager::callAsync([done, result] { done(result); });
    });
}

ReferenceViewCallbacks AlignReferenceController::callbacks()
{
    ReferenceViewCallbacks cb;
    cb.snapshot = [this] { return snapshot(); };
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
    cb.transfer = [this](const std::string& source, const std::string& clip, const std::string& target, double beat, bool copy) {
        const bool ok = transfer(source, clip, target, beat, copy);
        if (ok) changed();
        return ok;
    };
    cb.render = [this](const std::string& id, double first, double last, auto complete) {
        render(id, first, last, std::move(complete));
    };
    return cb;
}

juce::ValueTree AlignReferenceController::save()
{
    std::lock_guard<std::mutex> lock(mutex);
    drainClock();
    if (local.empty() && store.groupId().isEmpty()) return {};
    juce::ValueTree state("AlignReference");
    state.setProperty("group", store.groupId(), nullptr);
    state.setProperty("shared", shared, nullptr);
    state.setProperty("active", activeLane == "local" || activeLane == "shared"
        ? juce::String(activeLane) : shared ? "shared" : "local", nullptr);
    state.addChild(ReferenceStore::encodeLane(local, "Local"), -1, nullptr);
    refreshStore();
    if (!sharedSnapshot.shared.empty())
        state.addChild(ReferenceStore::encodeLane(sharedSnapshot.shared, "Shared"), -1, nullptr);
    for (const auto& point : tempo.observations())
    {
        juce::ValueTree entry("Tempo");
        entry.setProperty("beat", point.beat, nullptr);
        entry.setProperty("seconds", point.seconds, nullptr);
        entry.setProperty("bpm", point.bpm, nullptr);
        state.addChild(entry, -1, nullptr);
    }
    return state;
}

void AlignReferenceController::restore(const juce::ValueTree& state)
{
    std::lock_guard<std::mutex> lock(mutex);
    local.clear();
    ++revision;
    ReferenceStore::decodeLane(state.getChildWithName("Local"), local);
    const auto group = state.getProperty("group").toString();
    store.setGroup({});
    sharedSnapshot = {};
    ReferenceLane fallback;
    ReferenceStore::decodeLane(state.getChildWithName("Shared"), fallback);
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
    tempo = {};
    for (const auto& entry : state)
        if (entry.hasType("Tempo"))
            tempo.observe({double(entry.getProperty("beat")), double(entry.getProperty("seconds")), double(entry.getProperty("bpm"))});
    updateGuide();
}

} // namespace vocalstack
