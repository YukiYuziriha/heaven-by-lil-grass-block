#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <type_traits>
#include <memory>
#include <vector>
#include <cmath>
#include "VisualTheme.h"
#include "AlignSession.h"
#include "AlignTakeExport.h"
#include "AlignReferenceView.h"

namespace vocalstack {

// Align tab. With a session it shows the real capture/alignment; without one (UI preview tool)
// it shows fake demo data.
class AlignPanel final : public juce::Component, private juce::Timer {
    class TakeDragButton final : public juce::TextButton {
    public:
        std::function<void()> onDrag;
        bool startedDrag() const { return started; }

    private:
        void paintButton(juce::Graphics& g, bool hover, bool down) override {
            const auto p = themePalette(*this);
            const auto area = getLocalBounds();
            const auto fill = isEnabled() ? p.accent.brighter(down ? 0.22f : hover ? 0.11f : 0.0f) : p.inset;
            g.setColour(fill);
            g.fillRect(area);
            g.setColour(isEnabled() ? p.accent : p.border);
            g.drawRect(area);

            const auto font = themeFont(*this, 13.f, juce::Font::bold);
            const int labelWidth = juce::jmin(area.getWidth() - 28,
                juce::GlyphArrangement::getStringWidthInt(font, getButtonText()) + 4);
            const auto content = area.withSizeKeepingCentre(labelWidth + 18, area.getHeight());
            g.setColour(isEnabled() ? fill.contrasting(0.9f) : p.muted);
            for (int row = -1; row <= 1; ++row)
                for (int col = 0; col < 2; ++col)
                    g.fillRect(content.getX() + 4 * col, area.getCentreY() + 4 * row - 1, 2, 2);
            g.setFont(font);
            g.drawFittedText(getButtonText(), content.withTrimmedLeft(18), juce::Justification::centred, 1);
        }

        void mouseDown(const juce::MouseEvent& event) override {
            started = false;
            juce::TextButton::mouseDown(event);
        }

        void mouseDrag(const juce::MouseEvent& event) override {
            if (started || !isEnabled() || !event.mods.isLeftButtonDown()
                || !event.mouseWasDraggedSinceMouseDown() || !onDrag) return;
            started = true;
            setState(buttonNormal);
            onDrag();
        }

        bool started = false;
    };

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
    ~AlignPanel() override {
        stopTimer();
        if (reference) reference->cancelInteraction();
        mix.setLookAndFeel(nullptr);
    }

    void visibilityChanged() override {
        if (reference && !isVisible()) reference->cancelInteraction();
    }
    enum class Layout { tab, tabSide, stackStrip, routingStrip };

