// PROTOTYPE preview: renders the Align placement variants (A-D) in all four skins, offscreen.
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

int main(int argc, char** argv) {
    ScopedJuceInitialiser_GUI gui;
    const File out = File::getCurrentWorkingDirectory().getChildFile(argc > 1 ? argv[1] : "align-shots");
    out.createDirectory();
    const char* skins[] = {"device", "neon", "spectral", "grass"};
    for (const char variant : {'A', 'B', 'C', 'D'}) {
        const char value[2] = {variant, 0};
        _putenv_s("HEAVEN_ALIGN_PROTO", value);
        for (int skin = 0; skin < 4; ++skin) {
            auto owner = std::make_unique<Processor>();
            owner->setSkin(skin);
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
            File file = out.getChildFile(String("variant") + variant + "-" + skins[skin] + ".png");
            FileOutputStream stream(file);
            stream.setPosition(0); stream.truncate();
            PNGImageFormat().writeImageToStream(image, stream);
            std::cout << file.getFullPathName() << " " << image.getWidth() << "x" << image.getHeight() << "\n";
        }
    }
    return 0;
}
