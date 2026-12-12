#include "AlignReferenceController.h"
#include <juce_audio_formats/juce_audio_formats.h>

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
    alive->store(false, std::memory_order_release);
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
    result.lanes.push_back({"local", "Voice 1", local, true});
    for (size_t i = 0; i < voices.size(); ++i)
        result.lanes.push_back({"voice" + std::to_string(i + 2), "Voice " + std::to_string(i + 2), voices[i], true});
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
    const auto sep = id.starts_with("detail/") ? id.find('/', 7) : std::string::npos;
    const auto parent = sep == std::string::npos ? id : id.substr(7, sep - 7);
    if (parent == "shared") return editLane(id, action);
    History before{local, voices};
    if (!editLane(id, action)) return false;
    if (history.size() >= 32) history.erase(history.begin());
    history.push_back(std::move(before));
    return true;
}

bool AlignReferenceController::copyVoiceLanes(uint64_t& previous, std::array<ReferenceLane, 8>& out)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (previous == revision) return false;
    previous = revision;
    out[0] = local;
    std::copy(voices.begin(), voices.end(), out.begin() + 1);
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
                auto result = clip;
                result.container = true;
                result.events = std::move(events);
                result.aligned.reset();
                result.useAligned = false;
                result.samples.reset();
                result.rightSamples.reset();
                result.sourceWarp.clear();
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
        dst = std::move(candidate);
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
        if (const auto* found = findLane(id)) lane = *found;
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
    cb.importFiles = [this](const std::string& laneId, double beat, juce::StringArray paths,
                            std::function<void(juce::String)> done) {
        exports.addJob([this, laneId, beat, paths = std::move(paths), done = std::move(done)]() mutable {
            juce::String error;
            ReferenceLane clips;
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            for (const auto& path : paths) {
                const juce::File file(path);
                if (file.hasFileExtension("bwclip")) { error = "Bitwig clips cannot yet be imported directly. Drop rendered audio instead."; break; }
                std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
                if (!reader || reader->lengthInSamples <= 0 || reader->lengthInSamples > 48000 * 600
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
                double cursor = beat;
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
            }
            juce::MessageManager::callAsync([done = std::move(done), error, flag = alive, notify = changed] {
                if (!flag->load(std::memory_order_acquire)) return;
                if (error.isEmpty()) notify();
                if (done) done(error);
            });
        });
    };
    cb.useAligned = [this](const std::string& lane, const std::string& id, bool enabled) {
        {
            std::lock_guard lock(mutex);
            if (!edit(lane, [&](auto& clips) {
                for (auto& clip : clips)
                    if (clip.id == id && clip.aligned) { clip.useAligned = enabled; return true; }
                return false;
            })) return false;
        }
        changed();
        return true;
    };
    cb.alignClip = [this](const std::string& lane, const std::string& id, std::function<void(juce::String)> done) {
        ReferenceClip original;
        ReferenceLane guide;
        TempoMap clock;
        double origin = 0;
        {
            std::lock_guard lock(mutex);
            drainClock();
            clock = tempo;
            if (const auto* found = findLane(activeLane)) guide = *found;
            if (const auto* found = findLane(lane))
                for (const auto& clip : *found) if (clip.id == id) original = clip;
            if (lane.starts_with("detail/")) {
                const auto slash = lane.find('/', 7);
                if (slash != std::string::npos)
                    if (const auto* parent = findLane(lane.substr(7, slash - 7)))
                        for (const auto& clip : *parent) if (clip.id == lane.substr(slash + 1)) origin = clip.beat;
            }
        }
        const auto rate = unsigned(renderRate.load(std::memory_order_relaxed));
        auto settings = session.settings();
        settings.timeAlign = true;
        exports.addJob([this, lane, id, original, guide = std::move(guide), clock = std::move(clock),
                        origin, rate, settings, done = std::move(done)]() mutable {
            juce::String message;
            try {
                auto source = original;
                source.beat += origin;
                source.useAligned = false;
                source.fadeIn = source.fadeOut = -1;
                source.muted = false;
                const double last = source.beat + source.beats;
                const auto seconds = [&clock](double beat) { return clock.secondsAt(beat); };
                const auto duration = seconds(last) - seconds(source.beat);
                if (source.id.empty() || !(duration > 0) || duration > 600 || guide.empty())
                    throw std::runtime_error("Select a reference with audio at this clip's time.");
                auto reference = renderReferenceStereo(guide, source.beat, last, rate, seconds);
                auto dub = renderReferenceStereo({source}, source.beat, last, rate, seconds);
                const auto energy = [](const auto& pcm) {
                    return std::inner_product(pcm.begin(), pcm.end(), pcm.begin(), 0.0);
                };
                const auto& g = energy(reference.first) >= energy(reference.second) ? reference.first : reference.second;
                const bool right = energy(dub.second) > energy(dub.first);
                const auto& d = right ? dub.second : dub.first;
                if (energy(g) < 1e-8 || energy(d) < 1e-8)
                    throw std::runtime_error("The reference and clip need audible audio in this range.");
                const auto ga = analyze(g, rate, rangeHz(settings.guideRange), settings.usePitchInAlignment);
                const auto da = analyze(d, rate, rangeHz(settings.dubRange), settings.usePitchInAlignment);
                std::vector<float> map, leftPCM, rightPCM;
                if (!timeMap(ga, da, settings, map) || map.empty()
                    || !wsola(d, map, ga.hop, g.size(), rate, settings.renderQuality,
                              right ? rightPCM : leftPCM, nullptr, right ? &dub.first : &dub.second,
                              right ? &leftPCM : &rightPCM))
                    throw std::runtime_error("The clip could not be aligned.");
                const auto durationPCM = double(leftPCM.size()) / rate;
                ReferenceClip version{id + "/aligned", 0, original.beats, 0, durationPCM, rate,
                    std::make_shared<const std::vector<float>>(std::move(leftPCM)), {},
                    std::make_shared<const std::vector<float>>(std::move(rightPCM))};
                for (const auto& point : clock.observations()) {
                    if (point.beat <= source.beat || point.beat >= last) continue;
                    const double offset = seconds(point.beat) - seconds(source.beat);
                    if (offset > 0 && offset < durationPCM)
                        version.sourceWarp.emplace_back(point.beat - source.beat, offset);
                }
                std::lock_guard lock(mutex);
                if (!edit(lane, [&](auto& clips) {
                    for (auto& clip : clips) {
                        if (clip != original) continue;
                        clip.aligned = std::make_shared<ReferenceClip>(std::move(version));
                        clip.useAligned = true;
                        return validReferenceClip(clip);
                    }
                    return false;
                })) message = "The clip changed before alignment finished.";
            } catch (const std::exception& e) {
                message = juce::String(e.what());
            }
            juce::MessageManager::callAsync([flag = alive, notify = changed, done = std::move(done), message] {
                if (!flag->load(std::memory_order_acquire)) return;
                if (message.isEmpty()) notify();
                if (done) done(message);
            });
        });
    };
    cb.undo = [this] {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (history.empty()) return false;
            local = std::move(history.back().first);
            voices = std::move(history.back().rest);
            history.pop_back();
            ++revision;
            if (store.groupId().isNotEmpty()) store.publishLocal(local);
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
            if (const auto* lane = findLane(from))
                for (const auto& clip : *lane) if (clip.id == key) seed = clip;
            const bool detail = id.starts_with("detail/");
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
                if (result.beats / seed.beats > 4096) return false;
                for (int i = 0; i * seed.beats < result.beats && i < 4096; ++i) {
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
    cb.transfer = [this](const std::string& source, const std::string& clip, const std::string& target, double beat, bool copy) {
        const bool ok = transfer(source, clip, target, beat, copy);
        if (ok) changed();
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
    std::lock_guard<std::mutex> lock(mutex);
    drainClock();
    if (local.empty() && store.groupId().isEmpty() && activeLane == "local"
        && std::all_of(voices.begin(), voices.end(), [](const auto& lane) { return lane.empty(); })) return {};
    juce::ValueTree state("AlignReference");
    state.setProperty("group", store.groupId(), nullptr);
    state.setProperty("shared", shared, nullptr);
    state.setProperty("active", activeLane == "local" || activeLane == "shared" || extraVoice(activeLane)
        ? juce::String(activeLane) : shared ? "shared" : "local", nullptr);
    for (size_t i = 0; i < voices.size(); ++i)
        if (!voices[i].empty()) state.addChild(ReferenceStore::encodeLane(voices[i], juce::Identifier("Voice" + juce::String(int(i + 2)))), -1, nullptr);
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
    history.clear();
    voices = {};
    for (size_t i = 0; i < voices.size(); ++i)
        ReferenceStore::decodeLane(state.getChildWithName(juce::Identifier("Voice" + juce::String(int(i + 2)))), voices[i]);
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
