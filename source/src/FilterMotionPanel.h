#pragma once

#include "DoublerPanel.h"
#include "ModulationUI.h"
#include "PluginProcessor.h"
#include <array>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <utility>

namespace vocalstack {

class FilterMotionPanel final : public juce::Component, private juce::Timer {
    static constexpr int inset = 8, rowHeight = 28, sectionGap = 8, graphHeight = 148;
    static constexpr double pulseDurationMs = 240.0;
    static constexpr auto smallCell = fxui::knobCell(fxui::Density::stack, fxui::KnobSize::small);
    static constexpr auto mediumCell = fxui::knobCell(fxui::Density::stack, fxui::KnobSize::medium);

    class Rotary final : public juce::Component {
        class Slider final : public juce::Slider {
        public:
            std::function<void(float)> onEdit;
            void valueChanged() override { if (onEdit) onEdit(float(getValue())); }
            void lookAndFeelChanged() override {
                juce::Slider::lookAndFeelChanged();
                detail::passiveControl(*this);
            }
            void enablementChanged() override {
                juce::Slider::enablementChanged();
                detail::passiveControl(*this);
            }
            void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
                forwardPassiveWheel(*this, e, wheel);
            }
        };
    public:
        Rotary(const char* title, const char* unit, double min, double max, double step, double reset) {
            setInterceptsMouseClicks(false, true);
            caption.setText(title, juce::dontSendNotification);
            caption.setJustificationType(juce::Justification::centred);
            caption.setBorderSize({0, 0, 0, 0});
            caption.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(caption);
            slider.setName(title);
            slider.setTitle(title);
            slider.getProperties().set("vocalstackCellRotary", true);
            slider.setLookAndFeel(&style);
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::TextBoxAbove, false, smallCell.width, 22);
            slider.setScrollWheelEnabled(false);
            slider.setRange(min, max, step);
            slider.setMouseDragSensitivity(480);
            slider.setVelocityModeParameters(0.04, 1, 0.10, true, juce::ModifierKeys::shiftModifier);
            slider.setDoubleClickReturnValue(true, reset);
            slider.setTextValueSuffix(juce::String(" ") + unit);
            addAndMakeVisible(slider);
            detail::passiveControl(*this);
        }
        ~Rotary() override { slider.setLookAndFeel(nullptr); }
        void setNeon(bool neon) {
            modulationui::styleRotary(slider, neon);
            caption.setColour(juce::Label::textColourId, themePalette(*this, neon).text);
            resized();
        }
        void resized() override {
            auto area = getLocalBounds();
            caption.setBounds(area.removeFromBottom(22));
            caption.setFont(typography::fit(themeFont(caption, typography::caption), caption.getText(), caption.getLocalBounds()));
            if (slider.getTextBoxWidth() != area.getWidth())
                slider.setTextBoxStyle(juce::Slider::TextBoxAbove, false, area.getWidth(), 22);
            slider.setBounds(area);
        }
        void refresh(float value) { slider.setValue(value, juce::dontSendNotification); }
        void cancelEntry() { slider.hideTextBox(true); }
    private:
        modulationui::RotaryStyle style;
        juce::Label caption;
    public:
        Slider slider;
    };

    class OnOffSwitch final : public juce::TextButton {
    public:
        static constexpr int indicatorWidth = 48;
        void setPalette(const ThemePalette& next) { palette = next; repaint(); }
    private:
        void paintButton(juce::Graphics& g, bool hover, bool down) override {
            using namespace juce;
            const auto p = palette;
            Graphics::ScopedSaveState save(g);
            if (!isEnabled()) g.setOpacity(.45f);
            auto area = getLocalBounds().reduced(3, 2);
            auto track = area.removeFromRight(indicatorWidth).reduced(0, 2).toFloat();
            auto label = area.withTrimmedRight(4);
            g.setColour(p.text);
            g.setFont(typography::fit(themeFont(*this, typography::caption), getButtonText(), label));
            g.drawText(getButtonText(), label, Justification::centredLeft);

            g.setColour(p.inset);
            g.fillRect(track);
            g.setColour(hover && isEnabled() ? p.secondary : p.border);
            g.drawRect(track.toNearestInt());
            auto off = track.reduced(2.f);
            auto on = off.removeFromRight(off.getWidth() * .5f);
            const bool enabled = getToggleState();
            auto fill = enabled ? p.accent : p.border;
            if (down && isEnabled()) fill = fill.brighter(.16f);
            g.setColour(fill);
            g.fillRect(enabled ? on : off);
            const auto drawState = [&](Rectangle<float> side, const char* text, bool active) {
                const auto bounds = side.toNearestInt();
                g.setColour(active ? fill.contrasting() : p.muted);
                g.setFont(typography::fit(themeFont(*this, typography::caption), text, bounds.reduced(1, 0)));
                g.drawText(text, bounds, Justification::centred);
            };
            drawState(off, "Off", !enabled);
            drawState(on, "On", enabled);
        }
        ThemePalette palette = themePalette(Theme::device);
    };

    class PitchSourceSelector final : public juce::Component {
    public:
        class Segment final : public juce::TextButton {
        public:
            void setPalette(const ThemePalette& next) { palette = next; repaint(); }
        private:
            void paintButton(juce::Graphics& g, bool hover, bool down) override {
                const bool selected = getToggleState();
                const auto area = getLocalBounds();
                const auto fill = down ? palette.accent.brighter(.16f) : palette.accent;
                if (selected || hover) {
                    g.setColour(selected ? fill : palette.border.withAlpha(.5f));
                    g.fillRect(area.reduced(1));
                }
                const auto label = area.reduced(4, 1);
                g.setColour(selected ? fill.contrasting() : palette.text);
                g.setFont(typography::fit(themeFont(*this, typography::caption), getButtonText(), label));
                g.drawText(getButtonText(), label, juce::Justification::centred);
            }
            ThemePalette palette = themePalette(Theme::device);
        };
        PitchSourceSelector() {
            setComponentID("filterMotionPitchSource");
            setName("Pitch source");
            setInterceptsMouseClicks(false, true);
        }
        void setPalette(const ThemePalette& next) {
            palette = next;
            midi.setPalette(next);
            audio.setPalette(next);
            repaint();
        }
        void resized() override {
            auto area = getLocalBounds().reduced(2);
            const int w = int(midi.getProperties()["filterMotionButtonWidth"]);
            const int preferred = w + int(audio.getProperties()["filterMotionButtonWidth"]);
            midi.setBounds(area.removeFromLeft(area.getWidth() * w / juce::jmax(1, preferred)));
            audio.setBounds(area);
        }
        void paint(juce::Graphics& g) override {
            const auto frame = getLocalBounds();
            g.setColour(palette.inset);
            g.fillRect(frame);
            g.setColour(palette.border);
            g.drawRect(frame);
        }
        Segment midi, audio;
    private:
        ThemePalette palette = themePalette(Theme::device);
    };

    template <typename Settings> auto& track(Settings& s) const {
        return eq && s.keytrackPerBand ? s.bandTracks[band] : s.track;
    }
    template <typename Settings> auto& envelope(Settings& s) const {
        return eq && s.envelopePerBand ? s.bandEnvelopes[band] : s.envelope;
    }

