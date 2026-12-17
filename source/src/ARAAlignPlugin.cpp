#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "ARAAlignRender.h"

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

struct Clip {
    String id, name;
    Mapping range;
    std::shared_ptr<const Audio> audio;
    bool canAlign = false, aligned = false, hasRender = false;
};
struct Render {
    Mapping range;
    std::shared_ptr<const Audio> pcm;
    uint64_t sourceFingerprint = 0, guideFingerprint = 0;
    double guideAnchor = 0;
    Clip linkedGuide;
    String guideId;
};
static Clip snapshotLinkedGuide(const Clip& guide, const std::atomic<bool>& cancel) {
    if (!guide.id.isEmpty() || !guide.audio || !guide.range.straight()) return {};
    const auto frames = guide.range.duration * guide.audio->rate;
    if (!(frames >= 1 && frames <= maxFrames)) return {};
    auto audio = std::make_shared<Audio>();
    audio->rate = guide.audio->rate;
    audio->fingerprint = guide.audio->fingerprint;
    audio->left.resize(size_t(std::llround(frames)));
    if (!guide.audio->right.empty()) audio->right.resize(audio->left.size());
    for (size_t i = 0; i < audio->left.size(); ++i) {
        if (cancel.load(std::memory_order_relaxed)) return {};
        const double seconds = guide.range.sourceStart + double(i) / audio->rate;
        audio->left[i] = guide.audio->sample(0, seconds);
        if (!audio->right.empty()) audio->right[i] = guide.audio->sample(1, seconds);
    }
    auto result = guide;
    result.audio = std::move(audio);
    result.range.sourceStart = 0;
    return result;
}
class Source final : public ARAAudioSource {
public:
    using ARAAudioSource::ARAAudioSource;
    std::shared_ptr<const Audio> audio;
};
class Modification final : public ARAAudioModification {
public:
    Modification(ARAAudioSource* source, ARA::ARAAudioModificationHostRef ref, const Modification* clone)
        : ARAAudioModification(source, ref, clone) {
        if (clone) { render = clone->render; aligned = clone->aligned; }
    }
    Render render;
    bool aligned = false;
};
static const Audio* validRender(const Modification& mod, Mapping range) noexcept {
    // Moving a rendered clip preserves the source mapping and its already rendered audio.
    const auto& old = mod.render.range;
    const auto* source = mod.getAudioSource<Source>()->audio.get();
    return mod.aligned && mod.render.pcm && mod.getPlaybackRegions().size() == 1
        && (!source || mod.render.sourceFingerprint == source->fingerprint)
        && old.duration == range.duration && old.sourceStart == range.sourceStart
        && old.sourceDuration == range.sourceDuration ? mod.render.pcm.get() : nullptr;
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

class Controller;
class Playback final : public ARAPlaybackRenderer {
public:
    Playback(ARA::PlugIn::DocumentController* dc, ModelGate& gateIn)
        : ARAPlaybackRenderer(dc), gate(gateIn) {}
    void prepareToPlay(double rate, int, int, AudioProcessor::ProcessingPrecision, AlwaysNonRealtime) override {
        sampleRate = rate;
    }
    bool processBlock(AudioBuffer<float>& buffer, AudioProcessor::Realtime,
                      const AudioPlayHead::PositionInfo& position) noexcept override {
        if (!position.getTimeInSamples() || !(sampleRate > 0) || !gate.enterRead()) return true;
        const auto release = ScopeGuard{[this] { gate.leaveRead(); }};
        const auto begin = *position.getTimeInSamples();
        if (!position.getIsPlaying()) return true;
        bool rendered = false;
        for (auto* region : getPlaybackRegions()) {
            auto* mod = region->getAudioModification<Modification>();
            const auto* original = mod->getAudioSource<Source>()->audio.get();

            const auto range = mapping(*region);
            const auto song = region->getSampleRange(sampleRate);
            const auto from = std::max<int64>(0, song.getStart() - begin);
            const auto to = std::min<int64>(buffer.getNumSamples(), song.getEnd() - begin);
            if (from >= to || !(range.duration > 0)) continue;
            const auto* aligned = region->isTimestretchEnabled() ? nullptr : validRender(*mod, range);
            if (!aligned && !original) continue;
            if (!rendered) { buffer.clear(); rendered = true; }
            for (int c = 0; c < buffer.getNumChannels(); ++c) {
                auto* samples = buffer.getWritePointer(c);
                for (auto i = from; i < to; ++i) {
                    const double time = double(begin + i - song.getStart()) / sampleRate;
                    const double sourceTime = range.sourceStart + time * range.sourceDuration / range.duration;
                    const auto* pcm = aligned ? aligned : original;
                    const auto offset = aligned ? time : sourceTime;
                    const float value = pcm->sample(c, offset);
                    samples[i] += buffer.getNumChannels() == 1 && !pcm->right.empty()
                        ? 0.5f * (value + pcm->sample(1, offset)) : value;
                }
            }
        }
        return true;
    }
    using ARAPlaybackRenderer::processBlock;
private:
    ModelGate& gate;
    double sampleRate = 0;
};

class Controller final : public ARADocumentControllerSpecialisation, private Timer {
public:
    Controller(const ARA::PlugIn::PlugInEntry* entry, const ARA::ARADocumentControllerHostInstance* instance)
        : ARADocumentControllerSpecialisation(entry, instance) {}
    ~Controller() override {
        stopTimer();
        cancel.store(true);
        if (worker.joinable()) worker.join();
    }
    std::vector<Clip> clips() {
        std::vector<Clip> result;
        if (getDocumentController()->isHostEditingDocument()) return result;
        for (auto* source : getDocument()->getAudioSources<Source>())
            for (auto* mod : source->getAudioModifications<Modification>()) {
                const auto& regions = mod->getPlaybackRegions();
                if (regions.empty()) continue;
                auto* region = regions.front();
                const auto range = mapping(*region);
                Clip clip{String(mod->getPersistentID()), convertOptionalARAString(region->getName(), "Audio clip"),
                          range, source->audio, regions.size() == 1 && !region->isTimestretchEnabled() && range.straight() && bool(source->audio),
                          validRender(*mod, range) != nullptr, bool(mod->render.pcm)};
                if (regions.size() > 1) clip.name += " (shared modification)";
                result.push_back(std::move(clip));
            }
        return result;
    }
    String savedDirectGuide() {
        if (getDocumentController()->isHostEditingDocument()) return {};
        for (auto* source : getDocument()->getAudioSources<Source>())
            for (auto* mod : source->getAudioModifications<Modification>())
                if (mod->render.guideId.isNotEmpty()) return mod->render.guideId;
        return {};
    }
    std::optional<Clip> savedGuide() {
        if (getDocumentController()->isHostEditingDocument()) return {};
        for (auto* source : getDocument()->getAudioSources<Source>())
            for (auto* mod : source->getAudioModifications<Modification>())
                if (mod->render.linkedGuide.audio) return mod->render.linkedGuide;
        return {};
    }
    String status = "Choose a reference and targets.";
    bool busy() const noexcept { return running; }
    void cancelRender() { cancel.store(true); status = "Cancelling alignmentâ€¦"; }
    void start(const Clip& guide, const std::vector<Clip>& targets) {
        if (running || targets.empty()) return;
        if (!guide.canAlign) {
            status = "Reference audio is unavailable or uses an unsupported clip mapping.";
            return;
        }
        running = true;
        cancel.store(false);
        done.store(false);
        requestedRevision = revision;
        status = "Rendering alignmentâ€¦";
        worker = std::thread([this, guide, targets] {
            try {
                const auto linked = snapshotLinkedGuide(guide, cancel);
                for (const auto& clip : targets) {
                    if (cancel.load()) break;
                    if (clip.id != guide.id)
                        if (auto pcm = alignClip(guide, clip, cancel))
                            results.push_back({clip.id, {clip.range, std::move(pcm), clip.audio->fingerprint,
                                                       guide.audio->fingerprint, guide.range.start, linked, guide.id}});
                }
            } catch (...) {
                results.clear();
            }
            done.store(true, std::memory_order_release);
        });
        startTimer(40);
    }
    void toggle(const std::vector<Clip>& selection, bool aligned) {
        if (getDocumentController()->isHostEditingDocument()) return;
        for (const auto& clip : selection)
            if (auto* mod = find(clip.id); mod && mod->render.pcm) {
                gate.enterWrite();
                mod->aligned = aligned;
                gate.leaveWrite();
                notify(*mod);
            }
    }
protected:
    void willBeginEditing(ARADocument*) override {
        gate.enterWrite();
        ++revision;
        cancel.store(true);
    }
    void didEndEditing(ARADocument*) override { gate.leaveWrite(); }
    ARAAudioSource* doCreateAudioSource(ARADocument* document, ARA::ARAAudioSourceHostRef ref) override {
        return new Source(document, ref);
    }
    ARAAudioModification* doCreateAudioModification(ARAAudioSource* source, ARA::ARAAudioModificationHostRef ref,
                                                   const ARAAudioModification* clone) noexcept override {
        return new Modification(source, ref, static_cast<const Modification*>(clone));
    }
    ARAPlaybackRenderer* doCreatePlaybackRenderer() noexcept override {
        return new Playback(getDocumentController(), gate);
    }
    void didEnableAudioSourceSamplesAccess(ARAAudioSource* source, bool enabled) override {
        auto& s = *static_cast<Source*>(source);
        ++revision;
        cancel.store(true);
        if (!enabled) return;
        auto audio = readSource(s);
        gate.enterWrite();
        s.audio = std::move(audio);
        gate.leaveWrite();
    }
    void willUpdateAudioSourceProperties(ARAAudioSource* source, ARAAudioSource::PropertiesPtr properties) override {
        if (source->getSampleCount() == properties->sampleCount && source->getSampleRate() == properties->sampleRate
            && source->getChannelCount() == properties->channelCount) return;
        auto& s = *static_cast<Source*>(source);
        gate.enterWrite();
        s.audio.reset();
        for (auto* mod : s.getAudioModifications<Modification>()) {
            mod->render = {};
            mod->aligned = false;
        }
        gate.leaveWrite();
    }
    void doUpdateAudioSourceContent(ARAAudioSource* source, ARAContentUpdateScopes scope) override {
        if (!scope.affectSamples()) return;
        auto& s = *static_cast<Source*>(source);
        auto refreshed = s.isSampleAccessEnabled() ? readSource(s) : nullptr;
        gate.enterWrite();
        ++revision;
        cancel.store(true);
        s.audio = std::move(refreshed);
        for (auto* mod : s.getAudioModifications<Modification>()) {
            mod->render = {};
            mod->aligned = false;
        }
        gate.leaveWrite();
    }

    bool doStoreObjectsToStream(ARAOutputStream& out, const ARAStoreObjectsFilter* filter) noexcept override {
        const auto& mods = filter->getAudioModificationsToStore<Modification>();
        if (!out.writeInt(3) || !out.writeInt64(int64(mods.size()))) return false;
        for (auto* mod : mods) {
            if (!out.writeString(mod->getPersistentID()) || !out.writeBool(mod->aligned)
                || !out.writeBool(bool(mod->render.pcm))) return false;
            if (!mod->render.pcm) continue;
            auto& m = mod->render.range;
            auto& p = *mod->render.pcm;
            if (!out.writeString(mod->getAudioSource()->getPersistentID())
                || !out.writeDouble(m.start) || !out.writeDouble(m.duration)
                || !out.writeDouble(m.sourceStart) || !out.writeDouble(m.sourceDuration)
                || !out.writeInt64(std::bit_cast<int64>(mod->render.sourceFingerprint))
                || !out.writeInt64(std::bit_cast<int64>(mod->render.guideFingerprint))
                || !out.writeDouble(mod->render.guideAnchor) || !out.writeString(mod->render.guideId)
                || !writeAudio(out, p)) return false;
            const auto& linked = mod->render.linkedGuide;
            if (!out.writeBool(bool(linked.audio))) return false;
            if (linked.audio && (!out.writeString(linked.name) || !out.writeDouble(linked.range.start)
                || !out.writeDouble(linked.range.duration) || !writeAudio(out, *linked.audio))) return false;
        }
        return true;
    }
    bool doRestoreObjectsFromStream(ARAInputStream& in, const ARARestoreObjectsFilter* filter) noexcept override {
        try {
            if (in.readInt() != 3) return false;
            struct Restored { Modification* mod; Render render; bool aligned; };
            std::vector<Restored> pending;
            const auto count = in.readInt64();
            if (count < 0 || count > 10000) return false;
            for (int64 i = 0; i < count; ++i) {
                const auto id = in.readString();
                const auto aligned = in.readBool();
                const auto has = in.readBool();
                auto* mod = filter->getAudioModificationToRestoreStateWithID<Modification>(id.toRawUTF8());
                Render render;
                String sourceId;
                if (has) {
                    sourceId = in.readString();
                    render.range = {in.readDouble(), in.readDouble(), in.readDouble(), in.readDouble()};
                    render.sourceFingerprint = std::bit_cast<uint64_t>(in.readInt64());
                    render.guideFingerprint = std::bit_cast<uint64_t>(in.readInt64());
                    render.guideAnchor = in.readDouble();
                    render.guideId = in.readString();
                    if (render.guideId.isNotEmpty())
                        if (auto* guide = filter->getAudioModificationToRestoreStateWithID<Modification>(render.guideId.toRawUTF8()))
                            render.guideId = String(guide->getPersistentID());
                    if (!render.range.straight()) return false;
                    render.pcm = readAudio(in, render.range.duration);
                    if (!render.pcm) return false;
                    if (in.readBool()) {
                        auto& guide = render.linkedGuide;
                        guide.name = in.readString();
                        guide.range.start = in.readDouble();
                        guide.range.duration = in.readDouble();
                        guide.range.sourceDuration = guide.range.duration;
                        auto audio = readAudio(in, guide.range.duration);
                        if (!audio || !guide.range.straight()) return false;
                        audio->fingerprint = render.guideFingerprint;
                        guide.audio = std::move(audio);
                        guide.canAlign = true;
                    }
                }
                if (mod && (!has || sourceId == String(mod->getAudioSource()->getPersistentID())
                            || filter->getAudioSourceToRestoreStateWithID(sourceId.toRawUTF8()) == mod->getAudioSource())) {
                    pending.push_back({mod, std::move(render), aligned});
                }
            }
            if (in.failed()) return false;
            gate.enterWrite();
            for (auto& item : pending) {
                item.mod->render = std::move(item.render);
                item.mod->aligned = item.aligned && bool(item.mod->render.pcm);
            }
            gate.leaveWrite();
            return true;
        } catch (...) { return false; }
    }

private:
    Modification* find(const String& id) {
        for (auto* source : getDocument()->getAudioSources<Source>())
            for (auto* mod : source->getAudioModifications<Modification>())
                if (id == String(mod->getPersistentID())) return mod;
        return nullptr;
    }
    static void notify(Modification& mod) {
        mod.notifyContentChanged(ARAContentUpdateScopes::samplesAreAffected(), true);
        for (auto* region : mod.getPlaybackRegions())
            region->notifyContentChanged(ARAContentUpdateScopes::samplesAreAffected(), true);
    }
    void timerCallback() override {
        if (!done.load(std::memory_order_acquire) || getDocumentController()->isHostEditingDocument()) return;
        stopTimer();
        worker.join();
        int applied = 0;
        if (revision == requestedRevision && !cancel.load())
            for (auto& [id, render] : results)
                if (auto* mod = find(id); mod && mod->getPlaybackRegions().size() == 1
                    && mapping(*mod->getPlaybackRegions().front()) == render.range) {
                    gate.enterWrite();
                    mod->render = std::move(render);
                    mod->aligned = true;
                    gate.leaveWrite();
                    notify(*mod);
                    ++applied;
                }
        results.clear();
        running = false;
        status = String(applied) + " target(s) aligned. Skipped targets retain their previous audio.";
    }
    ModelGate gate;
    std::thread worker;
    std::atomic<bool> cancel{false}, done{false};
    bool running = false;
    uint64_t revision = 0, requestedRevision = 0;
    std::vector<std::pair<String, Render>> results;
};

class Processor final : public AudioProcessor, public AudioProcessorARAExtension {
public:
    Processor() : AudioProcessor(BusesProperties().withInput("Input", AudioChannelSet::stereo(), true)
                                                   .withOutput("Output", AudioChannelSet::stereo(), true)) {}
    const String getName() const override { return "HEAVEN Align (ARA)"; }
    void prepareToPlay(double rate, int block) override {
        prepareToPlayForARA(rate, block, getMainBusNumOutputChannels(), getProcessingPrecision());
    }
    void releaseResources() override { releaseResourcesForARA(); }
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override {
        const auto output = layouts.getMainOutputChannelSet();
        return output == layouts.getMainInputChannelSet() && (output == AudioChannelSet::mono() || output == AudioChannelSet::stereo());
    }
    void processBlock(AudioBuffer<float>& audio, MidiBuffer&) override {
        if (auto* playhead = getPlayHead()) processBlockForARA(audio, isRealtime(), playhead);
    }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;
    Controller* controller() {
        if (auto* view = getEditorView())
            return ARADocumentControllerSpecialisation::getSpecialisedDocumentController<Controller>(view->getDocumentController());
        if (auto* renderer = getPlaybackRenderer())
            return ARADocumentControllerSpecialisation::getSpecialisedDocumentController<Controller>(renderer->getDocumentController());
        return nullptr;
    }
};

class Editor final : public AudioProcessorEditor, public AudioProcessorEditorARAExtension,
                     private Timer, private ListBoxModel {
public:
    explicit Editor(Processor& p) : AudioProcessorEditor(p), AudioProcessorEditorARAExtension(&p),
        processor(p), list("Double clips", this) {
        setSize(650, 400);
        setResizable(true, true);
        setResizeLimits(530, 320, 1100, 900);
        title.setText("HEAVEN / ALIGN", dontSendNotification);
        title.setFont(FontOptions(24.0f, Font::bold));
        referenceLabel.setText("Reference", dontSendNotification);
        targetsLabel.setText("Select double clips", dontSendNotification);
        list.setMultipleSelectionEnabled(true);
        list.setRowHeight(30);
        for (auto* child : std::initializer_list<Component*>{&title, &referenceLabel, &targetsLabel, &reference,
             &list, &align, &original, &aligned, &status, &publish, &anchor})
            addAndMakeVisible(child);
        for (auto* control : std::initializer_list<Component*>{&reference, &list, &align, &original, &aligned, &publish}) {
            control->setWantsKeyboardFocus(false);
            control->setMouseClickGrabsKeyboardFocus(false);
        }
        publish.setButtonText("Share guide");
        anchor.setTextToShowWhenEmpty("Guide project start (seconds)", Colours::grey);
        anchor.setInputRestrictions(20, "0123456789.-");
        anchor.onReturnKey = [this] { anchor.giveAwayKeyboardFocus(); };
        anchor.onEscapeKey = [this] { anchor.giveAwayKeyboardFocus(); };
        align.onClick = [this] {
            if (auto* dc = processor.controller()) {
                if (dc->busy()) { dc->cancelRender(); return; }
                Clip guide;
                if (reference.getSelectedId() == savedId && saved) {
                    guide = *saved;
                } else if (reference.getSelectedId() == externalId && sharedGuide()) {
                    guide = *sharedGuide();
                    guide.id.clear();
                    guide.range.start = anchor.getText().getDoubleValue();
                } else if (reference.getSelectedItemIndex() >= 0
                    && size_t(reference.getSelectedItemIndex()) < clips.size())
                    guide = clips[size_t(reference.getSelectedItemIndex())];
                dc->start(guide, selected());
            }
        };
        publish.onClick = [this] {
            const auto index = reference.getSelectedItemIndex();
            if (index >= 0 && size_t(index) < clips.size() && clips[size_t(index)].canAlign)
                sharedGuide() = clips[size_t(index)];
        };
        original.onClick = [this] { if (auto* dc = processor.controller()) dc->toggle(selected(), false); };
        aligned.onClick = [this] { if (auto* dc = processor.controller()) dc->toggle(selected(), true); };
        startTimer(200);
        timerCallback();
    }
    void paint(Graphics& g) override { g.fillAll(Colour(0xff171b24)); }
    void resized() override {
        auto bounds = getLocalBounds().reduced(18);
        title.setBounds(bounds.removeFromTop(34));
        referenceLabel.setBounds(bounds.removeFromTop(22));
        auto row = bounds.removeFromTop(34);
        publish.setBounds(row.removeFromRight(110).reduced(3));
        reference.setBounds(row.reduced(3));
        anchor.setBounds(bounds.removeFromTop(28).reduced(3));
        targetsLabel.setBounds(bounds.removeFromTop(24));
        status.setBounds(bounds.removeFromBottom(30));
        auto buttons = bounds.removeFromBottom(40);
        align.setBounds(buttons.removeFromLeft(150).reduced(3));
        original.setBounds(buttons.removeFromLeft(100).reduced(3));
        aligned.setBounds(buttons.removeFromLeft(100).reduced(3));
        list.setBounds(bounds.reduced(3));
    }
private:
    static constexpr int externalId = 100000, savedId = 100001;
    static std::optional<Clip>& sharedGuide() { static std::optional<Clip> guide; return guide; }
    std::vector<Clip> selected() const {
        std::vector<Clip> result;
        for (int i = 0; i < int(clips.size()); ++i)
            if (list.isRowSelected(i)) result.push_back(clips[size_t(i)]);
        return result;
    }
    int getNumRows() override { return int(clips.size()); }
    void paintListBoxItem(int row, Graphics& g, int width, int height, bool selected) override {
        if (row < 0 || size_t(row) >= clips.size()) return;
        if (selected) g.fillAll(Colour(0xff34516a));
        auto& clip = clips[size_t(row)];
        g.setColour(Colours::white);
        const auto text = clip.name + "   " + String(clip.range.start, 2) + " s   Â·   "
            + (clip.aligned ? "Aligned" : clip.hasRender ? "Original" : clip.canAlign ? "Ready" : "Unavailable");
        g.drawFittedText(text, 8, 0, width - 16, height, Justification::centredLeft, 1);
    }
    void timerCallback() override {
        if (auto* dc = processor.controller()) {
            auto current = dc->clips();
            auto currentSaved = dc->savedGuide();
            const auto id = reference.getSelectedId();
            const bool initial = reference.getNumItems() == 0;
            String old;
            if (id > 0 && id < externalId && size_t(id - 1) < clips.size()) old = clips[size_t(id - 1)].id;
            if (initial && old.isEmpty()) old = dc->savedDirectGuide();
            const auto selectedClips = selected();
            bool changed = current.size() != clips.size();
            if (!changed)
                for (size_t i = 0; i < current.size(); ++i)
                    if (current[i].id != clips[i].id || current[i].name != clips[i].name) { changed = true; break; }
            clips = std::move(current);
            if (bool(saved) != bool(currentSaved)
                || (saved && currentSaved && saved->audio != currentSaved->audio)) changed = true;
            saved = std::move(currentSaved);
            const auto expectedItems = int(clips.size()) + int(bool(sharedGuide())) + int(bool(saved));
            if (changed || reference.getNumItems() != expectedItems) {
                reference.clear(dontSendNotification);
                int restoreId = 0;
                for (int i = 0; i < int(clips.size()); ++i) {
                    reference.addItem(clips[size_t(i)].name + " Â· " + String(clips[size_t(i)].range.start, 2) + " s", i + 1);
                    if (clips[size_t(i)].id == old) restoreId = i + 1;
                }
                if (sharedGuide()) reference.addItem("Shared guide: " + sharedGuide()->name, externalId);
                if (saved) reference.addItem("Saved guide: " + saved->name, savedId);
                if ((id == savedId || (initial && restoreId == 0)) && saved) restoreId = savedId;
                if (id == externalId && sharedGuide()) restoreId = externalId;
                reference.setSelectedId(restoreId, dontSendNotification);
                list.deselectAllRows();
                for (int i = 0; i < int(clips.size()); ++i)
                    for (auto& selection : selectedClips)
                        if (clips[size_t(i)].id == selection.id) list.selectRow(i, false, false);
            }
            list.updateContent();
            list.repaint();
            const bool external = reference.getSelectedId() == externalId;
            anchor.setEnabled(external);
            align.setButtonText(dc->busy() ? "Cancel" : "Align");
            align.setEnabled(dc->busy() || (reference.getSelectedId() != 0 && (!external || anchor.getText().isNotEmpty())
                && list.getNumSelectedRows() > 0));
            status.setText(dc->status, dontSendNotification);
        } else {
            status.setText("Assign HEAVEN Align to an audio clip using the host's ARA integration.", dontSendNotification);
            align.setEnabled(false);
        }
    }
    Processor& processor;
    Label title, referenceLabel, targetsLabel, status;
    ComboBox reference;
    TextEditor anchor;
    ListBox list;
    TextButton align{"Align"}, original{"Original"}, aligned{"Aligned"}, publish;
    std::vector<Clip> clips;
    std::optional<Clip> saved;
};
AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new heaven::ara::Processor(); }
const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory() {
    return juce::ARADocumentControllerSpecialisation::createARAFactory<heaven::ara::Controller>();
}
