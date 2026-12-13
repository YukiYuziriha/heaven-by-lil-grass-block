#pragma once
#include "TuneEffect.h"
#include "ModulationUI.h"

namespace vocalstack {
class TuneDisplay final : public juce::Component, private juce::Timer {
    using P = CreativeParameter;
    static constexpr int historyWidth = int(FxMonitorFrame::historyCount);
    static constexpr float sweepGap = .025f * historyWidth;
    static constexpr auto noteNames = std::to_array<const char*>({"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"});
    Processor& owner;
    size_t slot;
    bool neon = false, shape = false, dragging = false, retained = false;
    bool hasHistory = false, hasPitchRange = false;
    FxMonitorFrame frame{};
    uint64_t epoch = 0, sequence = 0, latestBin = 0;
    uint32_t node = 0;
    double sweepStart = 0, sweepEnd = 0, sweepTime = 0;
    int lowNote = 52, semitones = 16;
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

    static bool voiced(const FxMonitorFrame::HistoryBin& bin) {
        return bin.inputPitch > 0 && std::isfinite(bin.inputPitch)
            && bin.pitchRatio > 0 && std::isfinite(bin.pitchRatio);
    }
    static float corrected(const FxMonitorFrame::HistoryBin& bin) {
        return bin.inputPitch + 12.f * std::log2(bin.pitchRatio);
    }
    static int pitchClass(int pitch) { return (pitch % 12 + 12) % 12; }
    static juce::String noteLabel(int note) {
        return juce::String(noteNames[size_t(pitchClass(note))]) + juce::String((note - pitchClass(note)) / 12 - 1);
    }
    void clearHistory() {
        stopTimer();
        hasHistory = hasPitchRange = false;
        lowNote = 52;
        semitones = 16;
    }
    double sweepPosition(double now) const {
        return std::lerp(sweepStart, sweepEnd, std::clamp((now - sweepTime) / 45., 0., 1.));
    }
    void timerCallback() override {
        if (sweepPosition(juce::Time::getMillisecondCounterHiRes()) >= sweepEnd) stopTimer();
        repaint();
    }
    void readHistory() {
        if (!owner.readFxMonitor(slot, frame) || frame.nodeKind != int(NodeType::tune)
            || frame.historyUsed == 0 || frame.historyBinSamples == 0) {
            clearHistory();
            return;
        }
        if (hasHistory && frame.sequence == sequence) return;
        const auto next = frame.historySamples / frame.historyBinSamples;
        const auto now = juce::Time::getMillisecondCounterHiRes();
        const bool reset = !hasHistory || epoch != frame.epoch || node != frame.nodeId
            || next < latestBin || next - latestBin >= FxMonitorFrame::historyCount;
        if (reset) clearHistory();
        sweepStart = reset ? double(next) : sweepPosition(now);
        sweepEnd = double(next);
        sweepTime = now;
        if (sweepStart < sweepEnd) startTimerHz(60);
        hasHistory = true;
        latestBin = next;
        sequence = frame.sequence;
        epoch = frame.epoch;
        node = frame.nodeId;

        const auto& bin = frame.history.back();
        if (!voiced(bin)) return;
        const float minimum = std::min(bin.inputPitch, corrected(bin));
        const float maximum = std::max(bin.inputPitch, corrected(bin));
        constexpr int guard = 2;
        semitones = std::max(semitones, int(std::ceil((maximum - minimum + 2 * guard) / 4)) * 4);
        if (!hasPitchRange) lowNote = juce::roundToInt((minimum + maximum - semitones) * .5f);
        else lowNote = std::clamp(lowNote, int(std::ceil(maximum + guard)) - semitones,
                                 std::max(int(std::floor(minimum - guard)), int(std::ceil(maximum + guard)) - semitones));
        hasPitchRange = true;
    }