    explicit AlignPanel(Layout l, heaven::align::Session* s = nullptr, ReferenceViewCallbacks references = {})
        : layout(l), session(s) {
        setComponentID("alignPanel");
        if (s && references.snapshot && (l == Layout::tab || l == Layout::tabSide)) {
            araActions = references;
            if (araActions.araAvailable) {
                for (auto* button : {&araToggle, &araGuide, &araDub}) {
                    addAndMakeVisible(*button);
                    button->setWantsKeyboardFocus(false);
                    button->setMouseClickGrabsKeyboardFocus(false);
                }
                araToggle.setButtonText("Manual / ARA");
                araToggle.onClick = [this] {
                    if (araActions.araAvailable() || araActions.araMode()) araActions.setAraMode(!araActions.araMode());
                    refresh();
                };
                araGuide.setButtonText("Set selected as reference");
                araDub.setButtonText("Add selected dubs");
                araGuide.onClick = [this] { araStatus.setText(araActions.importAraSelection(true), juce::dontSendNotification); };
                araDub.onClick = [this] { araStatus.setText(araActions.importAraSelection(false), juce::dontSendNotification); };
                addAndMakeVisible(araStatus);
                araStatus.setJustificationType(juce::Justification::centredLeft);
            }
            reference = std::make_unique<AlignReferenceView>(std::move(references));
            addAndMakeVisible(*reference);
        }
        for (auto* b : {&capture, &clear, &import, &ab, &rerun, &exportWav, &reset,
                        static_cast<juce::TextButton*>(&dragWav)}) {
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
        dragWav.setComponentID("alignDragWav");
        dragWav.setButtonText("Drag aligned WAV to DAW");
        dragWav.setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        dragWav.setTooltip("Drag onto a DAW track to make an editable clip. Click to show the WAV file.");
        dragWav.setVisible(false);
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
        mix.setComponentID("alignReferenceMix");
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
            repaint();
        };
        mix.onValueChange = [this] { session->setMix(float(mix.getValue() / 100.0)); };
        mix.setValue(double(session->getMix()) * 100.0, juce::dontSendNotification);
        ab.setToggleState(session->getUseAligned(), juce::dontSendNotification);
        ab.setButtonText("Audition aligned");
        dragWav.onDrag = [this] {
            if (const auto file = exportTake(); file.existsAsFile()) {
                if (!juce::DragAndDropContainer::performExternalDragDropOfFiles({file.getFullPathName()}, false, &dragWav))
                    exportError = "Drag could not start. Click the button to show the WAV.";
            }
        };
        dragWav.onClick = [this] {
            if (!dragWav.startedDrag())
                if (const auto file = exportTake(); file.existsAsFile()) file.revealToUser();
        };
        for (auto* b : {&import, &exportWav}) b->setVisible(false);
        for (auto& k : knobs) k.setVisible(false);
        reset.setButtonText("Reset");
        reset.setTooltip("Back to the Default Tightest Timing preset");
        reset.onClick = [this] { session->setSettings(heaven::align::Settings{}); loadControls(); };
        buildSettingsControls();
        startTimerHz(reference ? 60 : 10);
        refresh();
    }

    // ---- real settings controls (same fields as the original's Time / Pitch / Level / Detection tabs) ----
    using AS = heaven::align::Settings;
    struct KnobCtl { int tab = 0; const char* name = ""; std::function<double(const AS&)> get; std::function<void(AS&, double)> set; juce::Slider s; };
    struct ToggleCtl { int tab = 0; bool AS::* field = nullptr; juce::ToggleButton b; };
    struct RangeCtl { const char* name = ""; heaven::align::PitchRange AS::* field = nullptr; juce::ComboBox box; };

