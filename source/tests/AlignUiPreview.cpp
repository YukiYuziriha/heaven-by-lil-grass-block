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
void clickButton(Component& root, const String& text) {
    for (auto* child : root.getChildren()) {
        if (auto* b = dynamic_cast<TextButton*>(child); b && b->getButtonText() == text && b->isVisible()) { b->onClick(); return; }
        clickButton(*child, text);
    }
}
void pump(int ms) { for (int i = 0; i < ms / 10; ++i) { Timer::callPendingTimersSynchronously(); Thread::sleep(10); } }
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
