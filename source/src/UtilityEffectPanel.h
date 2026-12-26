#include "VisualTheme.h"
#pragma once

#include "UtilityFilters.h"
#include "FxVisuals.h"
#include "ParameterKnob.h"
#include "ModulationUI.h"
#include "DoublerPanel.h" // detail::passiveControl
#include <array>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace vocalstack {

struct UtilityPanelTests;
struct UtilityVisualUpdateTests;

// Presentation only: models use effective targets, edits always address host bases.
class UtilityEffectPanel final : public juce::Component, private juce::Timer {
    friend struct UtilityPanelTests;
    friend struct UtilityVisualUpdateTests;
    class EditSlider final : public ModulationSlider {
    public:
        std::function<void()> beginEdit, endEdit;
        Processor* owner = nullptr;
        void mouseDown(const juce::MouseEvent& e) override {
            editing = owner && owner->modulationAssignmentId() == 0 && !e.mods.isPopupMenu();
            if (editing && beginEdit) beginEdit();
            ModulationSlider::mouseDown(e);
        }
        void mouseUp(const juce::MouseEvent& e) override {
            ModulationSlider::mouseUp(e);
            if (editing && endEdit) endEdit();
            editing = false;
        }

        void mouseDoubleClick(const juce::MouseEvent& e) override {
            const bool edit = owner && owner->modulationAssignmentId() == 0 && !e.mods.isPopupMenu();
            if (edit && beginEdit) beginEdit();
            ModulationSlider::mouseDoubleClick(e);
            if (edit && endEdit) endEdit();
        }
    private:
        bool editing = false;
    };
    static bool isAutoLevelDbfs(size_t field) {
        return field == size_t(UtilityParameter::autoLevelTargetDb)
            || field == size_t(UtilityParameter::autoLevelActivityThresholdDb);
    }
    struct Row final : juce::Component {
        Row(UtilityEffectPanel& p, const juce::String& parameterId, const juce::String& name,
            const char* unit, bool discrete, bool mode, size_t field)
            : panel(p), id(parameterId), field(field) {
            setComponentID(id + "Control");
            label.setText(name, juce::dontSendNotification);
            label.setFont(juce::Font(pixelFontOptions(ParameterKnob::controlFontSize)));
                        label.setMinimumHorizontalScale(1.f);
            label.setInterceptsMouseClicks(false, false); addAndMakeVisible(label);
            if (mode) {
                combo.getProperties().set("vocalstackControlFontSize", fxui::controlFontSize);
                combo.setComponentID(id); combo.setName(name);
                if (panel.kind == UtilityKind::xpFilter)
                    for (size_t i = 0; i < xpFilterConfigurations.size(); ++i) combo.addItem(xpFilterConfigurations[i], int(i + 1));
                else {
                    static_assert(synthFilterConfigurations.size() == 13);
                    for (size_t i = 0; i < synthFilterConfigurations.size(); ++i)
                        combo.addItem(synthFilterConfigurations[i], int(i + 1));
                }
                combo.setScrollWheelEnabled(false);
                addAndMakeVisible(combo);
                combo.onChange = [this] { panel.editValue(id, float(combo.getSelectedId() - 1)); };
            } else if (discrete) {
                toggle.setModulationOwner(panel.owner); toggle.setComponentID(id);
                toggle.setName(name); toggle.setTooltip(name);
                toggle.setButtonText(field == size_t(UtilityParameter::stereoSwap) ? "Swap"
                    : field == size_t(UtilityParameter::stereoInvertLeft) ? "Inv L"
                    : field == size_t(UtilityParameter::stereoInvertRight) ? "Inv R" : name);
                toggle.setClickingTogglesState(true);
                toggle.onClick = [this] { panel.editValue(id, toggle.getToggleState() ? 1.f : 0.f); };
                addAndMakeVisible(toggle); label.setVisible(false);
            } else {
                slider.owner = &panel.owner; slider.bindModulation(panel.owner, id);
                slider.setName(name); slider.setLookAndFeel(&style);
                if (field == utilityParameterCount) configureFxMixSlider(slider);
                else slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
                slider.setTextBoxStyle(juce::Slider::TextBoxAbove, false, 76, 21);
                addAndMakeVisible(slider);
                link = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(panel.owner.parameters, id, slider);
                if (auto* parameter = panel.owner.parameters.getParameter(id))
                    slider.setDoubleClickReturnValue(true, parameter->convertFrom0to1(parameter->getDefaultValue()));
                const juce::String suffix = isAutoLevelDbfs(field) ? "dBFS" : unit;
                const bool gain = field == size_t(UtilityParameter::gainDb) && panel.kind == UtilityKind::gain;
                if (gain) slider.setSkewFactorFromMidPoint(-12.0);
                const bool wholeMilliseconds = panel.kind == UtilityKind::autoLevel && suffix == "ms";
                slider.textFromValueFunction = [suffix, gain, wholeMilliseconds](double v) {
                    if (gain && v <= -120) return juce::String::fromUTF8("-\xe2\x88\x9e dB");
                    if (suffix == "Hz" && v >= 1000) return juce::String(v / 1000, 2) + " kHz";
                    return juce::String(v, suffix == "%" || suffix == "Hz" || wholeMilliseconds ? 0 : 2) + (suffix == ":1" ? suffix : " " + suffix);
                };
                slider.valueFromTextFunction = [suffix, gain](const juce::String& text) {
                    if (gain && (text.containsIgnoreCase("inf") || text.contains(juce::String::fromUTF8("\xe2\x88\x9e")))) return -120.0;
                    return text.getDoubleValue() * (suffix == "Hz" && text.containsIgnoreCase("k") ? 1000.0 : 1.0);
                };
                if (field == utilityParameterCount) configureCrossfadeDisplay(slider);
                slider.beginEdit = [this] { panel.begin(id); };
                slider.endEdit = [this] { panel.end(); };
                slider.onValueChange = [this] { panel.changed(); };
                // Numeric entry is a child Label, not a Slider drag.
                slider.addMouseListener(this, true); slider.updateText();
            }
            if (panel.kind == UtilityKind::autoLevel) {
                const auto help = autoLevelControlHelp(field);
                slider.setTooltip(help);
                toggle.setTooltip(help);
                label.setTooltip(help);
                label.setInterceptsMouseClicks(true, false);
            }
            detail::passiveControl(*this);
        }
        ~Row() override { slider.removeMouseListener(this); slider.setLookAndFeel(nullptr); }
        void mouseDown(const juce::MouseEvent& e) override {
            if (e.eventComponent != &slider && slider.isParentOf(e.eventComponent)
                && panel.owner.modulationAssignmentId() == 0 && !e.mods.isPopupMenu()) panel.begin(id);
        }
        void mouseUp(const juce::MouseEvent& e) override {
            if (e.eventComponent != &slider && slider.isParentOf(e.eventComponent)) panel.end();
        }
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
            forwardPassiveWheel(*this, e, wheel);
        }
        void refresh() {
            if (combo.isVisible()) combo.setSelectedId(int(toneui::visualParameter(panel.owner, id)) + 1, juce::dontSendNotification);
            if (toggle.isVisible()) toggle.setToggleState(toneui::visualParameter(panel.owner, id) >= .5f, juce::dontSendNotification);
        }
        void resized() override {
            auto b = getLocalBounds().reduced(2, 1);
            label.setJustificationType(juce::Justification::centred);
            const bool textured = slider.getSliderStyle() == juce::Slider::LinearHorizontal
                && bool(slider.getProperties()["vocalstackTexturedBar"]);
            label.setVisible(!toggle.isVisible() && !textured);
            if (combo.isVisible()) {
                label.setBounds(b.removeFromTop(19));
                combo.setBounds(b.withHeight(24));
            } else {
                if (!textured) {
                    juce::AttributedString caption;
                    caption.append(label.getText(), themeFont(label, ParameterKnob::controlFontSize));
                    juce::TextLayout layout;
                    layout.createLayout(caption, float(juce::jmax(1, b.getWidth() - 10)));
                    label.setBounds(b.removeFromBottom(juce::jmax(30, int(std::ceil(layout.getHeight())) + 2)));
                }
                int valueWidth = 76;
                if (panel.kind == UtilityKind::autoLevel && slider.isVisible() && field < utilityParameterCount) {
                    const auto font = themeFont(slider, fxui::controlFontSize);
                    const auto& d = utilityParameters[field];
                    const auto widthFor = [&](float value) {
                        return juce::GlyphArrangement::getStringWidth(font, slider.textFromValueFunction(value));
                    };
                    valueWidth = int(std::ceil(juce::jmax(widthFor(d.min), widthFor(d.max), widthFor(d.initial)))) + 8;
                }
                slider.setTextBoxStyle(juce::Slider::TextBoxAbove, false, juce::jmin(valueWidth, b.getWidth()), 21);
                slider.setBounds(b);
            }
            toggle.setBounds(getLocalBounds().reduced(0, 2));
        }
        void setNeon(bool neon) {
            const auto c = themePalette(*this, neon);
            label.setColour(juce::Label::textColourId, c.text);
            slider.setColour(juce::Slider::trackColourId, c.accent);
            slider.setColour(juce::Slider::thumbColourId, c.text);
            slider.setColour(juce::Slider::textBoxTextColourId, c.text);
            slider.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
            slider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            combo.setColour(juce::ComboBox::backgroundColourId, c.inset);
            combo.setColour(juce::ComboBox::textColourId, c.text);
            combo.setColour(juce::ComboBox::outlineColourId, c.border);
            combo.setColour(juce::ComboBox::arrowColourId, c.accent);
            toggle.setColour(juce::TextButton::buttonColourId, c.inset);
            toggle.setColour(juce::TextButton::buttonOnColourId, c.accent);
            toggle.setColour(juce::TextButton::textColourOffId, c.text);
            toggle.setColour(juce::TextButton::textColourOnId, c.background);
            if (!getLocalBounds().isEmpty()) resized();
        }
        UtilityEffectPanel& panel;
        juce::String id;
        const size_t field;
        ParameterKnob::Style style;
        juce::Label label;
        EditSlider slider;
        modulationui::Button toggle;
        juce::ComboBox combo;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> link;
    };
    class Visual final : public toneui::FxMonitorView, public juce::SettableTooltipClient {
        friend struct UtilityPanelTests;
        friend class UtilityEffectPanel;
        struct Target {
            juce::RangedAudioParameter* parameter = nullptr;
            size_t index = 0;
            float read(const ModulationSnapshot& snapshot, float fallback) {
                if (!parameter) return fallback;
                if (index >= snapshot.targets.size() || snapshot.targets[index].parameterId != parameter->paramID) {
                    index = 0;
                    while (index < snapshot.targets.size() && snapshot.targets[index].parameterId != parameter->paramID) ++index;
                }
                if (index < snapshot.targets.size() && std::isfinite(snapshot.targets[index].effectiveNormalized))
                    return parameter->convertFrom0to1(std::clamp(snapshot.targets[index].effectiveNormalized, 0.f, 1.f));
                return parameter->convertFrom0to1(parameter->getValue());
            }
        };
    public:
        explicit Visual(UtilityEffectPanel& p) : FxMonitorView(p.owner, p.slot, p.isFilter()), panel(p) {
            setComponentID("utilityVisual");
            setName(panel.kind == UtilityKind::autoLevel ? "Auto Level live monitor" : "Utility response and live pre/post monitor");
            for (size_t i = 0; i < utilityParameterCount; ++i)
                if (utilityParameters[i].kind == panel.kind)
                    targets[i].parameter = monitorOwner.parameters.getParameter(utilityParameterId(monitorSlot, i));
            onTarget.parameter = monitorOwner.parameters.getParameter(fxParameterId(monitorSlot, "On"));
            mixTarget.parameter = monitorOwner.parameters.getParameter(fxParameterId(monitorSlot, "Mix"));
            setTooltip(panel.kind == UtilityKind::gate
                ? "Measured 4-second history: oldest left, newest right. Input (secondary) and final output (text) stereo RMS use fixed -72..0 dBFS; threshold is the muted line. Actual DSP GR (accent) uses the right 0..36 dB scale, increasing downward; values beyond either guide are clipped visually, not in audio. The existing GR meter retains its full 0..96 dB range. No history is synthesized when telemetry is absent."
                : panel.kind == UtilityKind::stereo
                ? "Final output L/R RMS activity, fixed -72..0 dBFS. Correlation is normalized L/R cross-power of this copied audio window: +1 correlated, -1 anti-phase. Silence or one silent channel is undefined, not mono. PRE/POST stereo RMS below is secondary; these meters do not measure stereo width."
                : panel.kind == UtilityKind::autoLevel
                ? "Input and final post-Mix output are measured stereo RMS in dBFS. Correction is the signed controller gain before Mix and Output Trim. The 4-second graph shows measured output/input RMS change including Mix and trim; gaps have no valid ratio. The graph clips at +/-24 dB, not in audio."
                : panel.kind == UtilityKind::gain
                ? "Measured stereo input and final output RMS. Utility Gain spans exact mute to +24 dB; global Output range is unchanged."
                : "Filter: drag horizontally for cutoff and vertically for resonance. In Synth Filter Comb, vertical drag controls signed feedback from -95% to +95%; Resonance and Drive are inactive. The coloured curve is the untracked response; the bright solid curve and diamond show the live Filter Motion response and cutoff. Neither shows per-sample DSP smoothing. PRE/POST FFT is stereo power, Hann-normalized peak dBFS; it is not the response curve. Synth curves are cached, finite-impulse small-signal estimates, not exact nonlinear transfer functions. Comb delay is frozen.");
        }
        ~Visual() override {
            if (curveScheduler) {
                curveScheduler->cancel(curveTicket);
                curveScheduler->cancel(motionTicket);
            }
        }
        bool responseReady() const {
            return panel.kind != UtilityKind::synthFilter
                || (!synthCurve.bins.empty() && synthCurve.request == curveRequest());
        }
        float effectiveMixForDisplay() const noexcept { return ready ? mix : 100.f; }
        bool isComb() const { return synthMode() == combMode; }
        void refresh() {
            const auto next = monitorOwner.getModulationSnapshot();
            if (next.consistent) {
                for (size_t i = 0; i < utilityParameterCount; ++i) {
                    const auto& d = utilityParameters[i];
                    if (d.kind == panel.kind)
                        settings.values[i] = std::clamp(targets[i].read(next, d.initial), d.min, d.max);
                }
                enabled = onTarget.read(next, 1) >= .5f;
                mix = mixTarget.read(next, 100);
                ready = true;
            }
            if (panel.isFilter() && ready) {
                const auto offset = monitorOwner.getFilterMotionOffsets(monitorSlot).front();
                motionOffset = enabled && std::isfinite(offset) ? offset : 0.f;
                if (panel.kind == UtilityKind::synthFilter) {
                    updateSynthCurve();
                    if (const auto hz = motionCutoff(responseSampleRate())) {
                        auto request = curveRequest();
                        request.targets[UtilityParameter::synthCutoff] = *hz;
                        updateCurve(request, motionCurve, motionTicket, motionFailed, nextMotionUpdate, motionRevision);
                    } else if (motionTicket) {
                        curveScheduler->cancel(motionTicket);
                        motionTicket.reset();
                        motionCurve = {};
                        motionFailed = false;
                        nextMotionUpdate = {};
                        ++motionRevision;
                    }
                }
            }
            if (dragging && modeChangedDuringDrag()) finishDrag();
            repaint();
        }
        void paint(juce::Graphics& g) override {
            const auto c = themePalette(*this, neon);
            g.fillAll(c.inset); g.setFont(themeFont(componentTheme(*this, neon), 10.f));
            if (!panel.isFilter()) { paintBackground(g); paintMeters(g, c); return; }
            auto b = getLocalBounds().reduced(7);
            const double rate = responseSampleRate();
            const bool synth = panel.kind == UtilityKind::synthFilter;
            const bool cached = !synth || (!synthCurve.bins.empty() && synthCurve.request.rate == rate);
            const bool updating = synth && (!cached || !(synthCurve.request == curveRequest()));
            const bool approximate = synth || UtilityEffect::response(rate, UtilityKind::xpFilter, 1000, settings).approximate;
            const auto trackedHz = motionCutoff(rate);
            auto motionTargets = settings;
            bool motionCached = false, motionUpdating = false;
            if (trackedHz) {
                motionTargets.values[panel.cutoffField()] = *trackedHz;
                if (synth) {
                    auto request = curveRequest();
                    request.targets[UtilityParameter::synthCutoff] = *trackedHz;
                    motionUpdating = motionCurve.bins.empty() || !(motionCurve.request == request);
                    // A recent cutoff measurement is usable only with the same model and rate.
                    request.targets[UtilityParameter::synthCutoff] = motionCurve.request.targets[UtilityParameter::synthCutoff];
                    motionCached = !motionCurve.bins.empty() && motionCurve.request == request;
                }
            }
            g.setColour(c.text);
            g.drawText(!ready ? "Waiting for coherent targets" : synth && !cached
                ? (curveFailed ? "Curve unavailable / retrying" : "Calculating small-signal curve...")
                : updating ? "Approximate cached curve / updating..." : approximate
                ? "Approximate / frozen small-signal model" : "Exact frozen, settled linear response", b.removeFromTop(15), juce::Justification::centredLeft);
            g.setColour(c.muted);
            g.drawText(!enabled ? "BYPASS | stored wet response (not audible)"
                : trackedHz ? (motionUpdating ? (motionCached ? "Tracked response (updating...)" : "Calculating tracked response...")
                                              : "Bright: tracked | colour: original")
                            : "Effective targets | wet response (before Mix)", b.removeFromTop(15), juce::Justification::centredLeft);
            const bool showMotionResponse = trackedHz && (!synth || motionCached);
            const auto plot = plotBounds();
            for (float hz : {20.f, 100.f, 1000.f, 10000.f, 20000.f}) {
                const float x = plot.getX() + plot.getWidth() * float(std::log(hz / 20) / std::log(1000.0));
                g.setColour(c.border); g.drawVerticalLine(int(x), plot.getY(), plot.getBottom());
                g.setColour(c.muted); g.drawText(hz >= 1000 ? juce::String(int(hz / 1000)) + "k" : juce::String(int(hz)), int(x) - 14, int(plot.getBottom()) + 2, 28, 12, juce::Justification::centred);
            }
            for (int db : {-48, -24, 0, 24}) {
                const float y = responseY(plot, double(db));
                g.setColour(c.border); g.drawHorizontalLine(int(y), plot.getX(), plot.getRight());
                g.setColour(c.muted); g.drawText(juce::String(db), 0, int(y) - 6, 26, 12, juce::Justification::centredRight);
            }
            // Independent axes: wet transfer dB on the left; FFT dBFS on the right.
            if (hasLiveFrame()) {
                juce::Graphics::ScopedSaveState clip(g); g.reduceClipRegion(plot.toNearestInt());
                g.setColour(c.muted.withAlpha(.4f * opacity)); g.strokePath(inputSpectrum().path(plot, rate), juce::PathStrokeType(1));
                g.setColour(c.secondary.withAlpha(.6f * opacity)); g.strokePath(outputSpectrum().path(plot, rate), juce::PathStrokeType(1));
            }
            g.setColour(c.muted);
            for (int db : {0, -48, -96}) {
                const float y = plot.getBottom() - plot.getHeight() * float(db + 96) / 96;
                g.drawText(juce::String(db), int(plot.getRight()) + 2, int(y) - 6, 26, 12, juce::Justification::centredLeft);
            }
            if (ready) {
                // Live FFT repaints must not rebuild an unchanged response path.
                if (pathSettings.values != settings.values || pathRate != rate || pathBounds != plot
                    || pathRevision != curveRevision) {
                    responsePath.clear();
                    if (cached) responsePath = makeResponsePath(plot, rate, settings, synth ? &synthCurve : nullptr);
                    pathSettings = settings; pathRate = rate; pathBounds = plot; pathRevision = curveRevision;
                }
                g.setColour(c.accent.withAlpha(!enabled ? .45f : showMotionResponse ? .65f : 1.f));
                g.strokePath(responsePath, juce::PathStrokeType(1.8f));
                if (showMotionResponse) {
                    if ((!synth && motionPathTargets.values != motionTargets.values) || motionPathRate != rate
                        || motionPathBounds != plot || motionPathRevision != motionRevision) {
                        // For Synth, only a new render (not a new cutoff request) changes the trace.
                        const auto renderedTargets = synth ? motionCurve.request.targets : motionTargets;
                        motionPath = makeResponsePath(plot, rate, renderedTargets, synth ? &motionCurve : nullptr);
                        motionPathTargets = renderedTargets;
                        motionPathBounds = plot;
                        motionPathRate = rate;
                        motionPathRevision = motionRevision;
                    }
                    g.setColour(c.text);
                    g.strokePath(motionPath, juce::PathStrokeType(2.f));
                    const float markerHz = motionPathTargets.values[panel.cutoffField()];
                    const float markerX = plot.getX() + plot.getWidth() * float(std::log(markerHz / 20) / std::log(1000.0));
                    constexpr float radius = 4.f;
                    const float markerY = plot.getBottom() - radius;
                    juce::Path marker;
                    marker.addQuadrilateral(markerX, markerY - radius, markerX + radius, markerY,
                                            markerX, markerY + radius, markerX - radius, markerY);
                    g.fillPath(marker);
                }
                const float cutoff = settings.values[panel.cutoffField()];
                const float x = plot.getX() + plot.getWidth() * float(std::log(cutoff / 20) / std::log(1000.0));
                const auto field = verticalField();
                const auto& range = utilityParameters[field];
                const float position = (settings.values[field] - range.min) / (range.max - range.min);
                const float y = plot.getBottom() - position * plot.getHeight();
                g.setColour(c.accent); g.drawRect(x - 4, y - 4, 8.f, 8.f, 1.5f);
            }
            g.setColour(c.muted);
            g.drawText("L: response dB | R: FFT dBFS | Mix " + juce::String(mix, 0) + "%", 7, getHeight() - 30, getWidth() - 14, 13, juce::Justification::centredLeft);
            const auto dragHint = isComb() ? " | drag cutoff / feedback" : " | drag cutoff / resonance";
            g.drawText(hasLiveFrame() && isStreamStalled() ? "PRE / POST FFT (stalled / fading)"
                : juce::String(hasLiveFrame() ? "PRE dim / POST teal FFT" : "No live FFT") + dragHint,
                7, getHeight() - 16, getWidth() - 14, 13, juce::Justification::centredLeft);
        }
        void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
            forwardPassiveWheel(*this, e, wheel);
        }
        void mouseDown(const juce::MouseEvent& e) override {
            if (!panel.isFilter() || !plotBounds().contains(e.position) || !e.mods.isLeftButtonDown()
                || e.mods.isPopupMenu() || monitorOwner.modulationAssignmentId() != 0) return;
            if (panel.kind == UtilityKind::synthFilter) refresh();
            const auto cutoffId = utilityParameterId(monitorSlot, panel.cutoffField());
            const auto verticalId = utilityParameterId(monitorSlot, verticalField());
            cutoff = monitorOwner.parameters.getParameter(cutoffId);
            vertical = monitorOwner.parameters.getParameter(verticalId);
            if (!cutoff || !vertical) { cutoff = vertical = nullptr; return; }
            dragMode = synthMode();
            dragHostMode = hostSynthMode();
            panel.begin(cutoffId);
            if (panel.onBeginEdit) panel.onBeginEdit(verticalId);
            cutoff->beginChangeGesture(); vertical->beginChangeGesture(); dragging = true;
            mouseDrag(e);
        }
        void mouseDrag(const juce::MouseEvent& e) override {
            if (!dragging) return;
            if (monitorOwner.modulationAssignmentId() != 0 || modeChangedDuringDrag()) { finishDrag(); return; }
            const auto b = plotBounds();
            const double x = juce::jlimit(0., 1., double((e.position.x - b.getX()) / b.getWidth()));
            const float y = juce::jlimit(0.f, 1.f, (b.getBottom() - e.position.y) / b.getHeight());
            const auto& range = utilityParameters[verticalField()];
            cutoff->setValueNotifyingHost(cutoff->convertTo0to1(float(20 * std::pow(1000., x))));
            vertical->setValueNotifyingHost(vertical->convertTo0to1(range.min + y * (range.max - range.min)));
            panel.changed();
        }
        void mouseUp(const juce::MouseEvent&) override { finishDrag(); }
    private:
        static constexpr int combMode = 5; // Vital model index
        int synthMode() const {
            return panel.kind == UtilityKind::synthFilter ? int(settings[UtilityParameter::synthMode]) : -1;
        }
        int hostSynthMode() const {
            const auto* mode = targets[size_t(UtilityParameter::synthMode)].parameter;
            return mode ? int(mode->convertFrom0to1(mode->getValue())) : -1;
        }
        bool modeChangedDuringDrag() const { return dragMode != synthMode() || dragHostMode != hostSynthMode(); }
        size_t verticalField() const {
            return isComb() ? size_t(UtilityParameter::synthFeedback) : panel.resonanceField();
        }
        struct CurveRequest {
            UtilitySettings targets;
            double rate = 48000;
            bool operator==(const CurveRequest& other) const {
                return rate == other.rate && targets.values == other.targets.values;
            }
        };
        struct SynthCurve {
            CurveRequest request;
            std::vector<UtilityResponse> bins;
        };
        // Shared by all Synth visuals (including different editors). Tickets contain only
        // snapshots/results; neither the worker nor its queue can access UI or processors.
        class CurveScheduler final {
            friend struct UtilityPanelTests;
        public:
            struct Ticket {
                CurveRequest pending, active;
                SynthCurve result;
                bool queued = false, running = false, completed = false;
                bool failed = false, cancelled = false;
            };
            static std::shared_ptr<CurveScheduler> shared() {
                // Keep the worker alive across virtualization churn. Visuals also retain
                // ownership so static teardown cannot invalidate a surviving client.
                static auto scheduler = std::make_shared<CurveScheduler>();
                return scheduler;
            }
            using Render = std::function<std::vector<UtilityResponse>(double, const UtilitySettings&)>;
            explicit CurveScheduler(Render renderCurve = [](double rate, const UtilitySettings& targets) {
                return UtilityEffect::synthResponseCurve(rate, targets, 32768);
            }) : render(std::move(renderCurve)), worker([this] { run(); }) {}
            ~CurveScheduler() {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    stopping = true;
                }
                wake.notify_one();
                // Only scheduler shutdown joins, never ordinary component destruction.
                // At most the current fixed-size render must finish; queued work is dropped.
                worker.join();
            }
            bool poll(const std::shared_ptr<Ticket>& ticket, SynthCurve& curve, bool& failed) {
                std::lock_guard<std::mutex> lock(mutex);
                if (!ticket->completed) return false;
                failed = ticket->failed;
                if (!failed) curve = std::move(ticket->result);
                ticket->completed = false;
                return true;
            }
            bool submit(const std::shared_ptr<Ticket>& ticket, const CurveRequest& request) {
                std::lock_guard<std::mutex> lock(mutex);
                if (stopping || ticket->cancelled) return false;
                if ((ticket->running && ticket->active == request)
                    || (ticket->completed && !ticket->failed && ticket->result.request == request)) {
                    // Targets may have returned to the in-flight snapshot.
                    removePending(ticket);
                    return true;
                }
                if (ticket->queued) {
                    // Replace without moving its FIFO position: busy clients cannot jump
                    // the queue or starve other visible nodes/the inspector.
                    ticket->pending = request;
                    return true;
                }
                if (pendingCount == pending.size()) return false; // Polling clients retry.
                ticket->pending = request;
                ticket->queued = true;
                pending[pendingCount++] = ticket;
                wake.notify_one();
                return true;
            }
            void discardPending(const std::shared_ptr<Ticket>& ticket) {
                std::lock_guard<std::mutex> lock(mutex);
                removePending(ticket);
            }
            void cancel(const std::shared_ptr<Ticket>& ticket) {
                if (!ticket) return;
                std::lock_guard<std::mutex> lock(mutex);
                ticket->cancelled = true;
                removePending(ticket);
            }
        private:
            // All ticket/queue state is guarded by mutex, held only for bookkeeping,
            // never during rendering or waiting for a render to complete.
            void removePending(const std::shared_ptr<Ticket>& ticket) {
                for (size_t i = 0; i < pendingCount; ++i) {
                    if (pending[i] != ticket) continue;
                    for (size_t j = i + 1; j < pendingCount; ++j)
                        pending[j - 1] = std::move(pending[j]);
                    pending[--pendingCount].reset();
                    ticket->queued = false;
                    break;
                }
            }
            void run() {
                for (;;) {
                    std::shared_ptr<Ticket> ticket;
                    CurveRequest request;
                    {
                        std::unique_lock<std::mutex> lock(mutex);
                        wake.wait(lock, [this] { return stopping || pendingCount != 0; });
                        if (stopping) return;
                        ticket = pending[0];
                        request = ticket->pending;
                        removePending(ticket);
                        ticket->active = request;
                        ticket->running = true;
                    }
                    SynthCurve result;
                    bool failed = false;
                    try {
                        result = {request, render(request.rate, request.targets)};
                    } catch (...) { failed = true; }
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        ticket->running = false;
                        if (!stopping && !ticket->cancelled) {
                            ticket->result = std::move(result);
                            ticket->failed = failed;
                            ticket->completed = true;
                        }
                    }
                }
            }
            std::mutex mutex;
            std::condition_variable wake;
            // One active render plus at most one pending snapshot per client, capped
            // globally at the 16 visible routing nodes + inspector. No overflow queue.
            std::array<std::shared_ptr<Ticket>, 17> pending{};
            size_t pendingCount = 0;
            bool stopping = false;
            const Render render;
            std::thread worker;
        };
        double responseSampleRate() const {
            const double rate = hasLiveFrame() ? frame.sampleRate : monitorOwner.getSampleRate();
            // Match UtilityEffect's supported-rate fallback so cached bin spacing is correct.
            return std::isfinite(rate) && rate >= 8000 && rate <= 384000 ? rate : 48000;
        }
        CurveRequest curveRequest() const {
            CurveRequest request;
            request.rate = responseSampleRate();
            // Only curve inputs invalidate the cache: Mix, bypass and other utilities do not.
            request.targets[UtilityParameter::synthMode] = float(synthMode());
            request.targets[UtilityParameter::synthCutoff] = settings[UtilityParameter::synthCutoff];
            request.targets[UtilityParameter::synthFeedback] = settings[UtilityParameter::synthFeedback];
            if (!isComb()) {
                request.targets[UtilityParameter::synthResonance] = settings[UtilityParameter::synthResonance];
                request.targets[UtilityParameter::synthDrive] = settings[UtilityParameter::synthDrive];
            }
            return request;
        }
        void updateSynthCurve() {
            updateCurve(curveRequest(), synthCurve, curveTicket, curveFailed, nextCurveUpdate, curveRevision);
        }
        void updateCurve(const CurveRequest& request, SynthCurve& curve, std::shared_ptr<CurveScheduler::Ticket>& ticket,
                         bool& failed, std::chrono::steady_clock::time_point& retry, size_t& revision) {
            // Never replace a current cache with an older in-flight completion (A/B/A).
            if (ticket) {
                SynthCurve completed;
                if (curveScheduler->poll(ticket, completed, failed) && !failed
                    && (completed.request == request || curve.bins.empty() || !(curve.request == request))) {
                    curve = std::move(completed);
                    ++revision;
                }
            }
            if (!curve.bins.empty() && curve.request == request) {
                if (ticket) curveScheduler->discardPending(ticket);
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            // Coalesce every UI tick, not every 100 ms. A queued ticket keeps its
            // FIFO position and an active render is never cancelled by new targets.
            // Only failures back off; ordinary edits must not reset a debounce clock.
            if (failed && now < retry) return;
            if (failed) retry = now + std::chrono::milliseconds(250);
            try {
                if (!curveScheduler) curveScheduler = CurveScheduler::shared();
                if (!ticket) ticket = std::make_shared<CurveScheduler::Ticket>();
                curveScheduler->submit(ticket, request);
            } catch (...) { failed = true; }
        }
        std::optional<float> motionCutoff(double rate) const {
            if (motionOffset == 0.f) return std::nullopt;
            const auto field = panel.cutoffField();
            const auto& limit = utilityParameters[field];
            const auto base = double(settings.values[field]);
            // Both response models sanitize the utility parameter first, then apply the cutoff ceiling.
            const auto upper = std::min(double(limit.max), rate * .45);
            const auto shifted = float(std::clamp(base * std::exp2(double(motionOffset) / 12.), double(limit.min), upper));
            if (shifted == float(std::min(base, upper))) return std::nullopt;
            return shifted;
        }
        juce::Path makeResponsePath(juce::Rectangle<float> plot, double rate, const UtilitySettings& targets,
                                    const SynthCurve* synth) const {
            juce::Path path;
            const int steps = juce::jlimit(64, 1600, int(plot.getWidth()) * 3);
            for (int i = 0; i <= steps; ++i) {
                const double hz = 20 * std::pow(1000., double(i) / steps);
                if (hz >= rate * .5) break;
                const double magnitude = synth ? synthMagnitude(hz, *synth)
                    : UtilityEffect::response(rate, UtilityKind::xpFilter, hz, targets).magnitude;
                const double db = 20 * std::log10(std::max(1.e-12, magnitude));
                const float x = plot.getX() + plot.getWidth() * float(i) / float(steps), y = responseY(plot, db);
                if (i == 0) path.startNewSubPath(x, y); else path.lineTo(x, y);
            }
            return path;
        }
        static double synthMagnitude(double hz, const SynthCurve& curve) {
            const auto& bins = curve.bins;
            const double bin = std::clamp(hz / curve.request.rate * double((bins.size() - 1) * 2),
                                          0., double(bins.size() - 1));
            const auto lo = static_cast<size_t>(bin), hi = std::min(lo + 1, bins.size() - 1);
            return bins[lo].magnitude + (bin - double(lo)) * (bins[hi].magnitude - bins[lo].magnitude);
        }
        juce::Rectangle<float> plotBounds() const {
            return {29.f, 43.f, float(juce::jmax(1, getWidth() - 61)), float(juce::jmax(1, getHeight() - 95))};
        }
        static float responseY(juce::Rectangle<float> b, double db) {
            return b.getBottom() - b.getHeight() * float((std::clamp(db, -48., 24.) + 48) / 72);
        }
        void finishDrag() {
            if (!dragging) return;
            cutoff->endChangeGesture(); vertical->endChangeGesture(); dragging = false;
            cutoff = vertical = nullptr; panel.end();
        }
        void paintGateHistory(juce::Graphics& g, juce::Rectangle<int> bounds, const ThemePalette& c) {
            const auto* history = utility_visual_detail::history(frame);
            g.setColour(c.muted);
            g.drawText("4 s | IN / OUT RMS dBFS | threshold | GR dB", bounds.removeFromTop(16), juce::Justification::centredLeft);
            auto axis = bounds.removeFromBottom(14);
            g.drawText("-4 s", axis, juce::Justification::centredLeft);
            g.drawText("NOW", axis, juce::Justification::centredRight);
            const auto plot = bounds.withTrimmedLeft(27).withTrimmedRight(28).toFloat();
            const auto levelY = [&](float db) { return plot.getBottom() - plot.getHeight() * std::clamp((db + 72.f) / 72.f, 0.f, 1.f); };
            const auto grY = [&](float db) { return plot.getY() + plot.getHeight() * std::clamp(db / 36.f, 0.f, 1.f); };
            for (int db : {0, -24, -48, -72}) {
                const float y = levelY(float(db));
                g.setColour(c.border.withAlpha(.5f)); g.drawHorizontalLine(int(y), plot.getX(), plot.getRight());
                g.setColour(c.muted); g.drawText(juce::String(db), int(plot.getX()) - 27, int(y) - 6, 24, 12, juce::Justification::centredRight);
            }
            for (int db : {0, 18, 36}) {
                g.setColour(c.accent); g.drawText(juce::String(db), int(plot.getRight()) + 3, int(grY(float(db))) - 6, 25, 12, juce::Justification::centredLeft);
            }
            if (!hasLiveFrame() || !history || history->used == 0) {
                g.setColour(c.muted); g.drawText("Waiting for measured history", plot.toNearestInt(), juce::Justification::centred);
                return;
            }
            const juce::Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(plot.toNearestInt());
            std::array<juce::Path, 4> traces;
            const size_t used = std::min(history->used, history->capacity);
            for (size_t i = history->capacity - used; i < history->capacity; ++i) {
                const auto& bin = history->bins[i];
                const float x = plot.getRight() - float(history->capacity - 1 - i) * float(history->binSeconds / 4.) * plot.getWidth();
                const std::array<float, 4> ys{{levelY(bin.inputDb), levelY(bin.outputDb), levelY(bin.thresholdDb), grY(bin.gainReductionDb)}};
                for (size_t trace = 0; trace < traces.size(); ++trace) {
                    if (i == history->capacity - used) traces[trace].startNewSubPath(x, ys[trace]);
                    else traces[trace].lineTo(x, ys[trace]);
                }
            }
            const std::array<juce::Colour, 4> colours{{c.secondary, c.text, c.muted, c.accent}};
            for (size_t i = 0; i < traces.size(); ++i) {
                // Same fine connected-path compositor primitives as ReactiveMaterial;
                // no enlarged decorative raster, interpolation or synthetic audio.
                g.setColour(colours[i].withAlpha(opacity * (i == 2 ? .55f : .9f)));
                g.strokePath(traces[i], juce::PathStrokeType(1.f));
            }
        }
        void paintStereo(juce::Graphics& g, juce::Rectangle<int>& b, const ThemePalette& c) {
            const auto activity = UtilityStereoActivity::measure(frame.output);
            g.setColour(c.text); g.drawText("OUTPUT L / R ACTIVITY", b.removeFromTop(16), juce::Justification::centredLeft);
            for (size_t channel = 0; channel < 2; ++channel) {
                auto row = b.removeFromTop(19);
                g.setColour(c.muted); g.drawText(channel == 0 ? "L" : "R", row.removeFromLeft(18), juce::Justification::centredLeft);
                const float db = juce::Decibels::gainToDecibels(activity.rms[channel], -72.f);
                g.drawText(hasLiveFrame() ? juce::String(db, 1) + " dBFS" : "--", row.removeFromRight(76), juce::Justification::centredRight);
                auto bar = row.toFloat().reduced(2, 6);
                g.setColour(c.border); g.fillRect(bar);
                g.setColour((channel == 0 ? c.secondary : c.accent).withAlpha(opacity));
                if (hasLiveFrame()) g.fillRect(bar.withWidth(bar.getWidth() * std::clamp((db + 72) / 72, 0.f, 1.f)));
            }
            g.setColour(c.text);
            g.drawText(hasLiveFrame() && activity.correlationValid ? "L/R correlation " + juce::String(activity.correlation, 2) : "L/R correlation -- (silent channel / no data)", b.removeFromTop(17), juce::Justification::centredLeft);
            auto scale = b.removeFromTop(7).toFloat().reduced(4, 0);
            g.setColour(c.border); g.fillRect(scale.withHeight(1));
            if (hasLiveFrame() && activity.correlationValid) {
                const float x = scale.getX() + (activity.correlation + 1) * .5f * scale.getWidth();
                g.setColour(c.accent); g.fillRect(x - 1, scale.getY(), 2.f, 6.f);
            }
            g.setColour(c.muted); auto labels = b.removeFromTop(14);
            g.drawText("-1 anti-phase", labels, juce::Justification::centredLeft);
            g.drawText("+1 mono", labels, juce::Justification::centredRight);
        }
        static const char* autoLevelStatusText(AutoLevelStatus status) {
            switch (status) {
                case AutoLevelStatus::waiting: return "Waiting for active audio";
                case AutoLevelStatus::tracking: return "Tracking";
                case AutoLevelStatus::withinTarget: return "Within target";
                case AutoLevelStatus::holding: return "Holding";
                case AutoLevelStatus::silence: return "Silence";
                case AutoLevelStatus::limited: return "Limited";
            }
            return "Status unavailable";
        }
        static void drawMonitorText(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area,
                                    juce::Justification align = juce::Justification::centredLeft) {
            const auto font = g.getCurrentFont();
            g.setFont(typography::fit(font, text, area));
            g.drawText(text, area, align);
            g.setFont(font);
        }
        void paintAutoLevelStatus(juce::Graphics& g, juce::Rectangle<int>& b, const ThemePalette& c, bool live) const {
            const auto* snapshot = live && frame.autoLevel ? &*frame.autoLevel : nullptr;
            const bool bypassed = ready && !enabled;
            g.setColour(snapshot && !bypassed ? c.accent : c.muted);
            drawMonitorText(g, bypassed ? "Status: Bypassed" : snapshot ? juce::String("Status: ") + autoLevelStatusText(snapshot->status)
                : live ? "Status unavailable" : "No live monitor data", b.removeFromTop(19));
            juce::String value = "--";
            if (snapshot && !bypassed && std::isfinite(snapshot->correctionDb)) {
                const auto db = std::abs(snapshot->correctionDb) < .05f ? 0.f : snapshot->correctionDb;
                value = (db > 0.f ? "+" : "") + juce::String(db, 1) + " dB";
            }
            g.setColour(c.text);
            auto row = b.removeFromTop(18);
            const int valueWidth = int(std::ceil(juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), value))) + 6;
            drawMonitorText(g, value, row.removeFromRight(juce::jmin(valueWidth, row.getWidth() / 2)), juce::Justification::centredRight);
            drawMonitorText(g, "Correction (wet)", row);
        }
        void paintAutoLevelHistory(juce::Graphics& g, juce::Rectangle<int> b, const ThemePalette& c, bool live) const {
            g.setColour(c.muted);
            drawMonitorText(g, "4 s | Measured post-Mix gain (dB)", b.removeFromTop(16));
            const auto font = g.getCurrentFont();
            const int axisWidth = int(std::ceil(juce::jmax(juce::GlyphArrangement::getStringWidth(font, "+24"),
                                                          juce::GlyphArrangement::getStringWidth(font, "-24"))));
            const int axisHeight = int(std::ceil(font.getHeight()));
            const auto plot = b.withTrimmedLeft(axisWidth + 4).withTrimmedRight(2).reduced(0, axisHeight / 2).toFloat();
            const auto yFor = [&](float db) { return plot.getCentreY() - std::clamp(db / 24.f, -1.f, 1.f) * plot.getHeight() * .5f; };
            for (int db : {24, 0, -24}) {
                const auto y = int(yFor(float(db)));
                g.setColour(c.border.withAlpha(db == 0 ? 1.f : .5f));
                g.drawHorizontalLine(y, plot.getX(), plot.getRight());
                g.setColour(c.muted);
                g.drawText(db > 0 ? "+24" : juce::String(db), b.getX(), y - axisHeight / 2, axisWidth, axisHeight,
                           juce::Justification::centredRight);
            }
            const auto& history = frame.utilityHistory;
            const auto used = std::min(history.used, history.capacity);
            juce::Path trace;
            bool connected = false, any = false;
            g.setColour(c.accent);
            if (live) for (size_t i = history.capacity - used; i < history.capacity; ++i) {
                const auto& bin = history.bins[i];
                if (!bin.appliedGainValid || !std::isfinite(bin.appliedGainDb)) { connected = false; continue; }
                const float age = float((history.capacity - 1 - i) * history.binSeconds / 4.);
                const float x = plot.getRight() - age * plot.getWidth();
                const float y = yFor(bin.appliedGainDb);
                if (connected) trace.lineTo(x, y);
                else { trace.startNewSubPath(x, y); g.fillEllipse(x - 1, y - 1, 2, 2); }
                connected = any = true;
            }
            g.strokePath(trace, juce::PathStrokeType(1.25f));
            if (!any) {
                g.setColour(c.muted);
                drawMonitorText(g, "No measured gain yet", plot.toNearestInt(), juce::Justification::centred);
            }
        }
        void paintMeters(juce::Graphics& g, const ThemePalette& c) {
            auto b = getLocalBounds().reduced(8);
            const bool autoLevel = panel.kind == UtilityKind::autoLevel;
            const bool live = hasLiveFrame() && (!autoLevel || (!isStreamStalled() && frame.nodeKind == int(NodeType::autoLevel)));
            if (panel.kind == UtilityKind::stereo) paintStereo(g, b, c);
            if (autoLevel) {
                g.setFont(themeFont(componentTheme(*this, neon), 11.f));
                paintAutoLevelStatus(g, b, c, live);
            }
            g.setColour(c.text);
            g.drawText(autoLevel ? "STEREO RMS | dBFS" : live ? "STEREO RMS | pre / post" : "No live pre / post monitor", b.removeFromTop(18), juce::Justification::centredLeft);
            for (int post = 0; post < 2; ++post) {
                double power = 0;
                if (live) for (const auto& channel : post ? frame.output : frame.input)
                    for (float v : channel) power += double(v) * v;
                const double rms = std::sqrt(power / double(2 * FxMonitorFrame::sampleCount));
                const float db = float(20 * std::log10(std::max(1.e-12, rms)));
                auto row = b.removeFromTop(22);
                g.setColour(c.muted);
                const juce::String value = rms > 0 ? juce::String(db, 1) + " dBFS" : "-inf dBFS";
                if (autoLevel) {
                    const auto font = g.getCurrentFont();
                    const int labelWidth = int(std::ceil(juce::GlyphArrangement::getStringWidth(font, "OUTPUT"))) + 4;
                    const int valueWidth = int(std::ceil(juce::GlyphArrangement::getStringWidth(font, "-240.0 dBFS"))) + 4;
                    const int laneLimit = row.getWidth() / 3;
                    drawMonitorText(g, post ? "OUTPUT" : "INPUT", row.removeFromLeft(juce::jmin(labelWidth, laneLimit)));
                    drawMonitorText(g, live ? value : "--", row.removeFromRight(juce::jmin(valueWidth, laneLimit)), juce::Justification::centredRight);
                } else {
                    g.drawText(post ? "POST" : "PRE", row.removeFromLeft(34), juce::Justification::centredLeft);
                    g.drawText(value, row.removeFromRight(78), juce::Justification::centredRight);
                }
                auto bar = row.toFloat().reduced(3, 7);
                g.setColour(c.border); g.fillRect(bar);
                g.setColour((post ? c.accent : c.secondary).withAlpha(opacity));
                g.fillRect(bar.withWidth(bar.getWidth() * juce::jlimit(0.f, 1.f, (db + 72) / 72)));
            }
            if (panel.kind == UtilityKind::gate) {
                const float reduction = hasLiveFrame() ? std::max(0.f, monitorOwner.getCreativeGainReduction(monitorSlot)) : 0.f;
                g.setColour(c.accent); g.drawText("Actual gate GR: " + juce::String(reduction, 1) + " dB", b.removeFromTop(20), juce::Justification::centredLeft);
                auto bar = b.removeFromTop(5).toFloat(); g.setColour(c.border); g.fillRect(bar);
                g.setColour(c.accent); g.fillRect(bar.withWidth(bar.getWidth() * juce::jlimit(0.f, 1.f, reduction / 96)));
                b.removeFromTop(5); paintGateHistory(g, b, c);
            } else if (autoLevel) {
                b.removeFromTop(5); paintAutoLevelHistory(g, b, c, live);
            }
        }
        UtilityEffectPanel& panel;
        UtilitySettings settings;
        std::array<Target, utilityParameterCount> targets;
        Target onTarget, mixTarget;
        SynthCurve synthCurve;
        juce::Path responsePath;
        UtilitySettings pathSettings;
        juce::Rectangle<float> pathBounds;
        double pathRate = 0;
        size_t curveRevision = 0, pathRevision = 0;
        bool curveFailed = false;
        std::chrono::steady_clock::time_point nextCurveUpdate{};
        std::shared_ptr<CurveScheduler> curveScheduler;
        std::shared_ptr<CurveScheduler::Ticket> curveTicket, motionTicket;
        SynthCurve motionCurve;
        juce::Path motionPath;
        UtilitySettings motionPathTargets;
        juce::Rectangle<float> motionPathBounds;
        double motionPathRate = 0;
        size_t motionRevision = 0, motionPathRevision = 0;
        bool motionFailed = false;
        std::chrono::steady_clock::time_point nextMotionUpdate{};
        float motionOffset = 0;
        bool enabled = true, ready = false, dragging = false;
        float mix = 100;
        int dragMode = -1, dragHostMode = -1;
        juce::RangedAudioParameter* cutoff = nullptr;
        juce::RangedAudioParameter* vertical = nullptr;
    };
