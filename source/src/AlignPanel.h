#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cmath>
#include "VisualTheme.h"
#include "AlignSession.h"

namespace vocalstack {

// Align tab. With a session it shows the real capture/alignment; without one (UI preview tool)
// it shows fake demo data.
class AlignPanel final : public juce::Component, private juce::Timer {
    // Thick Mix rail in the same visual language as the shared Mix slider (prototype stand-in).
    struct MixLook final : juce::LookAndFeel_V4 {
        void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                              juce::Slider::SliderStyle, juce::Slider& s) override {
            const auto p = themePalette(s);
            const auto r = juce::Rectangle<int>(x, y, w, h);
            g.setColour(p.inset);
            g.fillRect(r);
            g.setColour(p.accent);
            g.fillRect(r.withRight(int(pos)));
            g.setColour(p.text);
            g.fillRect(int(pos) - 1, y - 2, 3, h + 4);
            g.setColour(p.border);
            g.drawRect(r);
            g.setColour(p.text);
            g.setFont(themeFont(s, 12.f));
            g.drawText(s.textFromValueFunction ? s.textFromValueFunction(s.getValue()) : juce::String(), r,
                       juce::Justification::centred, false);
        }
    };
public:
    ~AlignPanel() override { stopTimer(); mix.setLookAndFeel(nullptr); }
    enum class Layout { tab, tabSide, stackStrip, routingStrip };

