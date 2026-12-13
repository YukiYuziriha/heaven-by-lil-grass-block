#pragma once

#include "VisualTheme.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace vocalstack {

class AlignToolButton final : public juce::TextButton {
public:
    explicit AlignToolButton(const juce::String& name) : TextButton(name) {
        setComponentID("alignTool" + name);
        setTitle(name);
    }

    static void drawGlyph(juce::Graphics& g, int index, juce::Rectangle<float> box, juce::Colour ink) {
        juce::Graphics::ScopedSaveState save(g);
        const float scale = juce::jmin(box.getWidth(), box.getHeight()) / 20.f;
        g.addTransform(juce::AffineTransform::scale(scale).translated(
            box.getCentreX() - 10.f * scale, box.getCentreY() - 10.f * scale));
        juce::Path shape;
        g.setColour(ink);
        switch (index) {
            case 0:
                shape.startNewSubPath(3, 1);
                shape.lineTo(16, 11); shape.lineTo(10, 11); shape.lineTo(14, 18);
                shape.lineTo(11, 19); shape.lineTo(7, 12); shape.lineTo(3, 16);
                shape.closeSubPath();
                g.fillPath(shape);
                return;
            case 1:
                g.drawLine(10, 3, 10, 17, 1.7f);
                for (float y : {3.f, 17.f}) g.drawLine(6, y, 14, y, 1.7f);
                return;
            case 2:
                shape.startNewSubPath(3, 17);
                shape.lineTo(4, 12); shape.lineTo(14, 2); shape.lineTo(18, 6);
                shape.lineTo(8, 16); shape.closeSubPath();
                g.drawLine(11, 5, 15, 9, 1.6f);
                g.drawLine(4, 12, 8, 16, 1.4f);
                break;
            case 3:
                shape.addRoundedRectangle(3, 7, 9, 11, 1);
                shape.addRectangle(6, 3, 4, 4);
                for (auto pt : {juce::Point<float>(13, 5), {17, 3}, {17, 7}})
                    g.fillEllipse(pt.x - 1, pt.y - 1, 2, 2);
                break;
            case 4:
                shape.startNewSubPath(2, 18); shape.lineTo(9, 6);
                shape.lineTo(14, 11); shape.closeSubPath();
                g.drawLine(11, 8, 17, 2, 3.8f);
                break;
            default:
                shape.startNewSubPath(3, 13); shape.lineTo(11, 2); shape.lineTo(18, 7);
                shape.lineTo(10, 18); shape.closeSubPath();
                g.drawLine(6, 9, 13, 14, 1.6f);
                g.drawLine(10, 18, 18, 18, 1.6f);
        }
        g.strokePath(shape, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved));
    }

private:
    void paintButton(juce::Graphics& g, bool hover, bool down) override {
        const auto p = themePalette(*this);
        const bool active = getToggleState();
        const auto bg = active ? p.secondary : (hover || down) ? p.border : p.inset;
        g.setColour(bg);
        g.fillRect(getLocalBounds());
        const auto name = getButtonText();
        const int index = name == "Pointer" ? 0 : name == "Time" ? 1 : name == "Pencil" ? 2
                        : name == "Spray" ? 3 : name == "Knife" ? 4 : 5;
        drawGlyph(g, index, getLocalBounds().toFloat().reduced(3), active ? bg.contrasting() : p.text);
    }
};

} // namespace vocalstack