public:
    static bool supports(NodeType type) noexcept {
        return type == NodeType::xpFilter || type == NodeType::synthFilter
            || type == NodeType::equalizer || type == NodeType::spatialEq;
    }

    FilterMotionPanel(Processor& processor, size_t fxSlot, NodeType type)
        : owner(processor), slot(fxSlot), eq(type == NodeType::equalizer || type == NodeType::spatialEq),
                  spatial(type == NodeType::spatialEq) {
                setInterceptsMouseClicks(false, true);
        setName("Keytrack / Envelope inspector");
        setComponentID("mainBusFxFilterMotion");
        addSwitch(keytrack, "Keytrack", "Enable pitch tracking for this FX.", [this] {
            edit([this](auto& s) {
                if (eq && s.keytrackPerBand) s.keytrack = !s.keytrack;
                else {
                    s.keytrack = !(s.keytrack && s.track.enabled);
                    if (s.keytrack) s.track.enabled = true;
                }
            });
        });
        addButton(pitchSource.midi, "MIDI", "Track incoming MIDI notes (default source).", [this] {
            cancelEntries(); edit([](auto& s) { s.audioPitch = false; });
        });
        addButton(pitchSource.audio, "Audio Pitch", "Estimate pitch from audio when no MIDI note is held.", [this] {
            cancelEntries(); edit([](auto& s) { s.audioPitch = true; });
        });
        pitchSource.addAndMakeVisible(pitchSource.midi);
        pitchSource.addAndMakeVisible(pitchSource.audio);
        pitchSource.getProperties().set("filterMotionButtonWidth", 4
            + int(pitchSource.midi.getProperties()["filterMotionButtonWidth"])
            + int(pitchSource.audio.getProperties()["filterMotionButtonWidth"]));
        addAndMakeVisible(pitchSource);
        addSwitch(trackOn, "Band Track", "Enable keytracking for the selected EQ band.", [this] {
            edit([this](auto& s) { auto& t = track(s); t.enabled = !t.enabled; });
        });
        addSwitch(envOn, "Envelope", "Enable the envelope for this scope. MIDI notes gate it; Audio Pitch also allows audio to gate it.", [this] {
            edit([this](auto& s) { auto& e = envelope(s); e.enabled = !e.enabled; });
        });
        if (eq) {
            addButton(trackFull, "Full", "Use one tracking setup across the EQ.", [this] {
                cancelEntries(); edit([](auto& s) { s.keytrackPerBand = false; });
            });
            addButton(trackBand, "Per Band", "Use separate tracking settings for each EQ band.", [this] {
                cancelEntries(); edit([](auto& s) { s.keytrackPerBand = true; });
            });
            addButton(envGlobal, "Global", "Use one envelope across the EQ, independent of tracking scope.", [this] {
                cancelEntries(); edit([](auto& s) { s.envelopePerBand = false; });
            });
            addButton(envBand, "Per Band", "Use one envelope per EQ band, independent of tracking scope.", [this] {
                cancelEntries(); edit([](auto& s) { s.envelopePerBand = true; });
            });
        }
        if (eq && !spatial) {
            for (size_t i = 0; i < bands.size(); ++i) {
                const auto n = juce::String(int(i + 1));
                addButton(bands[i], n, "Edit motion settings for EQ band " + n, [this, i] {
                    setSelectedBand(i);
                });
                bands[i].setTitle("Motion band " + n);
                bands[i].setComponentID("filterMotionBand" + n);
            }
        }
        manual.slider.setComponentID("filterMotionManualShift");
        manual.slider.setTooltip("Fixed semitone shift applied independently of Keytrack and Envelope.");
        offset.slider.setComponentID("filterMotionTrackOffset");
        offset.slider.setTooltip("Note Offset transposes the keytracked target in semitones. Manual Shift moves the filter even when Keytrack is off.");
        tracking.slider.setTooltip("Keytracking depth: 0% ignores pitch changes, 100% tracks one-to-one, 200% doubles the interval.");
        amount.slider.setTooltip("Signed semitone shift at the envelope peak. The graph shows the envelope contribution in semitones.");
        hold.slider.setTooltip("Time spent at the envelope peak, between Attack and Decay.");
        for (auto* time : {&attack, &hold, &decay, &release})
            time->slider.setSkewFactorFromMidPoint(100.0);
        for (auto* rotary : {&manual, &offset, &tracking, &amount, &attack, &hold, &decay, &sustain, &release}) {
            const auto tip = rotary->slider.getTooltip();
            rotary->slider.setTooltip((tip.isEmpty() ? juce::String{} : tip + " ") + "Shift-drag for fine adjustment.");
            addAndMakeVisible(*rotary);
        }

        bind(manual, [this](auto& s, float v) { s.offset = v; });
        bind(offset, [this](auto& s, float v) { track(s).offset = v; });
        bind(tracking, [this](auto& s, float v) { track(s).tracking = v; });
        bind(amount, [this](auto& s, float v) { envelope(s).amount = v; });
        bind(attack, [this](auto& s, float v) { envelope(s).attack = v; });
        bind(hold, [this](auto& s, float v) { envelope(s).hold = v; });
        bind(decay, [this](auto& s, float v) { envelope(s).decay = v; });
        bind(sustain, [this](auto& s, float v) { envelope(s).sustain = v; });
        bind(release, [this](auto& s, float v) { envelope(s).release = v; });

        detail::passiveControl(*this);
        sync();
    }

    void setNeon(bool value) {
        neon = value;
        const auto p = themePalette(*this, neon);
        pitchSource.setPalette(p);
        for (auto* button : {&trackFull, &trackBand, &envGlobal, &envBand})
            modulationui::styleButton(*button, p);
        for (auto* button : {&keytrack, &trackOn, &envOn}) button->setPalette(p);
        for (auto& button : bands) modulationui::styleButton(button, p);
        for (auto* rotary : {&manual, &offset, &tracking, &amount, &attack, &hold, &decay, &sustain, &release})
            rotary->setNeon(neon);
        repaint();
    }

    void sync() {
        const auto s = owner.getFilterMotion(slot);
        const auto& t = track(s);
        const auto& e = envelope(s);
        const bool showBands = eq && !spatial && (s.keytrackPerBand || s.envelopePerBand);
        const bool perBandTrack = eq && s.keytrackPerBand;
        setOn(keytrack, s.keytrack && (perBandTrack || t.enabled));
        setOn(pitchSource.midi, !s.audioPitch); setOn(pitchSource.audio, s.audioPitch);
        setOn(trackFull, !s.keytrackPerBand); setOn(trackBand, s.keytrackPerBand);
        setOn(envGlobal, !s.envelopePerBand); setOn(envBand, s.envelopePerBand);
        trackOn.setVisible(eq);
        trackOn.setEnabled(perBandTrack);
        setOn(trackOn, perBandTrack && t.enabled); setOn(envOn, e.enabled);
        for (size_t i = 0; i < bands.size(); ++i) {
            bands[i].setVisible(showBands);
            setOn(bands[i], i == band);
        }
        manual.refresh(s.offset); offset.refresh(t.offset); tracking.refresh(t.tracking);
        amount.refresh(e.amount); attack.refresh(e.attack); hold.refresh(e.hold);
        decay.refresh(e.decay); sustain.refresh(e.sustain); release.refresh(e.release);
        const size_t lane = eq && s.envelopePerBand ? band + 1 : 0;
        const bool enabledChanged = graphSettings.enabled != e.enabled;
        const bool sourceChanged = enabledChanged || lane != envelopeLane;
        const bool updateGraph = sourceChanged || graphSettings.amount != e.amount
            || graphSettings.attack != e.attack || graphSettings.hold != e.hold || graphSettings.decay != e.decay
            || graphSettings.sustain != e.sustain || graphSettings.release != e.release;
        graphSettings = e;
        envelopeLane = lane;
        if (sourceChanged) resetActivity();
        if (enabledChanged) updatePolling();
        refreshEnvelope(isShowing());
        if (updateGraph) repaint(graphBounds);
        if (showBands != bandRowVisible) {
            bandRowVisible = showBands;
            resized();
            if (onPreferredHeightChanged) onPreferredHeightChanged();
        }
    }

    void setSelectedBand(size_t index) {
        if (band == index || index >= bands.size()) return;
        cancelEntries();
        band = index;
        sync();
    }
    int preferredHeightForWidth(int width, int sideX = 0, int keyTop = 0) {
        return layout(width, sideX, keyTop, false);
    }
    void setPageBounds(juce::Rectangle<int> area, int sideX, int keyTop) {
        const bool columnsChanged = sideX != columnX || keyTop != keytrackTop;
        columnX = sideX;
        keytrackTop = keyTop;
        if (getBounds() != area) setBounds(area);
        else if (columnsChanged) resized();
    }
    juce::Rectangle<int> envelopeGraphBounds() const noexcept { return graphBounds; }
    void resized() override { layout(getWidth(), columnX, keytrackTop, true); }
    void paint(juce::Graphics& g) override {
        const auto p = themePalette(*this, neon);
        auto keyRow = keyHeading;
        caption(g, p.secondary, keyRow.removeFromLeft(90), "KEYTRACK");
        caption(g, midiNote < 0 ? p.muted : p.secondary, keyRow,
            midiNote < 0 ? juce::String("No MIDI received") : "MIDI: " + juce::MidiMessage::getMidiNoteName(midiNote, true, true, 4),
            juce::Justification::centredRight);
        caption(g, p.secondary, envHeading, "ENVELOPE");
        if (bandRowVisible) caption(g, p.secondary, bandHeading, "EDIT BAND");
        if (g.clipRegionIntersects(graphBounds)) paintGraph(g, p);
    }

    std::function<void()> onPreferredHeightChanged;