    void paintHistory(juce::Graphics& g, juce::Rectangle<float> area, const ThemePalette& colours) const {
        auto labels = area.removeFromLeft(36.f);
        if (area.getWidth() < 1.f || area.getHeight() < 1.f) return;
        const auto inputColour = colours.secondary.interpolatedWith(colours.muted, .45f);
        const auto tunedColour = colours.accent;
        const auto pitchY = [&](float pitch) {
            return area.getBottom() - (pitch - float(lowNote)) * area.getHeight() / float(semitones);
        };
        const auto sweepX = [&](double column) {
            return area.getX() + float(column / historyWidth) * area.getWidth();
        };
        const auto scale = tuneMask(unsigned(get(P::tuneKey)), 4, mask());
        const auto row = area.getHeight() / float(semitones);
        const int labelStep = std::max(1, int(std::ceil(12.f / row)));
        for (int step = 0; step <= semitones; ++step) {
            const int note = lowNote + step;
            const float y = pitchY(float(note));
            const bool enabled = (scale & (1u << pitchClass(note))) != 0;
            if (enabled) {
                g.setColour(tunedColour.withAlpha(.065f));
                g.fillRect(area.getIntersection({area.getX(), y - row * .5f, area.getWidth(), row}));
            }
            g.setColour(colours.border.withAlpha(pitchClass(note) == 0 ? .9f : .45f));
            g.drawHorizontalLine(juce::roundToInt(y), area.getX(), area.getRight());
            if (step % labelStep == 0) {
                g.setFont(themeFont(*this, 10.5f));
                g.setColour(enabled ? colours.text : colours.muted);
                g.drawText(noteLabel(note), juce::Rectangle<float>{labels.getX(), y - 6, labels.getWidth() - 6, 12},
                           juce::Justification::centredRight, false);
            }
        }
        g.setColour(colours.border.withAlpha(.65f));
        for (int division = 0; division <= 8; ++division)
            g.drawVerticalLine(juce::roundToInt(sweepX(division * historyWidth / 8.)), area.getY(), area.getBottom());

        const auto legend = [&](float x, juce::Colour colour, const juce::String& text) {
            g.setColour(colour);
            g.drawLine(x, 39, x + 12, 39, 2);
            g.drawText(text, juce::Rectangle<float>{x + 17, 29, 68, 20}, juce::Justification::centredLeft, false);
        };
        g.setFont(themeFont(*this, 12.f));
        legend(8, inputColour, "Input");
        legend(73, tunedColour, "Tuned");
        const auto& latest = frame.history.back();
        if (hasHistory && voiced(latest)) {
            const float estimate = corrected(latest);
            const auto pitch = juce::roundToInt(estimate);
            const auto cents = juce::roundToInt((estimate - float(pitch)) * 100);
            g.setColour(tunedColour);
            g.drawText(noteLabel(pitch) + (cents >= 0 ? "  +" : "  ") + juce::String(cents) + " ct",
                       138, 29, getWidth() - 148, 20, juce::Justification::centredRight);
        }
        if (!hasHistory) {
            g.setColour(colours.muted);
            g.drawText("Play a solo vocal", area, juce::Justification::centred, false);
            return;
        }

        const auto cursor = sweepPosition(juce::Time::getMillisecondCounterHiRes());
        const auto cursorColumn = std::fmod(cursor, double(historyWidth));
        const auto cursorX = sweepX(cursorColumn);
        g.setColour(colours.inset.withAlpha(.80f));
        const auto gapEnd = sweepX(cursorColumn + sweepGap);
        g.fillRect(area.getIntersection({cursorX, area.getY(), gapEnd - cursorX, area.getHeight()}));
        if (gapEnd > area.getRight())
            g.fillRect(area.withWidth(gapEnd - area.getRight()));

        juce::Graphics::ScopedSaveState clipped(g);
        g.reduceClipRegion(area.toNearestInt());
        for (const bool tuned : {false, true}) {
            juce::Path trace;
            std::optional<juce::Point<float>> previous, endpoint;
            std::optional<float> previousPitch;
            const auto oldest = latestBin - frame.historyUsed + 1;
            for (size_t i = 0; i < frame.historyUsed; ++i) {
                const auto binIndex = oldest + i;
                const auto& bin = frame.history[frame.history.size() - frame.historyUsed + i];
                const auto column = double(binIndex % historyWidth);
                const auto ahead = std::fmod(column - cursorColumn + historyWidth, double(historyWidth));
                if (!voiced(bin) || double(binIndex) > cursor || cursor - double(binIndex) >= historyWidth
                    || (ahead > 0 && ahead <= sweepGap)) {
                    previous.reset();
                    continue;
                }
                const auto pitch = tuned ? corrected(bin) : bin.inputPitch;
                const juce::Point<float> point{sweepX(column), pitchY(pitch)};
                if (previous && point.x > previous->x && std::abs(pitch - *previousPitch) < 4.f)
                    trace.lineTo(point);
                else
                    trace.startNewSubPath(point);
                previous = endpoint = point;
                previousPitch = pitch;
            }
            g.setColour(tuned ? tunedColour : inputColour.withAlpha(.85f));
            g.strokePath(trace, juce::PathStrokeType(tuned ? 2.2f : 1.4f, juce::PathStrokeType::curved));
            if (endpoint && area.contains(*endpoint)) {
                const float radius = tuned ? 3.f : 2.f;
                g.fillEllipse(endpoint->x - radius, endpoint->y - radius, radius * 2, radius * 2);
            }
        }
        g.setColour(colours.text.withAlpha(.43f));
        g.drawVerticalLine(juce::roundToInt(cursorX), area.getY(), area.getBottom());
    }

public:
    std::function<void(const juce::String&)> onBegin;
    std::function<void()> onFinish;
    TuneDisplay(Processor& processor, size_t fxSlot) : owner(processor), slot(fxSlot) {
        setComponentID("tuneDisplay");
        for (unsigned i = 0; i < views.size(); ++i) {
            views[i].setButtonText(i ? "Accent Shape" : "Pitch History");
            views[i].onClick = [this, i] { shape = i != 0; refresh(); };
            addAndMakeVisible(views[i]);
        }
        for (unsigned i = 0; i < notes.size(); ++i) {
            notes[i].setButtonText(noteNames[i]);
            notes[i].setTooltip("Toggle this pitch class to edit a custom scale.");
            notes[i].onClick = [this, i] { flip(i); };
            addAndMakeVisible(notes[i]);
        }
    }
    ~TuneDisplay() override {
        stopTimer();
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
        if (wanted) readHistory(); else if (hasHistory) clearHistory();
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
        if (!shape) {
            paintHistory(g, r, c);
            return;
        }
        g.setColour(c.border);
        for (int i = 0; i <= 8; ++i) {
            g.drawVerticalLine(plot.getX()+plot.getWidth()*i/8, r.getY(), r.getBottom());
            g.drawHorizontalLine(plot.getY()+plot.getHeight()*i/8, r.getX(), r.getRight());
        }
        g.setFont(themeFont(*this, 12.f));
        g.setColour(c.muted);
        g.drawText("Drag to set Impact and Tail", 6, 29, getWidth()-12, 20, juce::Justification::centredLeft);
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
    }
};
}