public:
    UtilityEffectPanel(Processor& processor, size_t fxSlot, UtilityKind effectKind)
        : owner(processor), slot(fxSlot), kind(effectKind), visual(*this) {
        setName(effectName(kind) + " inspector");
        content.addAndMakeVisible(visual);
        overview.setText(description(kind), juce::dontSendNotification);
        overview.setFont(juce::Font(pixelFontOptions(11.5f))); overview.setJustificationType(juce::Justification::topLeft);
        overview.setInterceptsMouseClicks(false, false); content.addAndMakeVisible(overview);
        addRow(fxParameterId(slot, "Mix"), "Mix", "%", false, false, utilityParameterCount);
        mixRow = rows.back().get();
        if (kind == UtilityKind::gain) {
            const juce::String help = "Legacy dry/wet blend retained from this state or automation. 100% Wet is normal Gain operation. No recalled value is reset.";
            mixRow->slider.setTooltip(help);
        }
        if (kind == UtilityKind::stereo) {
            monoAudition.setButtonText("Mono Audition"); monoAudition.setName("Mono Audition");
            monoAudition.setComponentID("utilityMonoAudition");
            monoAudition.setModulationOwner(owner); monoAudition.setClickingTogglesState(true);
            monoAudition.setEnabled(false);
            monoAudition.setTooltip("Unavailable until the persisted per-slot Mono Audition parameter is connected. No width or Mix values are overwritten.");
            monoAudition.onClick = [this] { changed(); };
            content.addAndMakeVisible(monoAudition);
        }
        const auto addField = [this](size_t i) {
            const auto& d = utilityParameters[i];
            addRow(utilityParameterId(slot, i), i == size_t(UtilityParameter::stereoBalance) ? "Pan" : d.label, d.unit, d.discrete,
                i == size_t(UtilityParameter::xpMode) || i == size_t(UtilityParameter::synthMode), i);
        };
        if (kind == UtilityKind::autoLevel) {
            using P = UtilityParameter;
            for (auto field : {P::autoLevelTargetDb, P::autoLevelAverageMs, P::autoLevelResponseMs,
                               P::autoLevelToleranceDb, P::autoLevelMaxBoostDb, P::autoLevelOutputTrimDb,
                               P::autoLevelManualActivity, P::autoLevelAmount, P::autoLevelMaxCutDb, P::autoLevelActivityThresholdDb}) {
                addField(size_t(field));
                if (field == P::autoLevelManualActivity) manualActivityRow = rows.back().get();
            }
            advanced.setButtonText("Advanced"); advanced.setComponentID("autoLevelAdvanced");
            advanced.setClickingTogglesState(true);
            advanced.setTooltip("Show Amount, Max Cut and activity detection. Expanding or closing does not change the sound.");
            advanced.onClick = [this] { updateAutoLevelRows(); };
            content.addAndMakeVisible(advanced);
        } else {
            for (size_t i = 0; i < utilityParameterCount; ++i)
                if (utilityParameters[i].kind == kind) addField(i);
        }
        // Count actual displayed continuous controls, including the slot dry/wet.
        const auto count = std::count_if(rows.begin(), rows.end(), [](const auto& row) { return row->slider.isVisible(); });
        if (kind == UtilityKind::gain && count <= 2) for (auto& row : rows) if (row->slider.isVisible()) {
            row->slider.getProperties().set("vocalstackTexturedBar", true);
            row->slider.setSliderStyle(juce::Slider::LinearHorizontal);
        }
        viewport.setViewedComponent(&content, false); viewport.setScrollBarsShown(true, false); addAndMakeVisible(viewport);
        detail::passiveControl(*this); setNeon(false); timerCallback(); startTimerHz(60);
    }
    ~UtilityEffectPanel() override {
        stopTimer();
        visual.finishDrag();
        viewport.setViewedComponent(nullptr, false);
    }
    bool responseReady() const { return visual.responseReady(); }
    // Coordinator supplies an appended host parameter; no unpersisted UI latch.
    bool bindMonoAuditionParameter(const juce::String& parameterId) {
        if (kind != UtilityKind::stereo || !owner.parameters.getParameter(parameterId)) return false;
        monoLink.reset();
        monoAudition.setComponentID(parameterId); monoAudition.setEnabled(true);
        monoAudition.setTooltip("Audition the final slot output as (L + R) / 2 in both channels, after pan, polarity and Mix. Toggle off to hear stereo again. Width, pan, polarity and Mix settings are preserved. Anti-phase content may cancel.");
        monoLink = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(owner.parameters, parameterId, monoAudition);
        return true;
    }
    std::function<void(const juce::String&)> onBeginEdit;
    std::function<void()> onEndEdit, onValueChanged;
    static juce::String effectName(UtilityKind kind) {
        switch (kind) {
            case UtilityKind::gain: return "Gain";
            case UtilityKind::stereo: return "Stereo";
            case UtilityKind::gate: return "Gate";
            case UtilityKind::xpFilter: return "XP Filter";
            case UtilityKind::synthFilter: return "Synth Filter";
            case UtilityKind::autoLevel: return "Auto Level";
        }
        return {};
    }
    static juce::String description(UtilityKind kind) {
        switch (kind) {
            case UtilityKind::gain: return "Level trim: mute (-infinity) to +24 dB. Wet is normally 100%; recalled or automated legacy blends remain editable, never reset.";
            case UtilityKind::stereo: return "Output L/R RMS and correlation, not a width estimate. +1 correlated, 0 uncorrelated, -1 anti-phase. Width 0% removes side before pan/polarity; Mono Audition folds the final output without changing those settings.";
            case UtilityKind::gate: return "Stereo-linked downward expansion with opening attack, hold and closing release. Meter shows actual DSP gain reduction.";
            case UtilityKind::xpFilter: return "Cascaded state-variable filter. Response is the settled wet model; drive is a local small-signal approximation.";
            case UtilityKind::synthFilter: return "13 filter modes: digital, ladder, dirty, diode, analog, comb and four-formant morph. Cached finite-impulse estimate; nonlinear and moving-delay responses are approximate.";
            case UtilityKind::autoLevel: return "Slow, stereo-linked gain staging toward an active RMS target. Does not mute silence or limit peaks.";
        }
        return {};
    }
    void setNeon(bool value) {
        neon = value; visual.setNeon(value);
        overview.setColour(juce::Label::textColourId, themePalette(*this, neon).muted);
        for (auto& row : rows) row->setNeon(value);
        const auto c = themePalette(*this, neon);
        for (juce::TextButton* button : std::array<juce::TextButton*, 2>{&monoAudition, &advanced}) {
            button->setColour(juce::TextButton::buttonColourId, c.inset);
            button->setColour(juce::TextButton::buttonOnColourId, c.accent);
            button->setColour(juce::TextButton::textColourOffId, c.text);
            button->setColour(juce::TextButton::textColourOnId, c.background);
        }
        if (!getLocalBounds().isEmpty()) resized();
        repaint();
    }
    juce::Component* revealParameter(const juce::String& id) {
        for (const auto& row : rows) if (row->id == id) {
            if (isAutoLevelAdvanced(row->field)) {
                advanced.setToggleState(true, juce::dontSendNotification);
                updateAutoLevelRows();
            }
            // Revealing the conditional control must not switch the detector mode.
            auto* target = !row->isVisible() && row->field == size_t(UtilityParameter::autoLevelActivityThresholdDb)
                ? manualActivityRow : row.get();
            viewport.setViewPosition(0, juce::jmax(0, target->getY() - 26));
            if (target->toggle.isVisible()) return &target->toggle;
            if (target->combo.isVisible()) return &target->combo;
            return &target->slider;
        }
        return nullptr;
    }
    void paint(juce::Graphics& g) override {
            const auto palette = themePalette(*this, neon);
            background.paint(g, {0, -viewport.getViewPositionY(), content.getWidth(), content.getHeight()}, palette.panel, palette.accent, fluidAnimationSeconds(*this));
        }
    void setInspectorLayout(bool enabled) { inspectorLayout = enabled; resized(); }
    void useRackPages(juce::Component& pages, std::function<int(int)> height) {
        jassert(isFilter());
        rackPages = &pages;
        rackPagesHeight = std::move(height);
        content.addAndMakeVisible(pages);
        content.addAndMakeVisible(rackParameters);
        for (auto& row : rows) rackParameters.addChildComponent(*row);
        rackParameters.setInterceptsMouseClicks(false, true);
        detail::passiveControl(rackParameters);
    }
    void setRackMotionPageVisible(bool motion) {
        rackParameters.setVisible(!motion);
        resized();
    }
    int preferredRackHeightForWidth(int width) { return layoutContent(width, false); }
    static constexpr int compactGainHeight = 16 + 2 * fxui::mixHeight + fxui::gap;
    void useCompactRoutingGainLayout() {
        jassert(kind == UtilityKind::gain && rows.size() == 2);
        compactRoutingGain = true;
        visual.setVisible(false);
        overview.setVisible(false);
        resized();
    }
    void resized() override {
        const auto position = viewport.getViewPosition();
        viewport.setBounds(getLocalBounds());
        if (compactRoutingGain) {
            content.setSize(getWidth(), getHeight());
            auto controls = content.getLocalBounds().reduced(8, 0).withSizeKeepingCentre(
                juce::jmax(0, getWidth() - 16), 2 * fxui::mixHeight + fxui::gap);
            for (const auto& row : rows) {
                row->setBounds(controls.removeFromTop(fxui::mixHeight));
                controls.removeFromTop(fxui::gap);
            }
            return;
        }
        const int width = juce::jmax(1, getWidth() - viewport.getScrollBarThickness());
        const int height = layoutContent(getWidth(), true);
        content.setSize(width, juce::jmax(getHeight(), height));
        if (rackPages) rackParameters.setBounds(content.getLocalBounds());
        viewport.setViewPosition(position);
    }