    void buildSettingsControls() {
        const auto keyOff = [](auto& c) { c.setWantsKeyboardFocus(false); c.setMouseClickGrabsKeyboardFocus(false); };
        const auto addKnob = [&](int tab, const char* name, auto field, double lo, double hi, double step, double scale, const char* unit, const char* tip) {
            auto k = std::make_unique<KnobCtl>();
            k->tab = tab;
            k->name = name;
            k->get = [field, scale](const AS& a) { return double(a.*field) * scale; };
            k->set = [field, scale](AS& a, double v) { using T = std::decay_t<decltype(a.*field)>; a.*field = T(v / scale); };
            auto& sl = k->s;
            sl.setName(name);
            sl.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            sl.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 86, 22);
            sl.setRange(lo, hi, step);
            sl.setScrollWheelEnabled(false);
            sl.setTooltip(tip);
            keyOff(sl);
            const juce::String u(unit);
            const int dec = step < 0.5 ? 1 : 0;
            sl.textFromValueFunction = [u, dec](double v) { return juce::String(v, dec) + u; };
            sl.setDoubleClickReturnValue(true, k->get(AS{}));
            auto* raw = k.get();
            sl.onValueChange = [this, raw] {
                if (loading) return;
                auto cfg = session->settings();
                raw->set(cfg, raw->s.getValue());
                session->setSettings(cfg);
                syncPreset();
            };
            addAndMakeVisible(sl);
            sl.updateText();
            ctlKnobs.push_back(std::move(k));
        };
        const auto addToggle = [&](int tab, const char* name, bool AS::* f, const char* tip) {
            auto t = std::make_unique<ToggleCtl>();
            t->tab = tab;
            t->field = f;
            t->b.setButtonText(name);
            t->b.setTooltip(tip);
            keyOff(t->b);
            auto* raw = t.get();
            t->b.onClick = [this, raw] {
                if (loading) return;
                auto cfg = session->settings();
                cfg.*(raw->field) = raw->b.getToggleState();
                session->setSettings(cfg);
                syncPreset();
            };
            addAndMakeVisible(t->b);
            ctlToggles.push_back(std::move(t));
        };
        // Time
        addToggle(0, "Align timing", &AS::timeAlign, "Turn timing alignment on or off");
        addKnob(0, "Tightness", &AS::tightnessAlignment, 0, 100, 1, 1, "", "0 = tightest match to the guide; higher = looser, more natural timing");
        addKnob(0, "Max shift", &AS::maxTimeShiftSeconds, 0.1, 10, 0.1, 1, " s", "Largest distance a word may move");
        addKnob(0, "Transient sens", &AS::sensitivityTransients, 0, 100, 1, 1, "", "Higher finds more attacks (used by Protect transients)");
        addToggle(0, "Gap Absorb", &AS::smartAlign, "Lets gaps absorb timing changes instead of stretching sung words");
        addToggle(0, "Fewer edits", &AS::fewerEdits, "Smoother result with fewer small timing corrections");
        addToggle(0, "Protect transients", &AS::protectTransients, "Keep the start of consonants and attacks un-stretched");
        addToggle(0, "Use pitch cues", &AS::usePitchInAlignment, "Also match the sung pitch when finding the timing");
        // Pitch
        addToggle(1, "Match pitch", &AS::pitchEdit, "Move the dub's notes towards the guide's notes");
        addKnob(1, "Strength", &AS::strengthPitch, 0, 100, 1, 1, " %", "How far the dub moves towards the guide's pitch");
        addKnob(1, "Tightness", &AS::tightnessPitch, 0, 10, 0.1, 1, "", "Higher follows the guide's pitch more quickly");
        addKnob(1, "Variation", &AS::variation, 0, 100, 1, 1, " %", "How much of the guide's vibrato and slides to copy");
        addKnob(1, "Offset", &AS::offsetPitch, -1200, 1200, 1, 1, " ct", "Shift the target pitch (100 cents = 1 semitone)");
        addKnob(1, "Formant shift", &AS::formantShift, -12, 12, 0.1, 1, " st", "Make the voice sound bigger (-) or smaller (+)");
        addToggle(1, "Keep formants", &AS::formantsEditing, "Keep the voice's character when its pitch changes");
        // Level
        addToggle(2, "Match level", &AS::levelEdit, "Make the dub get louder and softer along with the guide");
        addKnob(2, "Strength", &AS::strengthLevel, 0, 100, 1, 1, " %", "How closely the dub's loudness follows the guide");
        addKnob(2, "Smoothing", &AS::tightnessLevel, 0, 100, 1, 1, "", "Higher ignores small loudness changes");
        addKnob(2, "Gain offset", &AS::levelGainOffset, -24, 24, 0.1, 1, " dB", "Extra gain on the result");
        addKnob(2, "Attack", &AS::attackLevel, 1, 200, 1, 1000, " ms", "How fast loudness rises are followed");
        addKnob(2, "Release", &AS::decayLevel, 1, 500, 1, 1000, " ms", "How fast loudness drops are followed");
        addToggle(2, "Keep dub level", &AS::useDubForAverageLevel, "Keep the dub's overall loudness instead of the guide's");
        addToggle(2, "Soft limiter", &AS::softLimiting, "Gently limit peaks above 0.9");
        // Detect
        addKnob(3, "Render quality", &AS::renderQuality, 1, 20, 1, 1, "", "Higher searches more candidates when joining audio");
        for (auto [name, field] : {std::pair<const char*, heaven::align::PitchRange AS::*>{"Dub voice", &AS::dubRange}, {"Guide voice", &AS::guideRange}}) {
            auto rc = std::make_unique<RangeCtl>();
            rc->name = name;
            rc->field = field;
            for (int i = 0; i < 3; ++i) {
                const auto hz = heaven::align::rangeHz(heaven::align::PitchRange(i));
                rc->box.addItem(juce::String(i == 0 ? "Normal voice" : i == 1 ? "High voice" : "Low voice") + "  ("
                    + juce::String(int(hz.first)) + "-" + juce::String(int(hz.second)) + " Hz)", i + 1);
            }
            keyOff(rc->box);
            rc->box.setTooltip("Pitch range used to track this voice");
            auto* raw = rc.get();
            rc->box.onChange = [this, raw] {
                if (loading) return;
                auto cfg = session->settings();
                cfg.*(raw->field) = heaven::align::PitchRange(raw->box.getSelectedId() - 1);
                session->setSettings(cfg);
                syncPreset();
            };
            addAndMakeVisible(rc->box);
            ctlRanges.push_back(std::move(rc));
        }
        // presets + tabs
        presets = heaven::align::factoryPresets();
        for (size_t i = 0; i < presets.size(); ++i)
            presetBox.addItem((juce::String(presets[i].folder).isEmpty() ? juce::String() : juce::String(presets[i].folder) + " / ") + presets[i].name, int(i) + 1);
        presetBox.addItem("Custom", 1000);
        keyOff(presetBox);
        presetBox.setTooltip("Factory presets from the original");
        presetBox.onChange = [this] {
            const int id = presetBox.getSelectedId();
            if (id >= 1 && size_t(id) <= presets.size()) { session->setSettings(presets[size_t(id) - 1].settings); loadControls(); }
        };
        addAndMakeVisible(presetBox);
        const std::array<const char*, 4> tabNames{"Time", "Pitch", "Level", "Detect"};
        for (size_t i = 0; i < tabBtn.size(); ++i) {
            auto& b = tabBtn[i];
            b.setButtonText(tabNames[i]);
            b.setClickingTogglesState(true);
            b.setRadioGroupId(4242);
            keyOff(b);
            b.onClick = [this, i] { for (size_t q = 0; q < tabBtn.size(); ++q) tabBtn[q].setToggleState(q == i, juce::dontSendNotification); settingsTab = int(i); layoutSession(); repaint(); };
            addAndMakeVisible(b);
        }
        tabBtn[0].setToggleState(true, juce::dontSendNotification);
        loadControls();
    }

