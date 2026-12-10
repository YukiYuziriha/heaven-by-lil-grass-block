// PROTOTYPE preview: renders the Align placement variants (A-D) in all four skins, offscreen.
#include <fstream>
#include <cstring>
#include <string>
#include "PluginEditor.h"
#include <iostream>
#include <cstdlib>

using namespace juce;
using namespace vocalstack;

namespace {
TextButton* findButton(Component& root, const String& text) {
    for (auto* child : root.getChildren()) {
        if (auto* b = dynamic_cast<TextButton*>(child); b && b->getButtonText().startsWith(text) && b->isVisible())
            return b;
        if (auto* b = findButton(*child, text)) return b;
    }
    return nullptr;
}
void clickButton(Component& root, const String& text) {
    if (auto* button = findButton(root, text)) button->onClick();
}

void pump(int ms) { for (int i = 0; i < ms / 10; ++i) { Timer::callPendingTimersSynchronously(); Thread::sleep(10); } }

Component* findComponent(Component& root, const String& id) {
    if (root.getComponentID() == id) return &root;
    for (auto* child : root.getChildren())
        if (auto* found = findComponent(*child, id)) return found;
    return nullptr;
}

int renderExportLayouts(const File& output) {
    _putenv_s("HEAVEN_ALIGN_PROTO", "");
    struct ScratchStore {
        File path = File::getSpecialLocation(File::tempDirectory).getChildFile("hr-" + Uuid().toString().substring(0, 8));
        ~ScratchStore() { path.deleteRecursively(); }
    } scratch;
    Processor owner(scratch.path);
    owner.setSkin(1);
    auto& session = owner.alignSession();
    constexpr unsigned rate = 48000;
    session.prepare(rate, 1024);
    std::vector<float> guide(rate * 8), dub(guide.size());
    const auto phrase = [](double t) {
        float sample = 0.0f;
        const std::array<double, 8> onsets{0.25, 0.76, 1.26, 2.0, 3.25, 4.65, 5.55, 6.4};
        const std::array<double, 8> lengths{0.31, 0.34, 0.52, 0.85, 1.12, 0.45, 0.61, 1.1};
        for (size_t i = 0; i < onsets.size(); ++i) {
            const auto time = t - onsets[i];
            if (time < 0 || time >= lengths[i]) continue;
            const double pitch = 145.0 + 13.0 * double(i % 4);
            const double envelope = std::pow(std::sin(MathConstants<double>::pi * time / lengths[i]), 0.9);
            sample += float(0.65 * envelope * std::sin(MathConstants<double>::twoPi * pitch * time));
        }
        return sample;
    };
    for (size_t i = 0; i < guide.size(); ++i) {
        const auto t = double(i) / rate;
        guide[i] = phrase(t);
        dub[i] = 0.85f * phrase((t - 0.15) * 0.97);
    }
    session.restoreProject({}, std::move(dub), std::move(guide), 0, rate);
    session.waitIdle();
    if (!session.readyTake() || session.getUseAligned()) return 4;

    TemporaryFile testWav(".wav");
    const auto take = session.readyTake();
    if (!writeAlignedWav(*take, testWav.getFile())) return 5;
    WavAudioFormat format;
    std::unique_ptr<AudioFormatReader> reader(format.createReaderFor(testWav.getFile().createInputStream().release(), true));
    if (!reader || reader->sampleRate != rate || reader->numChannels != 1
        || reader->lengthInSamples != int64(take->aligned.size()) || !reader->usesFloatingPointData) return 6;
    AudioBuffer<float> decoded(1, int(take->aligned.size()));
    if (!reader->read(&decoded, 0, decoded.getNumSamples(), 0, true, false)
        || !std::equal(take->aligned.begin(), take->aligned.end(), decoded.getReadPointer(0))) return 7;

    auto references = owner.referenceViewCallbacks();
    if (!references.setReference() || !references.erase("local", 6.0, 7.5)) return 24;
    const auto initial = references.snapshot();
    const auto* local = initial.lanes.empty() ? nullptr : &initial.lanes.front();
    if (!local || local->id != "local" || local->clips.size() != 2
        || !references.transfer("local", local->clips.front().id, "shared", 2.0, true)
        || !references.transfer("local", local->clips.back().id, "shared", 9.0, true)) return 25;
    session.waitIdle();

    Component peer;
    Editor editor(owner);
    editor.getProperties().set(vocalstackAnimationTimeOverrideProperty, 0.0);
    peer.addAndMakeVisible(editor);
    peer.setSize(940, 900);
    clickButton(editor, "Align");
    editor.setSize(940, 900);
    auto* panel = findComponent(editor, "alignPanel");
    if (!panel) return 8;
    const auto* drag = findComponent(*panel, "alignDragWav");
    const auto* timeline = findComponent(*panel, "alignReferenceTimeline");
    if (!drag || !drag->isEnabled() || !timeline || !timeline->isVisible()) return 9;
    const std::array<const char*, 5> names{"01-capture-banner", "02-capture-toolbar", "03-waveform-action",
                                           "04-controls-action", "05-footer-action"};
    for (size_t i = 0; i < names.size(); ++i) {
        panel->getProperties().set("alignPreviewDropPlacement", int(i));
        panel->resized();
        pump(150);
        const auto path = output.getChildFile(String(names[i]) + ".png");
        TemporaryFile temporary(path);
        auto stream = temporary.getFile().createOutputStream();
        const auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f);
        if (!stream || !PNGImageFormat().writeImageToStream(image, *stream)) return 10;
        stream.reset();
        if (!temporary.overwriteTargetFileWithTemporary()) return 11;
        std::cout << path.getFullPathName() << " " << image.getWidth() << "x" << image.getHeight() << "\n";
    }
    std::cout << "Aligned WAV round trip preserved every sample\n";
    return 0;
}

