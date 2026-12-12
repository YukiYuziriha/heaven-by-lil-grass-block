#pragma once
#include "TuneEffect.h"
#include "ModulationUI.h"

namespace vocalstack {
class TuneDisplay final : public juce::Component {
    using P = CreativeParameter;
    Processor& owner;
    size_t slot;
    bool neon = false, shape = false, dragging = false, retained = false;
    FxMonitorFrame frame{};
    std::array<juce::TextButton, 2> views;
    std::array<juce::TextButton, 12> notes;
    juce::Rectangle<int> plot;
    juce::String id(P p) const { return creativeParameterId(slot, size_t(p)); }
    float get(P p) const { return owner.parameters.getRawParameterValue(id(p))->load(); }
    void begin(P p) {
        if (onBegin) onBegin(id(p));
        owner.parameters.getParameter(id(p))->beginChangeGesture();
    }
    void set(P p, float v) {
        auto* param = owner.parameters.getParameter(id(p));
        param->setValueNotifyingHost(param->convertTo0to1(v));
    }
    void end(P p) { owner.parameters.getParameter(id(p))->endChangeGesture(); }
    void apply(std::initializer_list<std::pair<P, float>> values) {
        for (auto v : values) begin(v.first);
        for (auto v : values) set(v.first, v.second);
        for (auto v : values) end(v.first);
        if (onFinish) onFinish();
        refresh();
    }
    unsigned mask() const { return tuneMask(0, unsigned(get(P::tuneScale)), unsigned(get(P::tuneMask))); }
    void flip(unsigned i) {
        const auto next = mask() ^ (1u << ((i + 12 - unsigned(get(P::tuneKey))) % 12));
        if (next) apply({{P::tuneMask, float(next)}, {P::tuneScale, 4.f}});
    }
public:
    std::function<void(const juce::String&)> onBegin;
    std::function<void()> onFinish;
    TuneDisplay(Processor& processor, size_t fxSlot) : owner(processor), slot(fxSlot) {
        for (unsigned i = 0; i < views.size(); ++i) {
            views[i].setButtonText(i ? "Accent Shape" : "Pitch History");
            views[i].onClick = [this, i] { shape = i != 0; refresh(); };
            addAndMakeVisible(views[i]);
        }
        constexpr const char* names[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        for (unsigned i = 0; i < notes.size(); ++i) {
            notes[i].setButtonText(names[i]);
            notes[i].setTooltip("Toggle this pitch class to edit a custom scale.");
            notes[i].onClick = [this, i] { flip(i); };
            addAndMakeVisible(notes[i]);
        }
    }
    ~TuneDisplay() override {
        if (retained) owner.releaseFxMonitor(slot);
        if (dragging) { end(P::tuneImpact); end(P::tuneTail); }
    }
    void preset(int i) {
        apply({{P::tuneRetune, i == 1 ? 65.f : 0.f}, {P::tuneAmount, i == 1 ? 85.f : 100.f},
               {P::tuneFlex, i == 1 ? 30.f : 0.f}, {P::tuneHumanize, i == 1 ? 55.f : 0.f},
               {P::tuneImpact, i == 2 ? 80.f : 0.f}, {P::tuneTail, i == 2 ? 55.f : 45.f}});
    }
    void setNeon(bool enabled) {
        neon = enabled;
        const auto palette = themePalette(*this, neon);
        for (auto& b : views) modulationui::styleButton(b, palette);
        for (auto& b : notes) modulationui::styleButton(b, palette);
        repaint();
    }
    void refresh() {
        const bool wanted = isShowing() && !shape;
        if (wanted != retained) {
            if (wanted) owner.retainFxMonitor(slot); else owner.releaseFxMonitor(slot);
            retained = wanted;
        }
        if (wanted) owner.readFxMonitor(slot, frame);
        const auto bits = tuneMask(unsigned(get(P::tuneKey)), 4, mask());
        for (unsigned i = 0; i < notes.size(); ++i)
            notes[i].setToggleState((bits & (1u << i)) != 0, juce::dontSendNotification);
        views[0].setToggleState(!shape, juce::dontSendNotification);
        views[1].setToggleState(shape, juce::dontSendNotification);
        repaint();
    }
    void resized() override {
        auto area = getLocalBounds();
        auto top = area.removeFromTop(28);
        views[0].setBounds(top.removeFromLeft(top.getWidth()/2).reduced(1,0));
        views[1].setBounds(top.reduced(1,0));
        const int cols = getWidth() < 360 ? 6 : 12;
        auto bottom = area.removeFromBottom(30 * (12/cols));
        for (int i = 0; i < 12; ++i) {
            int x = i%cols * getWidth()/cols;
            notes[size_t(i)].setBounds(x+1, bottom.getY()+30*(i/cols), (i%cols+1)*getWidth()/cols-x-2, 27);
        }
        plot = area.withTrimmedTop(24).reduced(10, 10);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (!shape || !plot.expanded(6).contains(e.getPosition())) return;
        dragging = true; begin(P::tuneImpact); begin(P::tuneTail); mouseDrag(e);
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (!dragging || plot.isEmpty()) return;
        set(P::tuneImpact, juce::jlimit(0.f, 200.f, 200.f*(plot.getBottom()-e.y)/plot.getHeight()));
        set(P::tuneTail, juce::jlimit(3.f, 200.f, 3.f+197.f*(e.x-plot.getX())/plot.getWidth()));
        repaint();
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (!dragging) return;
        dragging = false; end(P::tuneImpact); end(P::tuneTail);
        if (onFinish) onFinish();
    }
    void paint(juce::Graphics& g) override {
        if (plot.isEmpty()) return;
        const auto c = themePalette(*this, neon);
        const auto r = plot.toFloat();
        g.setColour(c.inset); g.fillRoundedRectangle(r.expanded(8,7), 5.f);
        g.setColour(c.border);
        for (int i = 0; i <= 8; ++i) {
            g.drawVerticalLine(plot.getX()+plot.getWidth()*i/8, r.getY(), r.getBottom());
            g.drawHorizontalLine(plot.getY()+plot.getHeight()*i/8, r.getX(), r.getRight());
        }
        g.setFont(themeFont(*this, 12.f));
        g.setColour(c.muted);
        g.drawText(shape ? "Drag to set Impact and Tail" : "Input", 6, 29, getWidth()-12, 20, juce::Justification::centredLeft);
        g.setColour(c.accent);
        if (shape) {
            const float length = get(P::tuneTail), height = get(P::tuneImpact)*r.getHeight()/200;
            juce::Path curve;
            for (int i = 0; i <= 160; ++i) {
                float x = r.getX()+r.getWidth()*i/160, y = r.getBottom()-height*std::exp(-1.25f*i/length);
                if (i) curve.lineTo(x,y); else curve.startNewSubPath(x,y);
            }
            g.strokePath(curve, juce::PathStrokeType(2.f));
            float x = r.getX()+r.getWidth()*(length-3)/197, y = r.getBottom()-height;
            g.drawLine(r.getX(), y, x, y); g.drawLine(x, y, x, r.getBottom());
            g.fillEllipse(x-5,y-5,10,10);
            return;
        }
        g.drawText("Tuned", 56, 29, 90, 20, juce::Justification::centredLeft);
        float lo = 200, hi = -200;
        if (frame.nodeKind == int(NodeType::tune))
            for (auto bin : frame.history) if (bin.inputPitch > 0 && bin.pitchRatio > 0) {
                float wet = bin.inputPitch + 12*std::log2(bin.pitchRatio);
                lo = std::min({lo, bin.inputPitch, wet}); hi = std::max({hi, bin.inputPitch, wet});
            }
        if (hi < lo) {
            g.setColour(c.muted); g.drawText("Play a solo vocal", plot, juce::Justification::centred); return;
        }
        float centre = (hi+lo)/2, range = std::max(12.f, hi-lo+3);
        for (int wet = 0; wet < 2; ++wet) {
            juce::Path line;
            bool connected = false;
            for (size_t i = 0; i < frame.history.size(); ++i) {
                const auto& bin = frame.history[i];
                if (bin.inputPitch <= 0 || bin.pitchRatio <= 0) { connected = false; continue; }
                float pitch = bin.inputPitch + (wet ? 12*std::log2(bin.pitchRatio) : 0.f);
                float x = r.getX()+r.getWidth()*float(i)/float(frame.history.size()-1);
                float y = r.getCentreY()+(centre-pitch)*r.getHeight()/range;
                if (connected) line.lineTo(x,y); else line.startNewSubPath(x,y);
                connected = true;
            }
            g.setColour(wet ? c.accent : c.muted);
            g.strokePath(line, juce::PathStrokeType(wet ? 2.f : 1.5f));
        }
    }
};
}