    void loadControls() {
        const juce::ScopedValueSetter<bool> guard(loading, true);
        const auto cfg = session->settings();
        for (auto& k : ctlKnobs) { k->s.setValue(k->get(cfg), juce::dontSendNotification); k->s.updateText(); }
        for (auto& t : ctlToggles) t->b.setToggleState(cfg.*(t->field), juce::dontSendNotification);
        for (auto& r : ctlRanges) r->box.setSelectedId(int(cfg.*(r->field)) + 1, juce::dontSendNotification);
        lastSettings = cfg;
        syncPreset();
    }

    void syncPreset() {
        const auto cfg = session->settings();
        int id = 1000;
        for (size_t i = 0; i < presets.size(); ++i) if (presets[i].settings == cfg) { id = int(i) + 1; break; }
        presetBox.setSelectedId(id, juce::dontSendNotification);
    }

    bool handleEditorKey(const juce::KeyPress& key) {
        return reference && reference->keyPressed(key);
    }

    void layoutRenderControls() {
        auto body = controlsR.reduced(10, 7);
        auto menu = body.removeFromLeft(216);
        menu.removeFromTop(22);
        presetBox.setBounds(menu.removeFromTop(25));
        menu.removeFromTop(6);
        for (int i = 0; i < 4; ++i)
            tabBtn[size_t(i)].setBounds(menu.getX() + i % 2 * 110, menu.getY() + i / 2 * 29, 106, 25);
        reset.setBounds(menu.getX(), menu.getY() + 60, 106, 24);
        const int knobCountForTab = settingsTab == 0 ? 3 : settingsTab == 3 ? 1 : 5;
        body.setWidth(juce::jmin(body.getWidth(), knobCountForTab * 114 + 228));
        auto options = body.removeFromRight(settingsTab == 3 ? 228 : 190);
        const int step = juce::jmin(114, body.getWidth() / knobCountForTab);
        for (auto& k : ctlKnobs) {
            k->s.setVisible(k->tab == settingsTab);
            if (k->s.isVisible()) k->s.setBounds(body.removeFromLeft(step).withSizeKeepingCentre(90, 100).translated(0, 7));
        }
        for (auto& t : ctlToggles) {
            t->b.setVisible(t->tab == settingsTab);
            if (t->b.isVisible()) t->b.setBounds(options.removeFromTop(27));
        }
        for (auto& range : ctlRanges) {
            range->box.setVisible(settingsTab == 3);
            if (settingsTab == 3) {
                options.removeFromTop(20);
                range->box.setBounds(options.removeFromTop(26));
            }
        }
    }