int checkHeaderLayout() {
    _putenv_s("HEAVEN_ALIGN_PROTO", "");
    for (int skin = 0; skin < 4; ++skin) {
        Processor owner;
        owner.setSkin(skin);
        Component peer;
        Editor editor(owner);
        peer.addAndMakeVisible(editor);
        peer.setSize(1240, 900);
        const auto checkViews = [&](int width, bool stack) {
            editor.setSize(width, 880);
            int previousRight = 0;
            for (const auto* name : {"Stack", "Routing", "FX Only", "Align"}) {
                auto* button = findButton(editor, name);
                if (!button || button->getX() - previousRight < 6) {
                    std::cerr << "Header gap for " << name << " on skin " << skin << "\n";
                    return false;
                }
                previousRight = button->getRight();
                const auto font = button->getLookAndFeel().getTextButtonFont(*button, button->getHeight());
                if (GlyphArrangement::getStringWidth(font, button->getButtonText())
                    > float(button->getWidth() - 2 * actionButtonStyle::textInset) + 0.5f) {
                    std::cerr << "Header label " << name << " on skin " << skin << "\n";
                    return false;
                }
            }
            auto* next = findButton(editor, stack ? "SKIN" : "BYPASS");
            return next != nullptr && next->getX() - previousRight >= 12;
        };
        if (!checkViews(940, true)) return 12 + skin;
        clickButton(editor, "Routing");
        if (!checkViews(940, false) || !checkViews(1240, false)) return 16 + skin;
        clickButton(editor, "Align");
        if (!checkViews(940, false)) return 20 + skin;
        auto* timeline = findComponent(editor, "alignReferenceTimeline");
        auto* mix = findComponent(editor, "alignReferenceMix");
        if (!timeline || !mix || !timeline->isVisible()) return 26;
        const auto firstWidth = timeline->getWidth();
        const auto settingsWidth = mix->getWidth();
        if (!checkViews(1240, false) || timeline->getWidth() - firstWidth != 300
            || mix->getWidth() != settingsWidth) return 28 + skin;
    }
    std::cout << "View buttons fit with clearance in all four skins at 940 and 1240 px. Align timeline widens while controls stay fixed.\n";
    return 0;
}
}

static bool readGolden(const std::string& path, unsigned& sr, std::vector<float>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
    size_t p = 12;
    while (p + 8 <= b.size()) {
        uint32_t sz; std::memcpy(&sz, &b[p + 4], 4);
        if (!std::memcmp(&b[p], "fmt ", 4)) std::memcpy(&sr, &b[p + 12], 4);
        if (!std::memcmp(&b[p], "data", 4)) { out.resize(sz / 4); std::memcpy(out.data(), &b[p + 8], sz / 4 * 4); return true; }
        p += 8 + sz + (sz & 1);
    }
    return false;
}