private:
    void visibilityChanged() override { updatePolling(); }
    void parentHierarchyChanged() override { updatePolling(); }
    void updatePolling() {
        // Ancestor visibility can change without notifying this panel. Keep its visible page armed.
        if (isVisible() && getParentComponent() != nullptr) {
            if (!isTimerRunning()) startTimerHz(60);
        } else {
            stopTimer();
            graphScaleUpdatedMs = 0.0;
            resetActivity();
        }
    }
    void timerCallback() override {
        if (isShowing()) refreshEnvelope(true);
        else {
            graphScaleUpdatedMs = 0.0;
            resetActivity();
        }
    }
    void resetActivity() {
        observingEnvelope = false;
        pulseUntilMs = 0.0;
    }
    void refreshEnvelope(bool showing) {
        const auto next = graphSettings.enabled ? owner.getFilterMotionEnvelope(slot, envelopeLane)
                                                : FilterMotionEnvelopeSnapshot{};
        const double now = juce::Time::getMillisecondCounterHiRes();
        if (!showing) resetActivity();
        const bool scaleChanged = updateGraphScale(next, now, showing);
        const auto note = owner.getFilterMotionMidiNote();
        if (note != midiNote) { midiNote = note; repaint(keyHeading); }
        if (showing && observingEnvelope && next.trigger != 0 && next.trigger != snapshot.trigger)
            pulseUntilMs = now + pulseDurationMs;
        observingEnvelope = showing && graphSettings.enabled;
        const bool animate = pulseUntilMs > 0.0;
        if (pulseUntilMs <= now) pulseUntilMs = 0.0;
        if (snapshot != next || animate || scaleChanged) repaint(graphBounds);
        snapshot = next;
    }

    static void setOn(juce::Button& button, bool on) { button.setToggleState(on, juce::dontSendNotification); }
    void addButton(juce::TextButton& button, const juce::String& text, const juce::String& tip, std::function<void()> fn) {
        button.setButtonText(text);
        button.setTooltip(tip);
        button.setToggleable(true);
        float widest = 0.f;
        for (auto theme : {Theme::device, Theme::neon, Theme::spectral, Theme::grass}) {
            const auto font = themeFont(theme, 12.f, theme == Theme::spectral ? juce::Font::plain : juce::Font::bold);
            widest = juce::jmax(widest, juce::GlyphArrangement::getStringWidth(font, text));
        }
        button.getProperties().set("filterMotionButtonWidth", juce::jmax(rowHeight, 16 + int(std::ceil(widest))));
        button.onClick = std::move(fn);
        addAndMakeVisible(button);
    }
    void addSwitch(OnOffSwitch& button, const juce::String& label, const juce::String& tip, std::function<void()> fn) {
        addButton(button, label, tip, std::move(fn));
        auto& props = button.getProperties();
        const int base = props["filterMotionButtonWidth"];
        props.set("filterMotionButtonWidth", base + OnOffSwitch::indicatorWidth);
    }
    template <typename Edit> void edit(Edit change) {
        auto s = owner.getFilterMotion(slot);
        change(s);
        owner.setFilterMotion(slot, s);
        sync();
    }
    template <typename Edit> void bind(Rotary& rotary, Edit change) {
        rotary.slider.onEdit = [this, change](float value) {
            edit([&](auto& s) { change(s, value); });
        };
    }
    void cancelEntries() {
        for (auto* rotary : {&offset, &tracking, &amount, &attack, &hold, &decay, &sustain, &release})
            rotary->cancelEntry();
    }

    int layout(int width, int sideX, int keyTop, bool place) {
        const auto knobCell = spatial ? mediumCell : smallCell;
        const int available = juce::jmax(1, width - 2 * inset);
        int y = inset, controlX = inset;
        int controlWidth = available;
        auto buttonRow = [&](std::initializer_list<juce::Component*> buttons) {
            int x = 0;
            for (auto* button : buttons) {
                const int w = juce::jmin(controlWidth, int(button->getProperties()["filterMotionButtonWidth"]));
                if (x != 0 && x + w > controlWidth) { x = 0; y += rowHeight; }
                if (place) button->setBounds(controlX + x, y, w, rowHeight - fxui::gap);
                x += w + fxui::gap;
            }
            y += rowHeight;
        };
        auto knobs = [&](std::initializer_list<Rotary*> row) {
            int x = 0;
            for (auto* knob : row) {
                const int w = juce::jmin(controlWidth, knobCell.width);
                if (x != 0 && x + w > controlWidth) { x = 0; y += knobCell.height; }
                if (place) knob->setBounds(controlX + x, y, w, knobCell.height);
                x += w + fxui::gap;
            }
            y += knobCell.height;
        };
        auto heading = [&](juce::Rectangle<int>& bounds) {
            if (place) bounds = {controlX, y, controlWidth, 20};
            y += 20;
        };
        if (bandRowVisible) {
            heading(bandHeading);
            buttonRow({&bands[0], &bands[1], &bands[2], &bands[3], &bands[4], &bands[5], &bands[6], &bands[7]});
            y += sectionGap;
        }
        const auto keyControls = [&] {
            heading(keyHeading);
            if (eq) buttonRow({&keytrack, &pitchSource, &trackFull, &trackBand, &trackOn});
            else buttonRow({&keytrack, &pitchSource});
            knobs({&offset, &tracking, &manual});
        };
        const auto envelopeControls = [&] {
            heading(envHeading);
            if (eq) buttonRow({&envOn, &envGlobal, &envBand});
            else buttonRow({&envOn});
            knobs({&amount, &attack, &hold, &decay, &sustain, &release});
        };
        if (spatial) {
            if (sideX > 0) {
                y = keyTop + inset;
                controlWidth = sideX - 2 * inset;
            }
            keyControls();
            const int keyBottom = y;
            if (sideX > 0) {
                y = inset;
                controlX = sideX;
                controlWidth = width - sideX - inset;
            } else {
                y += sectionGap;
            }
            const int height = sideX > 0 ? juce::jlimit(graphHeight, 280, keyTop - rowHeight) : graphHeight;
            if (place) graphBounds = {controlX, y, controlWidth, height};
            y += height + sectionGap;
            envelopeControls();
            return juce::jmax(y, keyBottom) + inset;
        }
        const int envelopeKnobWidth = 6 * knobCell.width + 5 * fxui::gap;
        const bool sideBySide = available >= envelopeKnobWidth + sectionGap + 320;
        const int controlsTop = y;
        if (sideBySide) controlWidth = envelopeKnobWidth;
        keyControls();
        y += sectionGap;
        envelopeControls();
        if (sideBySide) {
            if (place) graphBounds = {inset + controlWidth + sectionGap, controlsTop,
                                      available - controlWidth - sectionGap, y - controlsTop};
        } else {
            y += sectionGap;
            if (place) graphBounds = {inset, y, available, graphHeight};
            y += graphHeight;
        }
        return y + inset;
    }

    void caption(juce::Graphics& g, juce::Colour colour, juce::Rectangle<int> r, const juce::String& text,
                 juce::Justification align = juce::Justification::centredLeft) const {
        if (r.isEmpty()) return;
        g.setColour(colour);
        g.setFont(typography::fit(themeFont(*this, typography::caption), text, r));
        g.drawText(text, r, align, false);
    }
    using Stage = FilterMotionEnvelopeStage;

    static const char* stageName(Stage stage) noexcept {
        switch (stage) {
            case Stage::attack:  return "Attack";
            case Stage::hold:    return "Hold";
            case Stage::decay:   return "Decay";
            case Stage::sustain: return "Sustain";
            case Stage::release: return "Release";
            case Stage::idle:    return "Idle";
        }
        return "Idle";
    }

    static float tickMsFor(float endMs) noexcept {
        const float minimum = juce::jmax(1.f, endMs / 4.f);
        const float decade = std::pow(10.f, std::floor(std::log10(minimum)));
        for (const float step : {1.f, 2.f, 5.f})
            if (step * decade >= minimum) return step * decade;
        return 10.f * decade;
    }

    bool updateGraphScale(const FilterMotionEnvelopeSnapshot& next, double now, bool showing) noexcept {
        const bool live = next.stage != Stage::idle;
        const float decayEnd = graphSettings.attack + graphSettings.hold + graphSettings.decay;
        const float releaseMs = graphSettings.release;
        const float nowMs = live ? juce::jmax(0.f, next.noteElapsedMs) : 0.f;
        const float endMs = !live ? juce::jmax(decayEnd + releaseMs, decayEnd * 1.05f)
            : (next.stage == Stage::release ? juce::jlimit(0.f, nowMs, next.releaseStartMs) + releaseMs : decayEnd);
        const float targetMs = 4.f * tickMsFor(juce::jmax(endMs, nowMs * 1.05f));
        const float targetSt = juce::jmax(1.f, std::abs(graphSettings.amount));
        const float beforeMs = graphViewMs, beforeSt = graphViewSt;
        if (!showing || graphScaleUpdatedMs == 0.0) {
            graphViewMs = targetMs;
            graphViewSt = targetSt;
        } else {
            // Zoom out sooner than we zoom back in, so repeated notes don't make the axes pump.
            const float dt = float(juce::jlimit(0.0, 100.0, now - graphScaleUpdatedMs));
            const auto ease = [dt](float current, float target) {
                if (std::abs(target - current) <= target * .001f) return target;
                const float tau = target > current ? 120.f : 360.f;
                return current + (target - current) * -std::expm1(-dt / tau);
            };
            graphViewMs = ease(graphViewMs, targetMs);
            graphViewSt = ease(graphViewSt, targetSt);
        }
        graphScaleUpdatedMs = showing ? now : 0.0;
        return graphViewMs != beforeMs || graphViewSt != beforeSt;
    }

    void paintGraph(juce::Graphics& g, const ThemePalette& p) const {
        if (graphBounds.getWidth() < 90) return;
        const auto stage = snapshot.stage;
        const bool live = stage != Stage::idle;
        const float attackEnd = graphSettings.attack;
        const float holdEnd = attackEnd + graphSettings.hold;
        const float decayEnd = holdEnd + graphSettings.decay;
        const float sustainLevel = graphSettings.sustain / 100.f;
        const float releaseMs = graphSettings.release;
        const float amountSt = graphSettings.amount;
        const float nowMs = live ? juce::jmax(0.f, snapshot.noteElapsedMs) : 0.f;
        const float noteOffMs = juce::jlimit(0.f, nowMs, snapshot.releaseStartMs);
        const float stageStartMs = stage == Stage::release ? noteOffMs
            : juce::jlimit(0.f, nowMs, nowMs - snapshot.stageElapsedMs);
        const int divisions = graphBounds.getWidth() >= 240 ? 4 : 2;

        g.setColour(p.inset); g.fillRect(graphBounds);
        g.setColour(p.border); g.drawRect(graphBounds);
        auto area = graphBounds.reduced(inset, 4);
        auto status = area.removeFromTop(19);
        const auto pulseCentre = status.removeFromRight(18).getCentre().toFloat();
        const float pulse = float(juce::jlimit(0.0, 1.0,
            (pulseUntilMs - juce::Time::getMillisecondCounterHiRes()) / pulseDurationMs));
        if (pulse > 0.f) {
            g.setColour(p.accent.withAlpha(.24f * pulse));
            g.fillEllipse(pulseCentre.x - 7.f, pulseCentre.y - 7.f, 14.f, 14.f);
            g.setColour(p.accent.withAlpha(pulse));
            g.fillEllipse(pulseCentre.x - 3.5f, pulseCentre.y - 3.5f, 7.f, 7.f);
        }
        if (live) {
            caption(g, p.accent, status, juce::String("Live / ") + stageName(stage));
            caption(g, p.secondary, area.removeFromTop(17), juce::String(nowMs, 1) + " ms  /  "
                    + juce::String(snapshot.level * amountSt, 2) + " st");
        } else {
            caption(g, p.secondary, status, graphSettings.enabled ? "Settings preview / Idle" : "Settings preview / Off");
            caption(g, p.secondary, area.removeFromTop(17), "Sustain: open-ended; dashed: release at sustain onset");
        }
        const auto timeLabels = area.removeFromBottom(19);
        const auto levelLabels = area.removeFromLeft(43);
        area.reduce(5, 9);
        if (area.isEmpty()) return;
        const auto plot = area.toFloat();
        const float zeroY = amountSt < 0.f ? plot.getY() : plot.getBottom();
        const float extremeY = amountSt < 0.f ? plot.getBottom() : plot.getY();
        const auto xAt = [&](float ms) { return plot.getX() + plot.getWidth() * (ms / graphViewMs); };
        const auto yAt = [&](float level) { return zeroY - plot.getHeight() * (level * amountSt / graphViewSt); };
        const auto levelLabel = [&](float y, const juce::String& text) {
            caption(g, p.secondary, {levelLabels.getX(), juce::roundToInt(y) - 8, levelLabels.getWidth(), 16},
                    text, juce::Justification::centredRight);
        };
        levelLabel(extremeY, juce::String(amountSt < 0.f ? -graphViewSt : graphViewSt,
                                          graphViewSt == std::floor(graphViewSt) ? 0 : 1) + " st");
        levelLabel(zeroY, "0 st");
        for (int i = 0; i <= divisions; ++i) {
            const float ms = graphViewMs * float(i) / float(divisions);
            const int x = juce::roundToInt(xAt(ms));
            g.setColour(p.border);
            g.drawVerticalLine(x, plot.getY(), plot.getBottom());
            const bool last = i == divisions;
            const int halfCell = juce::roundToInt(plot.getWidth() / (2.f * float(divisions)));
            const auto label = juce::String(ms, 0) + (last ? " ms" : "");
            if (i == 0)
                caption(g, p.secondary, {x, timeLabels.getY(), halfCell, timeLabels.getHeight()}, label);
            else if (last)
                caption(g, p.secondary, {x - halfCell, timeLabels.getY(), halfCell, timeLabels.getHeight()}, label, juce::Justification::centredRight);
            else
                caption(g, p.secondary, {x - halfCell, timeLabels.getY(), 2 * halfCell, timeLabels.getHeight()}, label, juce::Justification::centred);
        }
        g.setColour(p.border);
        g.drawHorizontalLine(juce::roundToInt(zeroY), plot.getX(), plot.getRight());

        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(plot.expanded(3.f).getSmallestIntegerContainer());
        juce::Path trace;
        trace.startNewSubPath(xAt(0.f), yAt(live ? snapshot.attackStartLevel : 0.f));
        const auto to = [&](float ms, float level) { trace.lineTo(xAt(ms), yAt(level)); };
        if (!live) {
            to(attackEnd, 1.f);
            to(holdEnd, 1.f);
            to(decayEnd, sustainLevel);
            // The two branches share a timebase: sustain can continue, or the gate can close here.
            const float y = yAt(sustainLevel);
            const float right = plot.getRight();
            g.setColour(p.accent.withAlpha(.6f));
            g.drawLine(xAt(decayEnd), y, right, y);
            g.drawLine(right - 5.f, y - 3.f, right, y);
            g.drawLine(right - 5.f, y + 3.f, right, y);
            juce::Path releasePreview, dashed;
            releasePreview.startNewSubPath(xAt(decayEnd), y);
            releasePreview.lineTo(xAt(decayEnd + releaseMs), zeroY);
            constexpr float dashLengths[]{3.f, 3.f};
            juce::PathStrokeType(1.5f).createDashedStroke(dashed, releasePreview, dashLengths, 2);
            g.fillPath(dashed);
        } else {
            // The current stage begins at a measured time; earlier A/H/D boundaries
            // are reconstructed from the settings, not recorded samples.
            switch (stage) {
                case Stage::attack:
                    break;
                case Stage::hold:
                    to(stageStartMs, 1.f);
                    break;
                case Stage::decay:
                    to(juce::jmin(stageStartMs, attackEnd), 1.f);
                    to(stageStartMs, 1.f);
                    break;
                case Stage::sustain:
                    to(juce::jmin(stageStartMs, attackEnd), 1.f);
                    to(juce::jmin(stageStartMs, holdEnd), 1.f);
                    to(stageStartMs, snapshot.level);
                    break;
                case Stage::release:
                    if (attackEnd < noteOffMs) to(attackEnd, 1.f);
                    if (holdEnd < noteOffMs) to(holdEnd, 1.f);
                    if (decayEnd < noteOffMs) to(decayEnd, sustainLevel);
                    to(noteOffMs, snapshot.releaseStartLevel);
                    break;
                case Stage::idle:
                    break;
            }
            to(nowMs, snapshot.level);
            const float startX = juce::jmin(plot.getRight(), xAt(stageStartMs));
            const float nowX = juce::jmin(plot.getRight(), xAt(nowMs));
            g.setColour(p.accent.withAlpha(.10f));
            g.fillRect(startX, plot.getY(), nowX - startX, plot.getHeight());
            g.setColour(p.accent.withAlpha(.45f));
            g.drawVerticalLine(juce::roundToInt(nowX), plot.getY(), plot.getBottom());
        }
        g.setColour(p.accent);
        g.strokePath(trace, juce::PathStrokeType(2.f));
        if (live) {
            if (stage == Stage::release) {
                const float x = xAt(noteOffMs), y = yAt(snapshot.releaseStartLevel);
                g.drawEllipse(x - 2.5f, y - 2.5f, 5.f, 5.f, 1.f);
            }
            const float x = juce::jmin(plot.getRight(), xAt(nowMs));
            const float y = juce::jlimit(plot.getY(), plot.getBottom(), yAt(snapshot.level));
            g.fillEllipse(x - 3.5f, y - 3.5f, 7.f, 7.f);
        }
    }

    Processor& owner;
    const size_t slot;
    const bool eq, spatial;
    int columnX = 0, keytrackTop = 0;
    size_t band = 0;
    bool neon = false, bandRowVisible = false;
    OnOffSwitch keytrack, trackOn, envOn;
    PitchSourceSelector pitchSource;
    juce::TextButton trackFull, trackBand, envGlobal, envBand;
    std::array<juce::TextButton, 8> bands;
    Rotary manual{"Manual Shift", "st", -36, 36, .1, 0}, offset{"Note Offset", "st", -36, 36, .1, 0};
    static constexpr FilterMotionEnvelope defaults{};
    Rotary tracking{"Tracking", "%", 0, 200, 1, 100}, amount{"Amount", "st", -36, 36, .1, defaults.amount};
    Rotary attack{"Attack", "ms", 0, 10000, 1, defaults.attack}, hold{"Hold", "ms", 0, 10000, 1, defaults.hold};
    Rotary decay{"Decay", "ms", 0, 10000, 1, defaults.decay}, sustain{"Sustain", "%", 0, 100, 1, defaults.sustain};
    Rotary release{"Release", "ms", 0, 10000, 1, defaults.release};
    juce::Rectangle<int> bandHeading, keyHeading, envHeading, graphBounds;
    FilterMotionEnvelope graphSettings{};
    FilterMotionEnvelopeSnapshot snapshot{};
    size_t envelopeLane = 0;
    double pulseUntilMs = 0.0, graphScaleUpdatedMs = 0.0;
    float graphViewMs = 4.f, graphViewSt = 1.f;
    bool observingEnvelope = false;
    int midiNote = -1;
};

} // namespace vocalstack