    void layoutSession() {
        if (!session) return;
        if (reference) { layoutRenderControls(); return; }
        const auto& c = controlsR;
        const int x0 = c.getX() + 14, w = c.getWidth() - 28;
        mix.setBounds(x0, c.getY() + 32, w, 24);
        presetBox.setBounds(x0, c.getY() + 64, w, 24);
        const int tw = w / 4;
        for (size_t i = 0; i < tabBtn.size(); ++i) tabBtn[i].setBounds(x0 + int(i) * tw, c.getY() + 96, tw - 4, 26);
        int row = 0, col = 0;
        const int top = c.getY() + 150;
        for (auto& k : ctlKnobs) {
            const bool on = k->tab == settingsTab;
            k->s.setVisible(on);
            if (!on) continue;
            k->s.setBounds(x0 + col * ((w - 90) / 2), top + row * 124, 90, 100);
            if (++col == 3) { col = 0; ++row; }
        }
        int y = top + (col == 0 ? row : row + 1) * 124;
        for (auto& t : ctlToggles) {
            const bool on = t->tab == settingsTab;
            t->b.setVisible(on);
            if (on) { t->b.setBounds(x0, y, w, 26); y += 28; }
        }
        int ry = c.getY() + 150 + 14;
        for (auto& r : ctlRanges) {
            r->box.setVisible(settingsTab == 3);
            if (settingsTab == 3) { r->box.setBounds(x0, ry + 140, w, 26); ry += 56; }
        }
        for (auto& k : knobs) k.setVisible(false);
        rerun.setBounds(x0, c.getBottom() - 38, 100, 28);
        reset.setBounds(x0 + 108, c.getBottom() - 38, 100, 28);
        exportWav.setVisible(false);
    }

    juce::File exportTake() {
        const auto take = session->readyTake();
        if (!take) return {};
        exportError.clear();
        if (exportedTake.lock() == take && exportedFile.existsAsFile()) return exportedFile;

        const auto folder = juce::File::getSpecialLocation(juce::File::userMusicDirectory)
            .getChildFile("HEAVEN Aligned Takes");
        if (folder.createDirectory().wasOk()) {
            const auto time = juce::Time::getCurrentTime().formatted("%Y-%m-%d %H%M%S");
            const auto file = folder.getChildFile("HEAVEN Aligned " + time + " " + juce::Uuid().toString().substring(0, 8) + ".wav");
            if (writeAlignedWav(*take, file)) {
                exportedTake = take;
                exportedFile = file;
                return file;
            }
        }
        exportError = "Could not write the aligned WAV to your Music folder.";
        return {};
    }