    explicit AlignPanel(Layout l, heaven::align::Session* s = nullptr) : layout(l), session(s) {
        setComponentID("alignPanel");
        for (auto* b : {&capture, &clear, &import, &ab, &rerun, &exportWav, &reset}) {
            addAndMakeVisible(*b);
            b->setWantsKeyboardFocus(false);
            b->setMouseClickGrabsKeyboardFocus(false);
        }
        capture.setButtonText("Capture");
        clear.setButtonText("Clear");
        import.setButtonText("Import");
        ab.setButtonText("A/B Aligned");
        rerun.setButtonText("Re-run");
        exportWav.setButtonText("Export");
        reset.setButtonText("Reset");
        ab.setClickingTogglesState(true);
        ab.setToggleState(true, juce::dontSendNotification);
        ab.onClick = [this] { ab.setButtonText(ab.getToggleState() ? "A/B Aligned" : "A/B Original"); repaint(); };
        capture.setTooltip("Record the dub (this track) and the guide (sidechain) while the host plays");
        ab.setTooltip("Audition the aligned dub or the original dub");

        struct Spec { const char* name; double lo, hi, value; const char* unit; int dec; };
        const std::array<Spec, 5> specs{{{"Strength", 0, 100, 72, " %", 0}, {"Max shift", 0, 400, 150, " ms", 0},
                                         {"Natural", 0, 100, 20, " %", 0}, {"Consonants", 0, 100, 80, " %", 0},
                                         {"Smoothing", 0, 100, 35, " %", 0}}};
        for (size_t i = 0; i < knobs.size(); ++i) {
            auto& k = knobs[i];
            k.setName(specs[i].name);
            k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 96, 26);
            k.setRange(specs[i].lo, specs[i].hi, 1);
            k.setValue(specs[i].value, juce::dontSendNotification);
            k.setDoubleClickReturnValue(true, specs[i].value);
            k.setScrollWheelEnabled(false);
            k.setWantsKeyboardFocus(false);
            k.setMouseClickGrabsKeyboardFocus(false);
            const juce::String unit(specs[i].unit);
            k.textFromValueFunction = [unit](double v) { return juce::String(juce::roundToInt(v)) + unit; };
            addAndMakeVisible(k);
            k.updateText();
        }
        mix.setName("Align Mix");
        mix.setSliderStyle(juce::Slider::LinearHorizontal);
        mix.setLookAndFeel(&mixLook);
        mix.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        mix.setRange(0, 100, 1);
        mix.setValue(100, juce::dontSendNotification);
        mix.setScrollWheelEnabled(false);
        mix.setWantsKeyboardFocus(false);
        mix.setMouseClickGrabsKeyboardFocus(false);
        mix.textFromValueFunction = [](double v) { return "Align Mix " + juce::String(juce::roundToInt(v)) + " %"; };
        mix.setTooltip("True dry/wet blend between the original dub and the aligned dub");
        addAndMakeVisible(mix);
        for (int i = 0; i < 900; ++i) {
            guide[size_t(i)] = envelope(i / 900.0, 0.0);
            original[size_t(i)] = envelope(i / 900.0, -0.016);
            aligned[size_t(i)] = envelope(i / 900.0, 0.002);
        }
        if (session) wireSession();
    }

    void wireSession() {
        guide.fill(0.f); original.fill(0.f); aligned.fill(0.f);
        capture.onClick = [this] { session->arm(); refresh(); };
        clear.onClick = [this] { session->clear(); refresh(); };
        rerun.onClick = [this] { session->rerun(); refresh(); };
        ab.onClick = [this] {
            session->setUseAligned(ab.getToggleState());
            ab.setButtonText(ab.getToggleState() ? "A/B Aligned" : "A/B Original");
            repaint();
        };
        mix.onValueChange = [this] { session->setMix(float(mix.getValue() / 100.0)); };
        mix.setValue(double(session->getMix()) * 100.0, juce::dontSendNotification);
        ab.setToggleState(session->getUseAligned(), juce::dontSendNotification);
        ab.setButtonText(session->getUseAligned() ? "A/B Aligned" : "A/B Original");
        import.setEnabled(false);
        exportWav.setEnabled(false);
        reset.setEnabled(false);
        for (auto& k : knobs) { k.setEnabled(false); k.setTooltip("Not in the first version: the engine runs the original VoxSync default preset"); }
        import.setTooltip("Not in the first version");
        exportWav.setTooltip("Not in the first version");
        reset.setTooltip("Not in the first version");
        startTimerHz(10);
        refresh();
    }

    void refresh() {
        using S = heaven::align::Session;
        const auto st = session->state();
        const auto t = session->take();
        const bool hasTake = t != nullptr && (st == S::State::ready || st == S::State::working || st == S::State::captured);
        if (hasTake) {
            for (size_t i = 0; i < 900; ++i) { guide[i] = t->envGuide[i]; original[i] = t->envDub[i]; aligned[i] = t->envAligned[i]; }
        } else if (st == S::State::empty) {
            guide.fill(0.f); original.fill(0.f); aligned.fill(0.f);
        }
        rulerSeconds = t ? std::max(1.0, t->seconds) : 48.0;
        takeText = t ? juce::String(t->seconds, 1) + " s / " + juce::String(t->sampleRate / 1000.0, 1) + " kHz" : "no take";
        capture.setButtonText(st == S::State::armed ? "Armed..." : st == S::State::capturing ? "Stop" : "Capture");
        const bool busy = st == S::State::working || st == S::State::captured || st == S::State::capturing;
        clear.setEnabled(!busy);
        rerun.setEnabled(st == S::State::ready || st == S::State::failed);
        statusText = st == S::State::empty ? "EMPTY" : st == S::State::armed ? "ARMED" : st == S::State::capturing ? "CAPTURING"
            : st == S::State::captured || st == S::State::working ? "ALIGNING" : st == S::State::ready ? "ALIGNED" : "FAILED";
        if (st == S::State::ready && t) {
            stats = {{{"Mean shift", juce::String(t->meanShiftMs, 1) + " ms"}, {"Max shift", juce::String(juce::roundToInt(t->maxShiftMs)) + " ms"},
                      {"Voiced frames", juce::String(juce::roundToInt(t->voicedPercent)) + " %"}, {"Latency added", "0 samples"}}};
            warp = t->map; warpHop = t->hop;
        } else if (st == S::State::empty || st == S::State::failed) {
            stats = {{{"Mean shift", "-"}, {"Max shift", "-"}, {"Voiced frames", "-"}, {"Latency added", "0 samples"}}};
            warp.clear();
        }
        hint = st == S::State::armed ? "Press play: capture starts with the transport." :
               st == S::State::capturing ? "Capturing... stop the transport or press Stop." :
               st == S::State::empty ? "Route the guide to this plugin's sidechain, arm Capture, then play the section." :
               (st == S::State::ready && !session->sidechainWasHeard()) ? "No guide signal was heard on the sidechain." : "";
        repaint();
    }
    void timerCallback() override { refresh(); }

    static int stripHeight(Layout l) { return l == Layout::stackStrip ? 176 : 156; }

    void setStatusDot(bool) {}

    void paint(juce::Graphics& g) override {
        const auto p = themePalette(*this);
        const auto amber = juce::Colour(0xffffd166);
        const auto card = [&](juce::Rectangle<int> r, juce::Colour accent) {
            g.setColour(p.panel);
            g.fillRect(r);
            g.setColour(p.border);
            g.drawRect(r);
            g.setColour(accent);
            g.fillRect(r.getX(), r.getY(), r.getWidth(), 2);
        };
        const auto head = [&](const juce::String& t, juce::Rectangle<int> r, juce::Colour c) {
            g.setColour(c);
            g.setFont(themeFont(*this, 12.f, juce::Font::bold));
            g.drawText(t, r, juce::Justification::centredLeft, false);
        };
        const auto small = [&](const juce::String& t, juce::Rectangle<int> r, juce::Colour c,
                               juce::Justification j = juce::Justification::centredLeft, bool bold = false) {
            g.setColour(c);
            g.setFont(themeFont(*this, 11.f, bold ? juce::Font::bold : juce::Font::plain));
            g.drawText(t, r, j, false);
        };
        const auto badge = [&](const juce::String& t, juce::Rectangle<int> r) {
            g.setColour(p.secondary);
            g.drawRect(r);
            g.setFont(themeFont(*this, 11.f, juce::Font::bold));
            g.drawText(t, r, juce::Justification::centred, false);
        };

        if (layout == Layout::tab || layout == Layout::tabSide) {
            card(captureR, p.secondary);
            head("CAPTURE", captureR.withTrimmedLeft(14).withHeight(26).translated(0, 6), p.accent);
            small("Dub: track / Guide: SC", captureR.withTrimmedLeft(14).withHeight(18).translated(0, 30), p.muted);
            small("TAKE", {takeX, captureR.getY() + 8, 160, 16}, p.muted);
            small(session ? takeText : "48.3 s / 48 kHz", {takeX, captureR.getY() + 26, 170, 18}, p.text, juce::Justification::centredLeft, true);
            small("STATUS", {statusX, captureR.getY() + 8, 100, 16}, p.muted);
            badge(session ? statusText : "ALIGNED 94 %", {statusX, captureR.getY() + 26, 104, 20});
            card(analysisR, p.accent);
            head("ANALYSIS", analysisR.withTrimmedLeft(14).withHeight(28), p.accent);
            drawLegend(g, p, amber, analysisR);
            drawLane(g, p, beforeR, original, p.accent, true, !session);
            drawLane(g, p, afterR, aligned, amber, false, !session);
            small("BEFORE", beforeR.withTrimmedLeft(6).withHeight(16).translated(0, 14), p.muted);
            small("AFTER", afterR.withTrimmedLeft(6).withHeight(16), p.muted);
            drawWarp(g, p, warpR);
            small(session ? "TIME WARP / guide time to dub time" : "TIME WARP / offset +-1.2 s", warpR.withTrimmedLeft(6).withHeight(16), p.muted);
            if (!session) stats = {{{"Matched", "94 % voiced"}, {"Low confidence", "3 regions, 1.8 s"},
                {"Max shift used", "148 ms"}, {"Latency added", "0 samples"}}};
            if (session && hint.isNotEmpty()) small(hint, analysisR.withTrimmedLeft(14).withTrimmedRight(14).removeFromBottom(20), p.muted);
            for (size_t i = 0; i < stats.size(); ++i) {
                const int y = statsR.getY() + int(i) * 17;
                small(stats[i].first, {statsR.getX(), y, 110, 16}, p.muted);
                small(stats[i].second, {statsR.getX() + 112, y, statsR.getWidth() - 112, 16}, p.text);
            }
            card(controlsR, p.accent);
            head("ALIGNMENT", controlsR.withTrimmedLeft(14).withHeight(28), p.accent);
            drawKnobNames(g, p, knobCount());
            if (layout == Layout::tab) small("Low-confidence regions keep original timing.",
                {controlsR.getX() + 330, controlsR.getBottom() - 34, 360, 22}, p.muted);
            return;
        }

        card(getLocalBounds(), layout == Layout::stackStrip ? p.secondary : p.secondary);
        head(layout == Layout::stackStrip ? "ALIGN" : "ALIGN / input stage", {14, 6, 220, 24}, p.secondary);
        if (layout == Layout::routingStrip)
            small("Before the graph", {14, 28, 120, 16}, p.muted);
        else
            small("Guide = Sidechain", {14, 28, 120, 16}, p.muted);
        badge("ALIGNED 94 %", {14, getHeight() - 34, 104, 20});
        drawLane(g, p, miniR, aligned, amber, false, false);
        for (int i = 0; i < 1; ++i) {
            g.setColour(p.secondary);
            g.setFont(themeFont(*this, 10.f));
        }
        drawKnobNames(g, p, knobCount());
        small("AFTER over guide", miniR.withHeight(14).translated(6, 0), p.muted);
    }

    void resized() override {
        const int W = getWidth(), H = getHeight();
        const auto place = [](juce::Component& c, int x, int y, int w, int h) { c.setBounds(x, y, w, h); };
        const auto hideAll = [&] {
            for (auto* c : std::initializer_list<juce::Component*>{&clear, &import, &rerun, &exportWav, &reset}) c->setVisible(false);
        };
        if (layout == Layout::tab || layout == Layout::tabSide) {
            for (auto* c : std::initializer_list<juce::Component*>{&clear, &import, &rerun, &exportWav, &reset}) c->setVisible(true);
            captureR = {0, 0, W, 56};
            const int cx = 230;
            place(capture, cx, 14, 116, 28);
            place(clear, cx + 124, 14, 84, 28);
            place(import, cx + 216, 14, 96, 28);
            place(ab, cx + 320, 14, 110, 28);
            takeX = W - 230;
            statusX = W - 112;
            const int sideW = layout == Layout::tabSide ? 300 : 0;
            const int controlsH = layout == Layout::tab ? 232 : 0;
            if (layout == Layout::tab) {
                analysisR = {0, 64, W, H - 64 - 8 - controlsH};
                controlsR = {0, H - controlsH, W, controlsH};
            } else {
                analysisR = {0, 64, W - sideW - 8, H - 64};
                controlsR = {W - sideW, 64, sideW, H - 64};
            }
            const int pad = 14, ax = analysisR.getX() + pad, aw = analysisR.getWidth() - 2 * pad;
            const int top = analysisR.getY() + 34, warpH = 64;
            const int lanes = analysisR.getHeight() - 34 - warpH - 18;
            const int laneH = juce::jmax(60, lanes / 2);
            beforeR = {ax, top, aw, laneH};
            afterR = {ax, top + laneH + 6, aw, laneH};
            warpR = {ax, afterR.getBottom() + 8, juce::jmin(aw / 2, 430), warpH};
            statsR = {warpR.getRight() + 24, warpR.getY(), analysisR.getRight() - warpR.getRight() - 40, warpH};
            if (layout == Layout::tab) {
                place(mix, W - 346, controlsR.getY() + 4, 330, 24);
                const int slot = W / 5;
                for (size_t i = 0; i < knobs.size(); ++i)
                    place(knobs[i], int(i) * slot + (slot - 100) / 2, controlsR.getY() + 58, 100, 116);
                place(rerun, 14, controlsR.getBottom() - 38, 100, 28);
                place(exportWav, 122, controlsR.getBottom() - 38, 100, 28);
                place(reset, 230, controlsR.getBottom() - 38, 100, 28);
            } else {
                place(mix, controlsR.getX() + 14, controlsR.getY() + 32, controlsR.getWidth() - 28, 24);
                for (size_t i = 0; i < knobs.size(); ++i) {
                    const int col = int(i % 2), row = int(i / 2);
                    const int x = i == 4 ? controlsR.getX() + (controlsR.getWidth() - 100) / 2 : controlsR.getX() + 30 + col * 130;
                    place(knobs[i], x, controlsR.getY() + 90 + row * 146, 100, 116);
                }
                place(rerun, controlsR.getX() + 14, controlsR.getBottom() - 38, 88, 28);
                place(exportWav, controlsR.getX() + 106, controlsR.getBottom() - 38, 88, 28);
                place(reset, controlsR.getX() + 198, controlsR.getBottom() - 38, 88, 28);
            }
            return;
        }
        hideAll();
        place(capture, 14, 52, 104, 28);
        place(ab, 14, 86, 104, 28);
        const int nk = knobCount();
        const int kw = 104, kx = W - nk * kw - 8;
        const int mx = 138;
        miniR = {mx, 38, kx - mx - 10, H - 38 - 46};
        place(mix, mx, H - 38, kx - mx - 10, 24);
        for (int i = 0; i < nk; ++i) place(knobs[size_t(stripKnobIndex(i))], kx + i * kw, 24, 100, 116);
        for (size_t i = 0; i < knobs.size(); ++i) knobs[i].setVisible(isStripKnob(int(i)));
    }

