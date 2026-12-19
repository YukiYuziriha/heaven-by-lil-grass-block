#pragma once

#include "ToneEqGraph.h"
#include "Harmonics.h"

namespace vocalstack {

inline juce::Colour harmonicOrderColour(size_t order) {
    constexpr std::array<juce::uint32, 4> colours{0xfff5a24b, 0xff64d5ba, 0xffa99afa, 0xffed8ec6};
    return juce::Colour(colours.at(order - 2));
}

class HarmonicsGraph final : public toneui::FxMonitorView, public juce::SettableTooltipClient {
public:
    HarmonicsGraph(Processor& processor, size_t slot) : FxMonitorView(processor, slot, true) {
        setComponentID("harmonicsGraph");
        setName("Harmonic band response and generated spectra");
        setDescription("Harmonics shaping response and H2–H5 generated peak spectra in dBFS");
        setTooltip("Drag a numbered band: frequency and gain. Drag its edges or Alt-wheel: bandwidth. "
                   "Pitch Track: drag search-zone edges or body to select the fundamental range. "
                   "Assign: the same gestures change modulation depth. Neutral trace: input. Coloured traces: generated harmonics.");
    }
    ~HarmonicsGraph() override { finish(); }
    void visibilityChanged() override { FxMonitorView::visibilityChanged(); if (!isShowing()) finish(); }
    void parentHierarchyChanged() override { FxMonitorView::parentHierarchyChanged(); if (!isShowing()) finish(); }
    void paint(juce::Graphics& g) override {
        paintBackground(g);
        const auto p = themePalette(*this, neon);
        const auto a = plot();
        if (a.getWidth() < 5 || a.getHeight() < 5) return;
        auto snapshot = monitorOwner.getModulationSnapshot();
        if (snapshot.consistent) effective = std::move(snapshot);
        const bool active = toneui::visualParameter(monitorOwner, fxParameterId(monitorSlot, "On"), 1) >= .5f;
        const bool tracking = pitchTracking();
        const bool live = hasLiveFrame() && frame.nodeKind == int(NodeType::harmonics);
        const double rate = toneui::visualSampleRate(live ? frame.sampleRate : monitorOwner.getSampleRate());
        g.setColour(p.muted);
        g.drawText("Filter dB", 4, 2, 76, 15, juce::Justification::centredLeft);
        g.drawText("FFT dBFS", getWidth() - 83, 2, 79, 15, juce::Justification::centredRight);
        for (const int db : {-60, -40, -20, 0, 20}) {
            const float y = yFor(float(db));
            g.setColour(p.border.withAlpha(db == 0 ? .8f : .45f));
            g.drawHorizontalLine(int(y), a.getX(), a.getRight());
            g.setColour(p.muted);
            g.drawText(juce::String(db), 0, int(y) - 6, 27, 12, juce::Justification::centredRight);
        }
        paintSpectrumScale(g, a);
        for (const int hz : {20, 100, 1000, 10000, 20000}) {
            const float x = xFor(float(hz));
            g.setColour(p.border.withAlpha(.5f));
            g.drawVerticalLine(int(x), a.getY(), a.getBottom());
            if (hz == 20000 && getWidth() < 350) continue;
            g.setColour(p.muted);
            g.drawText(hz < 1000 ? juce::String(hz) : juce::String(hz / 1000) + "k", int(x) - 15,
                       int(a.getBottom()) + 2, 30, 13, juce::Justification::centred);
        }
        if (live) {
            juce::Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(a.toNearestInt());
            paintSpectrum(g, a, false);
            if (active && frame.bandCount == 4)
                for (size_t h = 0; h < 4; ++h)
                    paintSpectrumTrace(g, a, bandSpectrum(h), harmonicOrderColour(h + 2), .9f);
        }
        if (active) for (size_t b = 0; b < 4; ++b) {
            if (!bandEnabled(b)) continue;
            auto c = band(b, true);
            if (b == 0 && tracking && live && frame.harmonicsBand1CutoffHz > 0)
                c.center = float(frame.harmonicsBand1CutoffHz / std::exp2(c.width * .5));
            juce::Path response;
            const int steps = std::max(32, int(a.getWidth()));
            for (int i = 0; i <= steps; ++i) {
                const float freq = float(20 * std::pow(1000., double(i) / steps));
                if (freq > rate * .5) break;
                const double magnitude = Harmonics::bandResponseMagnitude(freq, c.center, c.width, b, tracking, rate,
                                                                            monitorOwner.harmonicsMatch(monitorSlot));
                const float y = yFor(c.gain + float(20 * std::log10(std::max(1.e-6, magnitude))));
                const float x = xFor(freq);
                if (i == 0) response.startNewSubPath(x, y); else response.lineTo(x, y);
            }
            g.setColour(p.text.withAlpha(b == selected ? .95f : .45f));
            g.strokePath(response, juce::PathStrokeType(b == selected ? 1.6f : 1.f));
            const auto base = band(b);
            const auto handle = bandPoint(b);
            if (!(b == 0 && tracking)) {
                for (float edge : {base.center * std::exp2(-base.width * .5f), base.center * std::exp2(base.width * .5f)}) {
                    const float x = xFor(edge);
                    g.setColour(p.text.withAlpha(b == selected ? .85f : .4f));
                    g.drawLine(x, handle.y - 6, x, handle.y + 6, 1.5f);
                }
            }
            g.setColour(b == selected ? p.accent : p.secondary);
            g.fillEllipse(handle.x - 7, handle.y - 7, 14, 14);
            g.setColour(p.inset);
            g.drawText(juce::String(int(b + 1)), int(handle.x) - 7, int(handle.y) - 7, 14, 14, juce::Justification::centred);
        }
        if (tracking) {
            const auto range = pitchRange();
            const auto left = xFor(range.first), right = xFor(range.second);
            g.setColour(p.accent.withAlpha(.14f));
            g.fillRect(left, a.getY(), right - left, 19.f);
            g.setColour(p.accent);
            g.drawLine(left, a.getY(), left, a.getY() + 19, 2.f);
            g.drawLine(right, a.getY(), right, a.getY() + 19, 2.f);
            if (live && frame.harmonicsPitchHz > 0) {
                const float x = xFor(frame.harmonicsPitchHz);
                g.drawLine(x, a.getY(), x, a.getBottom(), 1.f);
            }
        }
        auto legend = getLocalBounds().removeFromBottom(32).reduced(5, 0);
        auto items = legend.removeFromTop(15);
        const int cell = items.getWidth() / 5;
        for (int i = 0; i < 5; ++i) {
            g.setColour(i == 0 ? p.muted : harmonicOrderColour(size_t(i + 1)));
            g.drawText(i == 0 ? "Input" : "H" + juce::String(i + 1), items.removeFromLeft(cell), juce::Justification::centred);
        }
        g.setColour(p.muted);
        juce::String status = !active ? "Bypass" : isStreamStalled() ? "Fading last FFT" : live ? "Live harmonic delta" : "No live FFT";
        if (tracking) {
            const auto range = pitchRange();
            status = "Search " + juce::String(range.first, 0) + "–" + juce::String(range.second, 0) + " Hz";
            if (live && frame.harmonicsPitchHz > 0) status += "  F0 " + juce::String(frame.harmonicsPitchHz, 0);
        }
        g.drawFittedText(status, legend, juce::Justification::centred, 1);
    }
    void mouseMove(const juce::MouseEvent& e) override {
        const auto hit = findHit(e.position);
        setMouseCursor(hit.mode == Mode::none ? juce::MouseCursor::NormalCursor : juce::MouseCursor::DraggingHandCursor);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        finish();
        if (!e.mods.isLeftButtonDown()) return;
        drag = findHit(e.position);
        if (drag.mode == Mode::none) return;
        selected = drag.band;
        start = e.position;
        startBand = band(selected);
        startRange = pitchRange();
        pitchLowerField = size_t(HarmonicsParameter::pitchLow);
        pitchUpperField = size_t(HarmonicsParameter::pitchHigh);
        if (value(pitchLowerField) > value(pitchUpperField)) std::swap(pitchLowerField, pitchUpperField);
        assigning = monitorOwner.modulationAssignmentId();
        const auto state = monitorOwner.getModulationState();
        for (const auto field : fieldsFor(drag)) {
            auto id = parameterId(field);
            auto* p = monitorOwner.parameters.getParameter(id);
            if (!p) continue;
            float depth = 0;
            for (const auto& a : state.assignments)
                if (a.modulatorId == assigning && a.targetParameterId == id) { depth = a.depth; break; }
            edits.push_back({field, p, p->getValue(), depth});
            if (!assigning) p->beginChangeGesture();
        }
        repaint();
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (drag.mode == Mode::none || !e.mods.isLeftButtonDown()) return;
        if (monitorOwner.modulationAssignmentId() != assigning) { finish(); return; }
        const float shift = frequencyFor(e.position.x) / frequencyFor(start.x);
        const auto f = bandField(selected);
        if (drag.mode == Mode::node) {
            if (!(selected == 0 && pitchTracking())) write(f, startBand.center * shift);
            write(f + 2, startBand.gain + gainFor(e.position.y) - gainFor(start.y));
        } else if (drag.mode == Mode::bandLeft || drag.mode == Mode::bandRight) {
            float lo = juce::jlimit(20.f, 20000.f, startBand.center * std::exp2(-startBand.width * .5f));
            float hi = juce::jlimit(20.f, 20000.f, startBand.center * std::exp2(startBand.width * .5f));
            const float ratio = std::exp2(.17f);
            if (drag.mode == Mode::bandLeft) lo = juce::jlimit(20.f, std::max(20.f, hi / ratio), lo * shift);
            else hi = juce::jlimit(std::min(20000.f, lo * ratio), 20000.f, hi * shift);
            write(f, std::sqrt(lo * hi));
            write(f + 1, std::log2(hi / lo));
        } else {
            if (drag.mode == Mode::pitchLeft) write(pitchLowerField, std::min(startRange.second, startRange.first * shift));
            if (drag.mode == Mode::pitchRight) write(pitchUpperField, std::max(startRange.first, startRange.second * shift));
            if (drag.mode == Mode::pitchBody) {
                const float move = juce::jlimit(50.f / startRange.first, 1200.f / startRange.second, shift);
                write(pitchLowerField, startRange.first * move);
                write(pitchUpperField, startRange.second * move);
            }
        }
        repaint();
    }
    void mouseUp(const juce::MouseEvent&) override { finish(); }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
        if (!e.mods.isAltDown()) { forwardPassiveWheel(*this, e, wheel); return; }
        const auto found = findHit(e.position);
        if (found.mode != Mode::node && found.mode != Mode::bandLeft && found.mode != Mode::bandRight) return;
        if ((found.band == 0 && pitchTracking()) || wheel.deltaY == 0 || !edits.empty()) return;
        selected = found.band;
        const auto id = parameterId(bandField(selected) + 1);
        if (const auto source = monitorOwner.modulationAssignmentId()) {
            float depth = 0;
            for (const auto& a : monitorOwner.getModulationState().assignments)
                if (a.modulatorId == source && a.targetParameterId == id) depth = a.depth;
            monitorOwner.setModulationDepth(source, id, juce::jlimit(-1.f, 1.f, depth + wheel.deltaY * .1f));
        } else toneui::edit(monitorOwner, id, juce::jlimit(.17f, 12.f, band(selected).width + wheel.deltaY));
        repaint();
    }
private:
    enum class Mode { none, node, bandLeft, bandRight, pitchLeft, pitchRight, pitchBody };
    struct Hit { Mode mode = Mode::none; size_t band = 0; };
    struct Band { float center = 1000, width = 1, gain = 0; };
    struct Edit { size_t field; juce::RangedAudioParameter* parameter; float startValue, depth; };
    static size_t bandField(size_t index) { return size_t(HarmonicsParameter::band1Frequency) + index * 4; }
    juce::String parameterId(size_t field) const { return harmonicsParameterId(monitorSlot, field); }
    float value(size_t field, bool useEffective = false) const {
        return toneui::visualParameter(monitorOwner, parameterId(field), harmonicsParameters[field].defaultValue,
                                      useEffective ? &effective : nullptr);
    }
    bool pitchTracking() const { return value(size_t(HarmonicsParameter::pitchTracking), true) >= .5f; }
    bool bandEnabled(size_t b) const { return value(bandField(b) - 1, true) >= .5f; }
    Band band(size_t b, bool useEffective = false) const {
        const auto f = bandField(b);
        return {value(f, useEffective), value(f + 1, useEffective), value(f + 2, useEffective)};
    }
    std::pair<float, float> pitchRange() const {
        const float lo = value(size_t(HarmonicsParameter::pitchLow));
        const float hi = value(size_t(HarmonicsParameter::pitchHigh));
        return std::minmax(lo, hi);
    }
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedTop(23).withTrimmedBottom(48).withTrimmedLeft(31).withTrimmedRight(31); }
    float xFor(float hz) const { const auto a = plot(); return a.getX() + a.getWidth() * std::log10(juce::jlimit(20.f, 20000.f, hz) / 20) / 3; }
    float frequencyFor(float x) const { const auto a = plot(); return 20 * std::pow(1000.f, juce::jlimit(0.f, 1.f, (x - a.getX()) / a.getWidth())); }
    float yFor(float db) const { const auto a = plot(); return a.getBottom() - a.getHeight() * (juce::jlimit(-60.f, 20.f, db) + 60) / 80; }
    float gainFor(float y) const { const auto a = plot(); return (a.getBottom() - y) / a.getHeight() * 80 - 60; }
    juce::Point<float> bandPoint(size_t b) const {
        const auto c = band(b);
        float center = c.center;
        if (b == 0 && pitchTracking() && hasLiveFrame() && frame.harmonicsBand1CutoffHz > 0) center = frame.harmonicsBand1CutoffHz;
        return {xFor(center), yFor(c.gain)};
    }
    Hit findHit(juce::Point<float> pos) const {
        const auto a = plot();
        if (a.getWidth() < 5 || a.getHeight() < 5) return {};
        if (pitchTracking() && pos.y >= a.getY() && pos.y < a.getY() + 19) {
            const auto range = pitchRange();
            const float l = xFor(range.first), r = xFor(range.second);
            if (std::abs(pos.x - l) < 6) return {Mode::pitchLeft, 0};
            if (std::abs(pos.x - r) < 6) return {Mode::pitchRight, 0};
            if (pos.x > l && pos.x < r) return {Mode::pitchBody, 0};
        }
        for (size_t i = 0; i < 4; ++i) {
            const size_t b = (selected + i) % 4;
            if (bandEnabled(b) && bandPoint(b).getDistanceFrom(pos) < 9) return {Mode::node, b};
        }
        for (size_t i = 0; i < 4; ++i) {
            const size_t b = (selected + i) % 4;
            if (!bandEnabled(b) || (b == 0 && pitchTracking())) continue;
            const auto c = band(b);
            if (std::abs(pos.y - yFor(c.gain)) > 8) continue;
            if (std::abs(pos.x - xFor(c.center * std::exp2(-c.width * .5f))) < 7) return {Mode::bandLeft, b};
            if (std::abs(pos.x - xFor(c.center * std::exp2(c.width * .5f))) < 7) return {Mode::bandRight, b};
        }
        return {};
    }
    std::vector<size_t> fieldsFor(Hit hit) const {
        const auto f = bandField(hit.band);
        switch (hit.mode) {
            case Mode::node: return hit.band == 0 && pitchTracking() ? std::vector<size_t>{f + 2} : std::vector<size_t>{f, f + 2};
            case Mode::bandLeft: case Mode::bandRight: return {f, f + 1};
            case Mode::pitchLeft: return {pitchLowerField};
            case Mode::pitchRight: return {pitchUpperField};
            case Mode::pitchBody: return {pitchLowerField, pitchUpperField};
            default: return {};
        }
    }
    void write(size_t field, float actual) {
        for (const auto& edit : edits) if (edit.field == field) {
            const auto normalized = edit.parameter->convertTo0to1(harmonicsBound(field, actual));
            if (assigning) monitorOwner.setModulationDepth(assigning, parameterId(field),
                            juce::jlimit(-1.f, 1.f, edit.depth + normalized - edit.startValue));
            else edit.parameter->setValueNotifyingHost(normalized);
        }
    }
    void finish() {
        if (!assigning) for (const auto& edit : edits) edit.parameter->endChangeGesture();
        edits.clear(); drag = {}; assigning = 0;
    }
    ModulationSnapshot effective;
    size_t selected = 0;
    Hit drag;
    juce::Point<float> start;
    Band startBand;
    std::pair<float, float> startRange{};
    size_t pitchLowerField = size_t(HarmonicsParameter::pitchLow), pitchUpperField = size_t(HarmonicsParameter::pitchHigh);
    uint32_t assigning = 0;
    std::vector<Edit> edits;
};

} // namespace vocalstack