    void refresh() {
        using S = heaven::align::Session;
        if (reference) {
            if (isShowing()) {
                if (araActions.araAvailable) {
                    const bool available = araActions.araAvailable();
                    const bool active = available && araActions.araMode();
                    araToggle.setButtonText(araActions.araMode() ? "Mode: ARA" : "Mode: Manual");
                    araToggle.setEnabled(available || araActions.araMode());
                    araGuide.setEnabled(active);
                    araDub.setEnabled(active);
                    if (!available) araStatus.setText("ARA connection unavailable", juce::dontSendNotification);
                }
                reference->refresh();
                if (!(session->settings() == lastSettings)) loadControls();
            }
            return;
        }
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
        ab.setEnabled(st == S::State::ready && t != nullptr);
        dragWav.setEnabled(st == S::State::ready && t != nullptr);
        if (st != S::State::ready) exportError.clear();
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
        if (!(session->settings() == lastSettings)) loadControls();
        if (ab.getToggleState() != session->getUseAligned())
            ab.setToggleState(session->getUseAligned(), juce::dontSendNotification);
        mix.setValue(double(session->getMix()) * 100.0, juce::dontSendNotification);
        hint = st == S::State::armed ? "Press play: capture starts with the transport." :
               st == S::State::capturing ? "Capturing... stop the transport or press Stop." :
               st == S::State::empty ? "Route the guide to this plugin's sidechain, arm Capture, then play the section." :
               (st == S::State::ready && !session->sidechainWasHeard() && !session->hasReferenceGuide())
                    ? "No guide signal was heard on the sidechain." : "";
        repaint();
    }
    void timerCallback() override {
        if (reference) {
            if (!isShowing()) return;
            if (++clockTicks < 6) { reference->pollTransport(); return; }
            clockTicks = 0;
        }
        refresh();
    }
    int clockTicks = 0;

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
            if (reference) {
                card(controlsR, p.accent);
                head("ALIGN SETTINGS", controlsR.withTrimmedLeft(10).withHeight(28), p.accent);
                drawKnobNames(g, p, knobCount());
                return;
            }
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
            if (session && (hint.isNotEmpty() || exportError.isNotEmpty()))
                small(exportError.isNotEmpty() ? exportError : hint,
                    analysisR.withTrimmedLeft(14).withTrimmedRight(14).removeFromBottom(20), p.muted);
            for (size_t i = 0; i < stats.size(); ++i) {
                const int y = statsR.getY() + int(i) * 17;
                small(stats[i].first, {statsR.getX(), y, 110, 16}, p.muted);
                small(stats[i].second, {statsR.getX() + 112, y, statsR.getWidth() - 112, 16}, p.text);
            }
            card(controlsR, p.accent);
            if (!session || dropPlacement() != 3)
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
        if (reference) {
            for (auto* c : std::initializer_list<juce::Component*>{&capture, &clear, &import, &ab, &rerun,
                                                                 &exportWav, &dragWav, &mix})
                c->setVisible(false);
            auto area = getLocalBounds();
            if (araActions.araAvailable) {
                auto row = area.removeFromTop(32).reduced(3);
                araToggle.setBounds(row.removeFromLeft(112)); row.removeFromLeft(4);
                araGuide.setBounds(row.removeFromLeft(170)); row.removeFromLeft(4);
                araDub.setBounds(row.removeFromLeft(140)); row.removeFromLeft(4);
                araStatus.setBounds(row);
            }
            controlsR = area.removeFromBottom(158);
            reference->setBounds(area.withTrimmedBottom(8));
            layoutSession();
            return;
        }
        const int W = getWidth(), H = getHeight();
        const auto place = [](juce::Component& c, int x, int y, int w, int h) { c.setBounds(x, y, w, h); };
        const auto hideAll = [&] {
            for (auto* c : std::initializer_list<juce::Component*>{&clear, &import, &rerun, &exportWav, &reset}) c->setVisible(false);
        };
        if (layout == Layout::tab || layout == Layout::tabSide) {
            for (auto* c : std::initializer_list<juce::Component*>{&clear, &import, &rerun, &exportWav, &reset}) c->setVisible(true);
            const int placement = dropPlacement();
            const auto bodyTop = session && placement == 0 ? 108 : 64;
            const auto bodyBottom = session && placement == 4 ? H - 46 : H;
            captureR = {0, 0, W, bodyTop - 8};
            const int cx = 230;
            place(capture, cx, 14, 116, 28);
            place(clear, cx + 124, 14, 84, 28);
            place(import, cx + 216, 14, 96, 28);
            place(ab, cx + 320, 14, 110, 28);
            takeX = W - 240;
            statusX = W - 118;
            if (session) {
                import.setVisible(false);
                place(capture, 166, 14, 100, 28);
                place(clear, 274, 14, 64, 28);
                place(ab, 346, 14, 132, 28);
            }
            const int sideW = layout == Layout::tabSide ? 300 : 0;
            const int controlsH = layout == Layout::tab ? 232 : 0;
            if (layout == Layout::tab) {
                analysisR = {0, bodyTop, W, bodyBottom - bodyTop - 8 - controlsH};
                controlsR = {0, bodyBottom - controlsH, W, controlsH};
            } else {
                analysisR = {0, bodyTop, W - sideW - 8, bodyBottom - bodyTop};
                controlsR = {W - sideW, bodyTop, sideW, bodyBottom - bodyTop};
            }
            if (reference) {
                auto timeline = analysisR.removeFromTop(juce::jmax(172, analysisR.getHeight() - 268));
                reference->setBounds(timeline);
                analysisR.removeFromTop(8);
            }
            const int pad = 14, ax = analysisR.getX() + pad, aw = analysisR.getWidth() - 2 * pad;
            const int top = analysisR.getY() + 34, warpH = 64;
            const int actionRow = session && placement == 2 ? 40 : 0;
            const int lanes = analysisR.getHeight() - 34 - warpH - actionRow - 38;
            const int laneH = juce::jmax(reference ? 32 : 60, lanes / 2);
            beforeR = {ax, top, aw, laneH};
            afterR = {ax, top + laneH + 6 + actionRow, aw, laneH};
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
            layoutSession();
            dragWav.setVisible(session != nullptr);
            if (session) {
                switch (placement) {
                    case 1: // Inline with capture
                        place(ab, 306, 14, 124, 28);
                        place(capture, 151, 14, 86, 28);
                        place(clear, 243, 14, 57, 28);
                        place(dragWav, 442, 14, takeX - 454, 28);
                        break;
                    case 2: // Above the aligned waveform
                        place(dragWav, ax, afterR.getY() - 37, aw, 32);
                        break;
                    case 3: // At the top of the controls
                        place(dragWav, controlsR.getX() + pad, controlsR.getY() + 4, controlsR.getWidth() - 2 * pad, 25);
                        break;
                    case 4: // Footer
                        place(dragWav, 0, H - 36, W, 36);
                        break;
                    default:
                        place(dragWav, pad, 56, W - 2 * pad, 32);
                        break;
                }
            }
            return;
        }
        hideAll();
        dragWav.setVisible(false);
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
    int dropPlacement() const {
        // The offscreen preview harness supplies the alternate placements.
        return int(getProperties().getWithDefault("alignPreviewDropPlacement", 0));
    }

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
        for (const auto& k : ctlKnobs)
            if (k->s.isVisible()) g.drawText(k->name, k->s.getX() - 6, k->s.getY() - 18, k->s.getWidth() + 12, 16,
                                             juce::Justification::centred, false);
        g.setFont(themeFont(*this, 11.f));
        for (const auto& r : ctlRanges)
            if (r->box.isVisible()) g.drawText(r->name, r->box.getX(), r->box.getY() - 17, r->box.getWidth(), 16,
                                               juce::Justification::centredLeft, false);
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
    std::unique_ptr<AlignReferenceView> reference;
    ReferenceViewCallbacks araActions;
    juce::TextButton araToggle, araGuide, araDub;
    juce::Label araStatus;
    std::vector<std::unique_ptr<KnobCtl>> ctlKnobs;
    std::vector<std::unique_ptr<ToggleCtl>> ctlToggles;
    std::vector<std::unique_ptr<RangeCtl>> ctlRanges;
    std::vector<heaven::align::Preset> presets;
    juce::ComboBox presetBox;
    std::array<juce::TextButton, 4> tabBtn;
    int settingsTab = 0;
    bool loading = false;
    heaven::align::Settings lastSettings;
    juce::String takeText = "no take", statusText = "EMPTY", hint;
    juce::String exportError;
    std::weak_ptr<const heaven::align::Session::Take> exportedTake;
    juce::File exportedFile;
    std::array<std::pair<juce::String, juce::String>, 4> stats{{{"Mean shift", "-"}, {"Max shift", "-"}, {"Voiced frames", "-"}, {"Latency added", "0 samples"}}};
    std::vector<float> warp;
    size_t warpHop = 480;
    double rulerSeconds = 48.0;
    juce::TextButton capture, clear, import, ab, rerun, exportWav, reset;
    TakeDragButton dragWav;
    std::array<juce::Slider, 5> knobs;
    juce::Slider mix;
    MixLook mixLook;
    std::array<float, 900> guide{}, original{}, aligned{};
    juce::Rectangle<int> captureR, analysisR, controlsR, beforeR, afterR, warpR, statsR, miniR;
    int takeX = 0, statusX = 0;
};

} // namespace vocalstack
