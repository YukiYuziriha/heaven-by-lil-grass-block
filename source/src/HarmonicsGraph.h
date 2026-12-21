#pragma once

#include "ToneEqGraph.h"
#include "Harmonics.h"

namespace vocalstack {

inline juce::Colour harmonicOrderColour(size_t order) {
    constexpr std::array<juce::uint32, 4> colours{0xfff5a24b, 0xff64d5ba, 0xffa99afa, 0xffed8ec6};
    return juce::Colour(colours.at(order - 2));
}

// The monitor supplies peak-amplitude FFT levels. Sum their squared amplitudes
// as an estimate of added order energy; correlated components are not an output FFT.
inline std::array<float, 5> harmonicPowerBoundaries(float input, const std::array<float, 4>& orders) {
    const auto power = [](float db) -> double {
        return std::isfinite(db) && db > -96.f ? std::pow(10., double(db) / 10.) : 0.;
    };
    const auto level = [](double sum) { return sum > 0 ? float(10. * std::log10(sum)) : -96.f; };
    std::array<float, 5> bounds{};
    double sum = power(input);
    bounds[0] = level(sum);
    for (size_t i = 0; i < orders.size(); ++i) {
        sum += power(orders[i]);
        bounds[i + 1] = level(sum);
    }
    return bounds;
}

class HarmonicsGraph final : public toneui::FxMonitorView, public juce::SettableTooltipClient {
public:
    HarmonicsGraph(Processor& processor, size_t slot) : FxMonitorView(processor, slot, true) {
        setComponentID("harmonicsGraph");
        setName("Harmonic sources and added power");
        setDescription("Edit source handles and the fundamental search range. Added power is estimated from individual harmonic orders.");
        setTooltip("");
    }
    ~HarmonicsGraph() override { finish(); }
    void select(size_t band) { selected = std::min(size_t(3), band); repaint(); }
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
        if (tracking) {
            const auto range = pitchRange();
            const auto left = xFor(range.first), right = xFor(range.second);
            g.setColour(p.accent.withAlpha(.10f));
            g.fillRect(left, a.getY(), right - left, a.getHeight());
        }
        if (live) {
            juce::Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(a.toNearestInt());
            const auto dryLine = inputSpectrum().path(a, rate);
            if (!dryLine.isEmpty()) {
                auto dry = dryLine;
                dry.lineTo(dry.getCurrentPosition().x, a.getBottom());
                dry.lineTo(a.getX(), a.getBottom());
                dry.closeSubPath();
                g.setColour(p.muted.withAlpha(.66f * opacity));
                g.fillPath(dry);
            }
            const bool wet = toneui::visualParameter(monitorOwner, fxParameterId(monitorSlot, "Mix"), 100, &effective) > 0;
            if (active && wet && frame.bandCount == 4) {
                struct Sample { float x; std::array<float, 5> y; };
                std::vector<Sample> samples;
                const int steps = juce::jlimit(32, 1000, int(a.getWidth()));
                for (int i = 0; i <= steps; ++i) {
                    const double hz = 20 * std::pow(1000., double(i) / steps);
                    if (hz > rate * .5) break;
                    std::array<float, 4> orders{};
                    for (size_t h = 0; h < orders.size(); ++h) orders[h] = bandSpectrum(h).levelDbAt(hz, rate);
                    const auto bounds = harmonicPowerBoundaries(inputSpectrum().levelDbAt(hz, rate), orders);
                    Sample sample{a.getX() + a.getWidth() * float(i) / steps, {}};
                    for (size_t j = 0; j < bounds.size(); ++j)
                        sample.y[j] = a.getBottom() - a.getHeight() * (juce::jlimit(-96.f, 0.f, bounds[j]) + 96) / 96;
                    samples.push_back(sample);
                }
                if (samples.size() > 1) for (size_t h = 0; h < 4; ++h) {
                    juce::Path strip;
                    strip.startNewSubPath(samples.front().x, samples.front().y[h + 1]);
                    for (const auto& sample : samples) strip.lineTo(sample.x, sample.y[h + 1]);
                    for (auto it = samples.rbegin(); it != samples.rend(); ++it) strip.lineTo(it->x, it->y[h]);
                    strip.closeSubPath();
                    g.setColour(harmonicOrderColour(h + 2).withAlpha(opacity * .85f));
                    g.fillPath(strip);
                }
            }

        }
        const auto shown = selectedSource();
        for (size_t b = 0; b < 4; ++b) {
            if (!bandEnabled(b)) continue;
            const auto base = band(b);
            const auto handle = bandPoint(b);
            if (b == 0 && tracking && b == shown) {
                g.setColour(p.text.withAlpha(.8f));
                g.drawLine(handle.x, handle.y - 12, handle.x, handle.y + 12, 1.f);
                g.drawFittedText("LP", int(handle.x) + 10, int(handle.y) - 7, 22, 14, juce::Justification::centredLeft, 1);
            }
            if (!(b == 0 && tracking) && b == shown) {
                const float left = xFor(base.center * std::exp2(-base.width * .5f));
                const float right = xFor(base.center * std::exp2(base.width * .5f));
                g.setColour(p.text.withAlpha(.45f));
                g.drawLine(left, handle.y, right, handle.y, 1.f);
                for (float edge : {base.center * std::exp2(-base.width * .5f), base.center * std::exp2(base.width * .5f)}) {
                    const float x = xFor(edge);
                    g.setColour(p.text.withAlpha(b == shown ? .85f : .4f));
                    g.drawLine(x, handle.y - 6, x, handle.y + 6, 1.5f);
                }
            }
            g.setColour(b == shown ? p.text : p.secondary);
            g.fillRect(handle.x - 7, handle.y - 7, 14.f, 14.f);
            if (b == shown) g.drawRect(juce::Rectangle<float>(handle.x - 9, handle.y - 9, 18.f, 18.f), 1.f);
            g.setColour(p.inset);
            g.drawText(juce::String(int(b + 1)), int(handle.x) - 7, int(handle.y) - 7, 14, 14, juce::Justification::centred);
            if (b == shown) {
                g.setColour(p.text);
                g.drawFittedText(juce::String(base.gain, 1) + " dB", juce::jlimit(int(a.getX()), int(a.getRight()) - 45, int(handle.x) - 22),
                    int(handle.y) + 8, 45, 14, juce::Justification::centred, 1);
            }
        }
        if (tracking) {
            const auto range = pitchRange();
            const auto left = xFor(range.first), right = xFor(range.second);
            g.setColour(p.accent);
            g.drawVerticalLine(int(left), a.getY(), a.getBottom());
            g.drawVerticalLine(int(right), a.getY(), a.getBottom());
            const auto badges = pitchBadges();
            const auto badge = [&](juce::Rectangle<int> bounds, float hz) {
                g.setColour(p.inset); g.fillRect(bounds);
                g.setColour(p.accent); g.drawFittedText(juce::String(hz, 0) + " Hz", bounds, juce::Justification::centred, 1);
            };
            badge(badges.first, range.first);
            badge(badges.second, range.second);
            if (live && frame.harmonicsPitchHz > 0) {
                const float x = xFor(frame.harmonicsPitchHz);
                g.setColour(p.text);
                g.drawVerticalLine(int(x), a.getBottom() - 13, a.getBottom());
                g.drawFittedText("F0", int(x) - 13, int(a.getBottom()) - 25, 26, 13, juce::Justification::centred, 1);
            }
        }
        g.setColour(p.muted);
        for (const int hz : {50, 100, 200, 500, 1000, 2000, 5000, 10000}) {
            if (getWidth() < 350 && hz != 100 && hz != 1000 && hz != 10000) continue;
            const int x = int(xFor(float(hz)));
            const auto text = hz < 1000 ? juce::String(hz) : juce::String(hz / 1000) + "k";
            g.drawText(text, x - 15, int(a.getBottom()) + 1, 30, 14, juce::Justification::centred);
        }
        if (!active) g.drawFittedText("Bypass", getLocalBounds().removeFromTop(17), juce::Justification::centred, 1);
    }
    void mouseMove(const juce::MouseEvent& e) override {
        const auto hit = findHit(e.position);
        setTooltip(hit.mode == Mode::node ? (hit.band == 0 && pitchTracking() ? "Drag cutoff / gain" : "Drag frequency / gain") : juce::String());
        const bool edge = hit.mode == Mode::pitchLeft || hit.mode == Mode::pitchRight || hit.mode == Mode::bandLeft || hit.mode == Mode::bandRight;
        setMouseCursor(edge ? juce::MouseCursor::LeftRightResizeCursor
                            : hit.mode == Mode::none ? juce::MouseCursor::NormalCursor : juce::MouseCursor::DraggingHandCursor);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        finish();
        if (!e.mods.isLeftButtonDown()) return;
        drag = findHit(e.position);
        if (drag.mode == Mode::none) return;
        if (drag.mode == Mode::node || drag.mode == Mode::bandLeft || drag.mode == Mode::bandRight) selected = drag.band;
        if (drag.mode == Mode::node && e.getNumberOfClicks() == 2 && !monitorOwner.modulationAssignmentId()) {
            toneui::edit(monitorOwner, parameterId(bandField(selected) + 2), 0);
            finish(); repaint(); return;
        }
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
            if (selected == 0 && pitchTracking()) write(f + 1, startBand.width + 2 * std::log2(shift));
            else write(f, startBand.center * shift);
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
        if (wheel.deltaY == 0 || !edits.empty()) return;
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
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedTop(8).withTrimmedBottom(19).withTrimmedLeft(8).withTrimmedRight(8); }
    float xFor(float hz) const { const auto a = plot(); return a.getX() + a.getWidth() * std::log10(juce::jlimit(20.f, 20000.f, hz) / 20) / 3; }
    float frequencyFor(float x) const { const auto a = plot(); return 20 * std::pow(1000.f, juce::jlimit(0.f, 1.f, (x - a.getX()) / a.getWidth())); }
    float yFor(float db) const { const auto a = plot(); return a.getBottom() - a.getHeight() * (juce::jlimit(-60.f, 20.f, db) + 60) / 80; }
    float gainFor(float y) const { const auto a = plot(); return (a.getBottom() - y) / a.getHeight() * 80 - 60; }
    juce::Point<float> bandPoint(size_t b) const {
        const auto c = band(b);
        float center = c.center;
        if (b == 0 && pitchTracking())
            center = hasLiveFrame() && frame.harmonicsBand1CutoffHz > 0 ? frame.harmonicsBand1CutoffHz : c.center * std::exp2(c.width * .5f);
        return {xFor(center), yFor(c.gain)};
    }
    size_t selectedSource() const {
        if (bandEnabled(selected)) return selected;
        for (size_t b = 0; b < 4; ++b) if (bandEnabled(b)) return b;
        return selected;
    }
    std::pair<juce::Rectangle<int>, juce::Rectangle<int>> pitchBadges() const {
        const auto a = plot();
        const auto range = pitchRange();
        constexpr int width = 45, height = 15;
        const int minimumX = int(a.getX()), maximumX = juce::jmax(minimumX, int(a.getRight()) - width);
        const int left = juce::jlimit(minimumX, maximumX, int(xFor(range.first)) - width);
        const int right = juce::jlimit(minimumX, maximumX, int(xFor(range.second)));
        const int top = int(a.getY());
        return {{left, top, width, height}, {right, top + (right < left + width ? height : 0), width, height}};
    }
    Hit findHit(juce::Point<float> pos) const {
        const auto a = plot();
        if (a.getWidth() < 5 || a.getHeight() < 5) return {};
        const auto shown = selectedSource();
        if (pitchTracking() && a.contains(pos)) {
            const auto badges = pitchBadges();
            if (badges.first.toFloat().contains(pos)) return {Mode::pitchLeft, 0};
            if (badges.second.toFloat().contains(pos)) return {Mode::pitchRight, 0};
        }
        for (size_t i = 0; i < 4; ++i) {
            const size_t b = (shown + i) % 4;
            if (bandEnabled(b) && bandPoint(b).getDistanceFrom(pos) < 9) return {Mode::node, b};
        }
        if (pitchTracking() && a.contains(pos)) {
            const auto range = pitchRange();
            const float dl = std::abs(pos.x - xFor(range.first)), dr = std::abs(pos.x - xFor(range.second));
            if (std::min(dl, dr) < 6.f) {
                const bool lower = dl == dr ? pos.x < xFor(range.first) : dl < dr;
                return {lower ? Mode::pitchLeft : Mode::pitchRight, 0};
            }
        }
        for (size_t i = 0; i < 4; ++i) {
            const size_t b = (shown + i) % 4;
            if (b != shown || !bandEnabled(b) || (b == 0 && pitchTracking())) continue;
            const auto c = band(b);
            if (std::abs(pos.y - yFor(c.gain)) > 8) continue;
            if (std::abs(pos.x - xFor(c.center * std::exp2(-c.width * .5f))) < 7) return {Mode::bandLeft, b};
            if (std::abs(pos.x - xFor(c.center * std::exp2(c.width * .5f))) < 7) return {Mode::bandRight, b};
        }
        if (pitchTracking() && a.contains(pos)) {
            const auto range = pitchRange();
            if (pos.x > xFor(range.first) && pos.x < xFor(range.second)) return {Mode::pitchBody, 0};
        }
        return {};
    }
    std::vector<size_t> fieldsFor(Hit hit) const {
        const auto f = bandField(hit.band);
        switch (hit.mode) {
            case Mode::node: return hit.band == 0 && pitchTracking() ? std::vector<size_t>{f + 1, f + 2} : std::vector<size_t>{f, f + 2};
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