private:
    int knobCount() const { return layout == Layout::stackStrip ? 3 : layout == Layout::routingStrip ? 2 : 5; }
    int stripKnobIndex(int slot) const { return layout == Layout::stackStrip ? std::array{0, 1, 3}[size_t(slot)] : slot; }
    bool isStripKnob(int i) const {
        for (int s = 0; s < knobCount(); ++s) if (stripKnobIndex(s) == i) return true;
        return false;
    }

    static float envelope(double t, double shift) {
        double v = 0.04;
        unsigned s = 12345;
        const auto rnd = [&] { s = s * 1664525u + 1013904223u; return double(s >> 8) / double(1 << 24); };
        for (int i = 0; i < 24; ++i) {
            const double c = i * 0.04 + rnd() * 0.02 + 0.01, d = 0.005 + rnd() * 0.008, a = 0.3 + rnd() * 0.7;
            const double x = t - shift - c;
            v += a * std::exp(-x * x / (2 * d * d));
        }
        return float(std::min(1.0, v));
    }

    void drawLegend(juce::Graphics& g, const ThemePalette& p, juce::Colour amber, juce::Rectangle<int> area) const {
        int x = area.getX() + 110;
        const int y = area.getY() + 7;
        g.setFont(themeFont(*this, 11.f));
        const auto item = [&](juce::Colour c, const juce::String& t, bool line) {
            g.setColour(c);
            if (line) g.fillRect(x, y + 8, 14, 2); else g.fillRect(x, y + 4, 10, 10);
            g.setColour(p.muted);
            const int w = juce::roundToInt(g.getCurrentFont().getStringWidthFloat(t)) + 4;
            g.drawText(t, x + 18, y, w, 18, juce::Justification::centredLeft, false);
            x += 18 + w + 12;
        };
        item(p.secondary, "Guide", true);
        item(p.accent, "Dub original", false);
        item(amber, "Dub aligned", false);
        if (!session) item(amber, "Low confidence", true);
    }

    void drawKnobNames(juce::Graphics& g, const ThemePalette& p, int) const {
        g.setColour(p.text);
        g.setFont(themeFont(*this, 12.f, juce::Font::bold));
        for (const auto& k : knobs)
            if (k.isVisible()) g.drawText(k.getName(), k.getX() - 6, k.getY() - 20, k.getWidth() + 12, 18,
                                          juce::Justification::centred, false);
    }

    void drawLane(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> r, const std::array<float, 900>& env,
                  juce::Colour fill, bool ruler, bool lowRegions) const {
        g.setColour(p.inset);
        g.fillRect(r);
        const int top = r.getY() + (ruler ? 14 : 0);
        const float mid = float(top) + float(r.getBottom() - top) * .5f, amp = float(r.getBottom() - top) * .5f * .72f;
        if (lowRegions)
            for (const auto& lr : std::array<std::pair<float, float>, 3>{{{.18f, .20f}, {.56f, .585f}, {.81f, .835f}}}) {
                const auto band = juce::Rectangle<float>(float(r.getX()) + lr.first * float(r.getWidth()), float(top),
                                                         (lr.second - lr.first) * float(r.getWidth()), float(r.getBottom() - top));
                g.setColour(juce::Colour(0xffffd166).withAlpha(.14f));
                g.fillRect(band);
                g.setColour(juce::Colour(0xffffd166).withAlpha(.7f));
                g.fillRect(band.withHeight(2.f));
            }
        g.setColour(p.border.withAlpha(.6f));
        g.setFont(themeFont(*this, 10.f));
        for (int i = 0; i <= 12; ++i) {
            const int x = r.getX() + i * r.getWidth() / 12;
            g.drawVerticalLine(x, float(top), float(r.getBottom()));
            if (ruler && i < 12) {
                g.setColour(p.muted);
                const int sec = int(rulerSeconds * i / 12.0);
                g.drawText(juce::String::formatted("%02d:%02d", sec / 60, sec % 60), x + 3, r.getY(), 40, 12, juce::Justification::centredLeft, false);
                g.setColour(p.border.withAlpha(.6f));
            }
        }
        const auto outline = [&](const std::array<float, 900>& e) {
            juce::Path path;
            for (int x = 0; x < r.getWidth(); ++x) {
                const float v = e[size_t(std::min(899, x * 900 / std::max(1, r.getWidth())))];
                if (x == 0) path.startNewSubPath(float(r.getX()), mid - v * amp); else path.lineTo(float(r.getX() + x), mid - v * amp);
            }
            for (int x = r.getWidth() - 1; x >= 0; --x) {
                const float v = e[size_t(std::min(899, x * 900 / std::max(1, r.getWidth())))];
                path.lineTo(float(r.getX() + x), mid + v * amp);
            }
            path.closeSubPath();
            return path;
        };
        g.setColour(fill.withAlpha(.5f));
        g.fillPath(outline(env));
        g.setColour(p.secondary.withAlpha(.85f));
        g.strokePath(outline(guide), juce::PathStrokeType(1.f));
        g.setColour(p.border);
        g.drawRect(r);
    }

    void drawWarp(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> r) const {
        g.setColour(p.inset);
        g.fillRect(r);
        g.setColour(p.border);
        g.drawRect(r);
        g.drawLine(float(r.getX()), float(r.getBottom()), float(r.getRight()), float(r.getY()));
        juce::Path path;
        if (session) {
            if (warp.size() < 2) return;
            const double top = double(warp.size() - 1);
            for (int x = 0; x <= r.getWidth(); ++x) {
                const double pos = double(x) / r.getWidth() * top;
                const size_t k = std::min(size_t(pos), warp.size() - 2);
                const double m = warp[k] + (warp[k + 1] - warp[k]) * (pos - double(k));
                const float y = float(r.getBottom()) - float(juce::jlimit(0.0, 1.0, m / top)) * float(r.getHeight());
                if (x == 0) path.startNewSubPath(float(r.getX()), y); else path.lineTo(float(r.getX() + x), y);
            }
            g.setColour(p.secondary);
            g.strokePath(path, juce::PathStrokeType(1.5f));
            return;
        }
        for (int x = 0; x <= r.getWidth(); ++x) {
            const double t = double(x) / r.getWidth();
            const double off = std::sin(t * 19) * 0.012 + std::sin(t * 5.3) * 0.02;
            const float y = float(r.getBottom()) - float((t + off) * r.getHeight());
            if (x == 0) path.startNewSubPath(float(r.getX()), y); else path.lineTo(float(r.getX() + x), y);
        }
        g.setColour(p.secondary);
        g.strokePath(path, juce::PathStrokeType(1.5f));
    }

    Layout layout;
    heaven::align::Session* session = nullptr;
    juce::String takeText = "no take", statusText = "EMPTY", hint;
    std::array<std::pair<juce::String, juce::String>, 4> stats{{{"Mean shift", "-"}, {"Max shift", "-"}, {"Voiced frames", "-"}, {"Latency added", "0 samples"}}};
    std::vector<float> warp;
    size_t warpHop = 480;
    double rulerSeconds = 48.0;
    juce::TextButton capture, clear, import, ab, rerun, exportWav, reset;
    std::array<juce::Slider, 5> knobs;
    juce::Slider mix;
    MixLook mixLook;
    std::array<float, 900> guide{}, original{}, aligned{};
    juce::Rectangle<int> captureR, analysisR, controlsR, beforeR, afterR, warpR, statsR, miniR;
    int takeX = 0, statusX = 0;
};

} // namespace vocalstack