int main(int argc, char** argv) {
    ScopedJuceInitialiser_GUI gui;
    const File out = File::getCurrentWorkingDirectory().getChildFile(argc > 1 ? argv[1] : "align-shots");
    out.createDirectory();
    if (argc > 2 && std::string(argv[2]) == "export-layouts") return renderExportLayouts(out);
    if (argc > 2 && std::string(argv[2]) == "check-header") return checkHeaderLayout();
    const char* skins[] = {"device", "neon", "spectral", "grass"};
    // live mode: AlignUiPreview <outdir> live <goldenDir> <name>: real panel, session fed with a golden pair
    const bool live = argc > 2 && std::string(argv[2]) == "live";
    for (const char variant : {'A', 'B', 'C', 'D'}) {
        if (live && variant != 'D') continue;
        const char one[2] = {variant, 0};
        const char* value = live ? "DLIVE" : one;
        _putenv_s("HEAVEN_ALIGN_PROTO", value);
        for (int skin = 0; skin < 4; ++skin) {
            auto owner = std::make_unique<Processor>();
            owner->setSkin(skin);
            if (live) {
                unsigned sr = 0, s2 = 0; std::vector<float> g, d;
                const std::string base = std::string(argv[3]) + "/" + argv[4];
                if (!readGolden(base + "_guide.wav", sr, g) || !readGolden(base + "_dub.wav", s2, d)) return 3;
                auto& se = owner->alignSession();
                se.prepare(sr, 4096); se.arm();
                const float* o1 = nullptr; const float* o2 = nullptr;
                for (size_t i = 0; i < g.size(); i += 480) {
                    const int n = int(std::min<size_t>(480, g.size() - i));
                    const float* dub[2] = {d.data() + i, d.data() + i}; const float* gd[2] = {g.data() + i, g.data() + i};
                    se.process(dub, 2, gd, 2, n, true, int64_t(i), o1, o2);
                }
                const float* dub[2] = {d.data(), d.data()};
                se.process(dub, 2, nullptr, 0, 16, false, int64_t(g.size()), o1, o2);
                se.waitIdle();
                if (skin == 0) { // project state round trip: save, load into a fresh processor, must re-align identically
                    se.setSettings([] { heaven::align::Settings x; x.pitchEdit = true; x.levelEdit = true; x.tightnessAlignment = 20; return x; }());
                    se.waitIdle(); MemoryBlock state; owner->getStateInformation(state);
                    auto other = std::make_unique<Processor>();
                    other->alignSession().prepare(sr, 4096);
                    other->setStateInformation(state.getData(), int(state.getSize()));
                    other->alignSession().waitIdle();
                    const auto a = se.take(), b = other->alignSession().take();
                    std::cout << "state bytes " << state.getSize() << ", roundtrip "
                              << (a && b && a->aligned == b->aligned && other->alignSession().settings() == se.settings() ? "IDENTICAL" : "DIFFERENT") << "\n";
                    se.setSettings(heaven::align::Settings{}); se.waitIdle();
                }
            }
            Component peer;
            Editor editor(*owner);
            editor.getProperties().set(vocalstackAnimationTimeOverrideProperty, 0.0);
            peer.addAndMakeVisible(editor);
            peer.setSize(940, 1000);
            if (variant == 'A' || variant == 'D') { editor.setSize(940, 880); clickButton(editor, "Align"); }
            else if (variant == 'C') { editor.setSize(940, 880); clickButton(editor, "Routing"); }
            pump(150);
            editor.setSize(940, editor.getHeight()); // force relayout
            pump(150);
            const auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f);
            File file = out.getChildFile(String(live ? "live" : "variant") + (live ? '-' : variant) + "-" + skins[skin] + ".png");
            FileOutputStream stream(file);
            stream.setPosition(0); stream.truncate();
            PNGImageFormat().writeImageToStream(image, stream);
            std::cout << file.getFullPathName() << " " << image.getWidth() << "x" << image.getHeight() << "\n";
            if (live && skin == 1)
                for (const char* tab : {"Pitch", "Level", "Detect"}) {
                    clickButton(editor, tab);
                    pump(150);
                    const auto img = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f);
                    File f2 = out.getChildFile(String("live-neon-") + tab + ".png");
                    FileOutputStream st2(f2);
                    st2.setPosition(0); st2.truncate();
                    PNGImageFormat().writeImageToStream(img, st2);
                }
        }
    }
    return 0;
}