private:
    int layoutContent(int panelWidth, bool place) {
        const int width = juce::jmax(1, panelWidth - viewport.getScrollBarThickness());
        const int inner = juce::jmax(1, width - 16);
        const bool wide = panelWidth >= 620;
        const int visualWidth = wide ? inner * 44 / 100 : inner;
        const bool sideControls = wide && !rackPages;
        const int controlX = sideControls ? 8 + visualWidth + 6 : 8;
        const int controlWidth = sideControls ? inner - visualWidth - 6 : inner;
        const auto bounds = [place](juce::Component& child, int x, int y, int w, int h) {
            if (place) child.setBounds(x, y, w, h);
        };
        constexpr int mixSpace = fxui::mixHeight + 6;
        const int top = 8 + (rackPages ? 0 : mixSpace);
        if (!rackPages) bounds(*mixRow, 8, 8, inner, fxui::mixHeight);
        int y = top;
        const int visualHeight = isFilter() ? 238 : kind == UtilityKind::gate ? 292
            : kind == UtilityKind::autoLevel ? 202 : kind == UtilityKind::stereo ? 188 : 84;
        bounds(visual, 8, y, visualWidth, visualHeight); y += visualHeight + 6;
        juce::AttributedString descriptionText;
        descriptionText.append(overview.getText(), themeFont(overview, 11.5f));
        juce::TextLayout descriptionLayout;
        descriptionLayout.createLayout(descriptionText, float(juce::jmax(1, visualWidth - 10)));
        const int overviewHeight = juce::jmax(54, int(std::ceil(descriptionLayout.getHeight())) + 8);
        int visualBottom = y;
        const auto finish = [&](int bottom) {
            if (rackPages && !wide) {
                bounds(overview, 8, bottom, visualWidth, overviewHeight);
                bottom += overviewHeight + 6;
            }
            return juce::jmax(bottom, visualBottom) + 8;
        };
        if (rackPages) {
            if (wide) bounds(overview, 8 + visualWidth + 6, top, inner - visualWidth - 6, overviewHeight);
            const int pagesHeight = rackPagesHeight(inner);
            bounds(*rackPages, 8, y, inner, pagesHeight);
            y += pagesHeight;
            if (!rackParameters.isVisible()) return finish(y);
            bounds(*mixRow, 8, y, inner, fxui::mixHeight);
            y += mixSpace;
        } else {
            bounds(overview, 8, y, visualWidth, overviewHeight); y += overviewHeight + 6;
            visualBottom = y;
            if (wide) y = top;
        }
        if (kind == UtilityKind::stereo) { bounds(monoAudition, controlX, y, controlWidth, 28); y += 34; }
        const auto density = inspectorLayout ? fxui::Density::routing : fxui::Density::stack;
        const auto cell = fxui::knobCell(density, kind == UtilityKind::gain ? fxui::KnobSize::medium : fxui::KnobSize::large);
        constexpr int knobGap = fxui::gap, toggleHeight = 28;
        int x = controlX, rowHeight = 0;
        const auto flush = [&] {
            if (rowHeight != 0) { y += rowHeight + knobGap; x = controlX; rowHeight = 0; }
        };
        for (const auto& row : rows) {
            if (row.get() == manualActivityRow) {
                flush();
                bounds(advanced, controlX, y, juce::jmin(advanced.widthToFit(), controlWidth), 28);
                y += 30;
            }
            if (!row->isVisible() || row.get() == mixRow) continue;
            if (row->combo.isVisible() || (row->slider.isVisible()
                            && row->slider.getSliderStyle() == juce::Slider::LinearHorizontal)) {
                flush();
                // Mix's editable value and name are overlaid inside the track.
                const int height = row->combo.isVisible() ? 48 : fxui::mixHeight;
                bounds(*row, controlX, y, controlWidth, height); y += height + knobGap;
            } else {
                const bool toggle = row->toggle.isVisible();
                const auto dial = kind == UtilityKind::autoLevel
                    ? fxui::knobCell(density, isAutoLevelDbfs(row->field) ? fxui::KnobSize::large : fxui::KnobSize::medium)
                    : cell;
                int cellWidth = toggle ? 64 : dial.width;
                if (row.get() == manualActivityRow) {
                    const auto font = row->toggle.getLookAndFeel().getTextButtonFont(row->toggle, toggleHeight - 4);
                    cellWidth = int(std::ceil(juce::GlyphArrangement::getStringWidth(font, row->toggle.getButtonText()))) + 16;
                }
                const int cellHeight = toggle ? toggleHeight : dial.height;
                // Keep switches out of tall knob rows, but let adjacent switches share a row.
                if (rowHeight != 0 && ((rowHeight == toggleHeight) != toggle || x + cellWidth > controlX + controlWidth)) flush();
                bounds(*row, x, y, juce::jmin(controlWidth, cellWidth), cellHeight);
                x += cellWidth + knobGap;
                rowHeight = juce::jmax(rowHeight, cellHeight);
            }
        }
        flush();
        return finish(y);
    }
    static bool isAutoLevelAdvanced(size_t field) {
        using P = UtilityParameter;
        return field == size_t(P::autoLevelManualActivity) || field == size_t(P::autoLevelAmount)
            || field == size_t(P::autoLevelMaxCutDb) || field == size_t(P::autoLevelActivityThresholdDb);
    }
    static const char* autoLevelControlHelp(size_t field) {
        if (field == utilityParameterCount)
            return "Blend dry input with the corrected and trimmed signal. At 0% Wet the output is dry, but the enabled detector still tracks.";
        switch (static_cast<UtilityParameter>(field)) {
            case UtilityParameter::autoLevelTargetDb: return "Desired active-signal RMS level in dBFS. This is not a peak ceiling or a LUFS target.";
            case UtilityParameter::autoLevelAverageMs: return "How much recent active audio contributes to the RMS estimate. Longer averaging follows sustained level rather than individual words.";
            case UtilityParameter::autoLevelResponseMs: return "How quickly applied gain moves toward the correction. Boost responds more slowly than cut.";
            case UtilityParameter::autoLevelToleranceDb: return "RMS error inside this band around Target requests no correction. Outside the band only the excess error is corrected.";
            case UtilityParameter::autoLevelMaxBoostDb: return "Caps positive correction. Recent peaks can restrict boost further; this does not limit the output peaks.";
            case UtilityParameter::autoLevelOutputTrimDb: return "Fixed gain applied to the wet signal after correction, before Mix. It does not change the detector's input or target.";
            case UtilityParameter::autoLevelAmount: return "Scales the requested correction before the boost and cut limits. Unlike Mix, it does not blend in the dry signal.";
            case UtilityParameter::autoLevelMaxCutDb: return "Caps how many dB of attenuation the controller can request.";
            case UtilityParameter::autoLevelManualActivity: return "Use a custom activity threshold instead of the built-in -55 dBFS threshold. Activity affects measurement and correction, not muting.";
            case UtilityParameter::autoLevelActivityThresholdDb: return "Input RMS floor for detecting active audio in Manual Activity mode. This changes what counts toward the estimate, not what passes through.";
            default: return "";
        }
    }
    void updateAutoLevelRows() {
        if (!manualActivityRow || editing) return;
        const bool expanded = advanced.getToggleState();
        const bool manual = manualActivityRow->toggle.getToggleState();
        bool layoutChanged = false;
        for (const auto& row : rows) if (isAutoLevelAdvanced(row->field)) {
            const bool visible = expanded && (row->field != size_t(UtilityParameter::autoLevelActivityThresholdDb) || manual);
            if (row->isVisible() != visible) { row->setVisible(visible); layoutChanged = true; }
        }
        if (layoutChanged) resized();
    }
    void updateSynthRows() {
        if (kind != UtilityKind::synthFilter || editing) return;
        const bool comb = visual.isComb();
        using P = UtilityParameter;
        for (const auto& row : rows) {
            if (row->field == size_t(P::synthResonance) || row->field == size_t(P::synthDrive)) {
                row->setEnabled(!comb);
                row->setAlpha(comb ? .45f : 1.f);
            } else if (row->field == size_t(P::synthFeedback)) {
                const juce::String name = comb ? "Feedback" : utilityParameters[row->field].label;
                if (row->label.getText() != name) {
                    row->label.setText(name, juce::dontSendNotification);
                    row->slider.setName(name);
                    row->slider.setTooltip(comb ? "Signed Comb feedback, from -95% to +95%. The graph handle follows this control vertically." : "");
                    row->resized();
                }
            }
        }
    }
    bool isFilter() const { return kind == UtilityKind::xpFilter || kind == UtilityKind::synthFilter; }
    size_t cutoffField() const { return size_t(kind == UtilityKind::xpFilter ? UtilityParameter::xpCutoff : UtilityParameter::synthCutoff); }
    size_t resonanceField() const { return size_t(kind == UtilityKind::xpFilter ? UtilityParameter::xpResonance : UtilityParameter::synthResonance); }
    void addRow(const juce::String& id, const juce::String& name, const char* unit, bool discrete, bool mode, size_t field) {
        auto row = std::make_unique<Row>(*this, id, name, unit, discrete, mode, field);
        content.addAndMakeVisible(*row); rows.push_back(std::move(row));
    }
    void begin(const juce::String& id) {
        if (!editing) { editing = true; if (onBeginEdit) onBeginEdit(id); }
    }
    void end() {
        if (!editing) return;
        editing = false; if (onEndEdit) onEndEdit(); visual.refresh();
        updateAutoLevelRows();
        updateSynthRows();
    }
    void changed() {
        // SliderAttachment has delivered the host value before this callback.
        // Use one coherent target snapshot, just as graph drags do, without waiting
        // for the automation timer or replacing modulation with an unmodulated preview.
        visual.refresh();
        updateSynthRows();
        if (onValueChanged) onValueChanged();
    }
    void editValue(const juce::String& id, float value) {
        if (owner.modulationAssignmentId() != 0) return;
        if (auto* p = owner.parameters.getParameter(id)) {
            begin(id); p->beginChangeGesture(); p->setValueNotifyingHost(p->convertTo0to1(value)); p->endChangeGesture(); changed(); end();
        }
    }
    void timerCallback() override {
        for (auto& row : rows) row->refresh();
        visual.refresh();
        updateAutoLevelRows();
        updateSynthRows();
    }
    Processor& owner;
    size_t slot;
    UtilityKind kind;
    bool neon = false, editing = false, inspectorLayout = false, compactRoutingGain = false;
    FluidBackground background;
    Visual visual;
    juce::Component content, rackParameters;
    juce::Component* rackPages = nullptr;
    std::function<int(int)> rackPagesHeight;
    PassiveViewport viewport;
    juce::Label overview;
    std::vector<std::unique_ptr<Row>> rows;
    Row* mixRow = nullptr;
    Row* manualActivityRow = nullptr;
    ActionTextButton advanced;
    modulationui::Button monoAudition;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> monoLink;
};

} // namespace vocalstack
