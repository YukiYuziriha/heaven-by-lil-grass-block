#pragma once

#include "PluginProcessor.h"
#include "LegacyMultiband.h"
#include "Multiband.h"
#include "VisualTheme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <utility>
#include <map>
#include <memory>
#include <optional>
#include <tuple>

namespace vocalstack::toneui {

inline float visualParameter(Processor& owner, const juce::String& id, float fallback = 0,
                             const ModulationSnapshot* snapshot = nullptr) {
    if (snapshot && snapshot->consistent) {
        for (const auto& target : snapshot->targets) if (target.parameterId == id) {
            if (std::isfinite(target.effectiveNormalized)) {
                if (const auto* parameter = owner.parameters.getParameter(id)) {
                    const float value = parameter->convertFrom0to1(std::clamp(target.effectiveNormalized, 0.0f, 1.0f));
                    if (std::isfinite(value)) return value;
                }
            }
            break;
        }
    }
    if (const auto* p = owner.parameters.getRawParameterValue(id)) {
        const auto v = p->load(std::memory_order_relaxed);
        if (std::isfinite(v)) return v;
    }
    return fallback;
}
inline int effectiveWaveShape(Processor& owner, size_t slot, const ModulationSnapshot* snapshot = nullptr) {
    const int algorithm = std::clamp(int(visualParameter(owner, toneParameterId(slot, "WaveAlgorithm"), 0, snapshot)), 0, 19);
    return algorithm > 0 ? algorithm - 1 : std::clamp(int(visualParameter(owner, toneParameterId(slot, "WaveShape"), 0, snapshot)), 0, 2);
}
inline juce::Colour visualAccent(bool neon) { return juce::Colour(neon ? 0xff64f5e3 : 0xfff5a24b); }

inline auto visualPalette(const juce::Component& component, bool neon) {
    return themePalette(component, neon);
}
inline juce::Colour crossoverColour(int band) {
    constexpr std::array<juce::uint32, 3> colours{0xfff5a24b, 0xff64d5ba, 0xffa99afa};
    return juce::Colour(colours[size_t(juce::jlimit(0, 2, band))]);
}
inline double visualSampleRate(double rate) {
    return std::isfinite(rate) && rate >= 8000 && rate <= 768000 ? rate : 48000;
}

// GUI-only radix-2 FFT. Hann coherent-gain normalization: a bin-centred,
// full-scale sine in both channels reads 0 dBFS (peak amplitude, not PSD).
// Average channel POWERS, never samples: opposite-polarity stereo cannot cancel.
class FxSpectrum {
public:
    static constexpr size_t size = FxMonitorFrame::sampleCount, bins = size / 2 + 1;
    static_assert((size & (size - 1)) == 0, "FFT requires a power-of-two monitor window");
    FxSpectrum() { clear(); }
    void clear() { db.fill(-96); }
    void decay(float amount) { for (auto& v : db) v = std::max(-96.0f, v - amount); }
    void copyLevelsFrom(const FxSpectrum& other) { db = other.db; }
    void update(const FxMonitorFrame::StereoWindow& samples) {
        static const auto window = [] {
            std::array<double, size> result{};
            for (size_t i = 0; i < size; ++i)
                result[i] = 0.5 - 0.5 * std::cos(6.283185307179586 * double(i) / double(size - 1));
            return result;
        }();
        static const double windowSum = [] {
            double sum = 0;
            for (auto w : window) sum += w;
            return sum;
        }();
        std::array<double, bins> power{};
        std::array<std::complex<double>, size> work;
        for (size_t ch = 0; ch < 2; ++ch) {
            for (size_t i = 0; i < size; ++i) {
                const double w = window[i];
                work[i] = std::complex<double>(std::isfinite(samples[ch][i]) ? samples[ch][i] * w : 0, 0);
            }
            for (size_t i = 1, j = 0; i < size; ++i) {
                size_t bit = size >> 1;
                for (; j & bit; bit >>= 1) j ^= bit;
                j ^= bit;
                if (i < j) std::swap(work[i], work[j]);
            }
            for (size_t length = 2; length <= size; length <<= 1) {
                const auto step = std::polar(1.0, -6.283185307179586 / double(length));
                for (size_t start = 0; start < size; start += length) {
                    std::complex<double> w(1, 0);
                    for (size_t j = 0; j < length / 2; ++j) {
                        const auto a = work[start + j], b = work[start + j + length / 2] * w;
                        work[start + j] = a + b; work[start + j + length / 2] = a - b;
                        w *= step;
                    }
                }
            }
            for (size_t i = 0; i < bins; ++i) {
                const double scale = (i == 0 || i == size / 2 ? 1.0 : 2.0) / windowSum;
                power[i] += 0.5 * std::norm(work[i]) * scale * scale;
            }
        }
        for (size_t i = 0; i < bins; ++i) {
            const float next = float(10 * std::log10(std::max(1.0e-12, power[i])));
            db[i] = std::max(-96.0f, std::max(next, db[i] - 2.0f));
        }
    }
    float levelDbAt(double hz, double rate) const {
        if (!(hz >= 0.0 && rate > 0.0 && hz <= rate * 0.5)) return -96.0f;
        const double bin = hz * size / rate;
        const size_t a = std::min(bins - 1, size_t(bin)), b = std::min(bins - 1, a + 1);
        return db[a] + float(bin - double(a)) * (db[b] - db[a]);
    }
    juce::Path path(juce::Rectangle<float> area, double rate) const {
        juce::Path p;
        const int steps = juce::jlimit(32, 1000, int(area.getWidth()));
        for (int i = 0; i <= steps; ++i) {
            const double hz = 20 * std::pow(1000.0, double(i) / steps);
            // Stop at Nyquist, rather than drawing fictitious high-frequency bins.
            if (hz > rate * 0.5) break;
            const float level = levelDbAt(hz, rate);
            const float x = area.getX() + area.getWidth() * float(i) / float(steps);
            const float y = area.getBottom() - area.getHeight() * (juce::jlimit(-96.0f, 0.0f, level) + 96) / 96;
            if (i == 0) p.startNewSubPath(x, y); else p.lineTo(x, y);
        }
        return p;
    }
    const std::array<float, bins>& levelsDbFS() const { return db; }
private:
    std::array<float, bins> db{};
};

// Intersect every ancestor, not just isShowing(): a showing child can be
// scrolled completely outside a viewport or clipped by an expanded node body.
inline bool monitorIntersectsAncestors(const juce::Component& component) {
    if (!component.isShowing() || component.getLocalBounds().isEmpty()) return false;
    auto area = component.getLocalBounds();
    auto* child = &component;
    while (auto* parent = child->getParentComponent()) {
        area = parent->getLocalArea(child, area).getIntersection(parent->getLocalBounds());
        if (area.isEmpty()) return false;
        child = parent;
    }
    return true;
}

// Message-thread-only cache. Multiple panels for the same slot analyze each
// published sequence once; weak ownership expires with the last spectrum view.
struct SharedFxSpectrum {
    FxSpectrum input, output;
    std::array<FxSpectrum, 3> bands;
    int bandCount = 0;
    uint64_t sequence = 0, epoch = 0, analyses = 0;
    uint32_t nodeId = 0;
    double rate = 0, lastAnalysisMs = -1;
    void update(const FxMonitorFrame& frame, double nowMs = juce::Time::getMillisecondCounterHiRes()) {
        if (sequence == frame.sequence && epoch == frame.epoch && nodeId == frame.nodeId
            && rate == frame.sampleRate && bandCount == frame.bandCount) return;
        if (epoch != frame.epoch || nodeId != frame.nodeId || rate != frame.sampleRate || bandCount != frame.bandCount
            || (lastAnalysisMs >= 0 && nowMs - lastAnalysisMs > 200)) {
            input.clear(); output.clear();
            for (auto& band : bands) band.clear();
        }
        input.update(frame.input); output.update(frame.output);
        bandCount = frame.bandCount;
        // Bypass has one port, already covered by the output analysis.
        for (size_t b = 0; b < bands.size() && bandCount > 1 && int(b) < bandCount; ++b)
            bands[b].update(frame.bandSamples[b]);
        sequence = frame.sequence; epoch = frame.epoch; nodeId = frame.nodeId; rate = frame.sampleRate;
        lastAnalysisMs = nowMs;
        ++analyses;
    }
    static std::shared_ptr<SharedFxSpectrum> acquire(Processor& processor, size_t slot) {
        using Key = std::pair<Processor*, size_t>;
        static std::map<Key, std::weak_ptr<SharedFxSpectrum>> entries;
        for (auto it = entries.begin(); it != entries.end();)
            if (it->second.expired()) it = entries.erase(it); else ++it;
        auto& weak = entries[{&processor, slot}];
        auto shared = weak.lock();
        if (!shared) { shared = std::make_shared<SharedFxSpectrum>(); weak = shared; }
        return shared;
    }
};

// Each visible view retains independently (including the expanded EQ window).
// Polling is message-thread only; no GUI or FFT work reaches the audio callback.
class FxMonitorView : public juce::Component, private juce::Timer {
public:
    FxMonitorView(Processor& processor, size_t fxSlot, bool analyze)
        : monitorOwner(processor), monitorSlot(fxSlot), analyzeSpectrum(analyze) {
        if (analyzeSpectrum) sharedSpectrum = SharedFxSpectrum::acquire(processor, fxSlot);
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);
        startTimerHz(30);
    }
    ~FxMonitorView() override { stopTimer(); if (retained) monitorOwner.releaseFxMonitor(monitorSlot); }
    void visibilityChanged() override { syncSubscription(); }
    void resized() override { syncSubscription(); }
    void moved() override { syncSubscription(); }
    void parentHierarchyChanged() override { syncSubscription(); }
    bool hasLiveFrame() const { return valid && opacity > 0; }
    bool isStreamStalled() const { return valid && opacity < 1; }
    const FxMonitorFrame& monitorFrame() const { return frame; }
    const FxSpectrum& inputSpectrum() const { return input; }
    const FxSpectrum& outputSpectrum() const { return output; }
    void setNeon(bool enabled) { neon = enabled; repaint(); }
protected:
    void paintBackground(juce::Graphics& g) const {
        const auto palette = visualPalette(*this, neon);
        surfaceMaterial.paint(g, getLocalBounds(), palette.inset, palette.accent, fluidAnimationSeconds(*this), .25f);
        g.setColour(palette.border.withAlpha(0.6f));
        g.drawRect(getLocalBounds().toFloat().reduced(0.5f), 1);
        g.setFont(themeFont(componentTheme(*this, neon), 12.0f));
        g.setColour(palette.muted);
    }
    void paintSpectrum(juce::Graphics& g, juce::Rectangle<float> area, bool withOutput) const {
        if (!hasLiveFrame()) return;
        juce::Graphics::ScopedSaveState clip(g);
        g.reduceClipRegion(area.toNearestInt());
        paintSpectrumTrace(g, area, input, juce::Colour(0xffa8b3bb), 0.45f);
        if (withOutput) paintSpectrumTrace(g, area, output, visualAccent(neon), 0.8f);
    }
    void paintSpectrumTrace(juce::Graphics& g, juce::Rectangle<float> area, const FxSpectrum& spectrum,
                            juce::Colour colour, float alpha) const {
        auto line = spectrum.path(area, visualSampleRate(frame.sampleRate));
        if (line.isEmpty()) return;
        auto fill = line;
        fill.lineTo(line.getCurrentPosition().x, area.getBottom());
        fill.lineTo(area.getX(), area.getBottom()); fill.closeSubPath();
        g.setColour(colour.withAlpha(alpha * opacity * 0.16f)); g.fillPath(fill);
        g.setColour(colour.withAlpha(alpha * opacity)); g.strokePath(line, juce::PathStrokeType(1.0f));
    }
    const FxSpectrum& bandSpectrum(size_t band) const { return bands[band]; }
    void paintSpectrumScale(juce::Graphics& g, juce::Rectangle<float> area) const {
        g.setColour(juce::Colour(0xff86979e));
        for (int db : {0, -24, -48, -72, -96}) {
            const int y = int(area.getBottom() - area.getHeight() * float(db + 96) / 96);
            g.drawText(juce::String(db), int(area.getRight()) + 3, y - 6, 27, 12, juce::Justification::centredLeft);
        }
    }
    Processor& monitorOwner;
    size_t monitorSlot;
    FxMonitorFrame frame{};
    mutable FluidBackground surfaceMaterial;
        bool neon = false, valid = false;
    float opacity = 0;
private:
    void clear() {
        valid = false; opacity = 0; frame = {};
        input.clear(); output.clear();
        for (auto& band : bands) band.clear();
    }
    void syncSubscription() {
        const bool wanted = monitorIntersectsAncestors(*this) && monitorSlot >= 1 && monitorSlot <= 15;
        if (wanted == retained) return;
        if (wanted) monitorOwner.retainFxMonitor(monitorSlot);
        else monitorOwner.releaseFxMonitor(monitorSlot);
        retained = wanted; clear(); repaint();
    }
    void timerCallback() override {
        syncSubscription();
        if (!retained) return;
        const double now = juce::Time::getMillisecondCounterHiRes();
        FxMonitorFrame next;
        if (!monitorOwner.readFxMonitor(monitorSlot, next)) {
            if (valid) { clear(); repaint(); }
            return;
        }
        if (!valid || next.sequence != frame.sequence || next.epoch != frame.epoch || next.nodeId != frame.nodeId
            || next.sampleRate != frame.sampleRate || next.bandCount != frame.bandCount) {
            frame = next; valid = true; opacity = 1; lastFrameMs = now;
            if (sharedSpectrum) {
                sharedSpectrum->update(frame, now);
                input.copyLevelsFrom(sharedSpectrum->input);
                output.copyLevelsFrom(sharedSpectrum->output);
                for (size_t b = 0; b < bands.size() && frame.bandCount > 1 && int(b) < frame.bandCount; ++b)
                    bands[b].copyLevelsFrom(sharedSpectrum->bands[b]);
            }
        } else if (now - lastFrameMs > 200) {
            const float elapsed = float(std::min(250.0, now - lastTickMs));
            opacity = std::max(0.0f, opacity - elapsed / 650);
            input.decay(elapsed * 0.06f); output.decay(elapsed * 0.06f);
            for (size_t b = 0; b < bands.size() && frame.bandCount > 1 && int(b) < frame.bandCount; ++b)
                bands[b].decay(elapsed * 0.06f);
        }
        lastTickMs = now; repaint();
    }
    FxSpectrum input, output;
    std::array<FxSpectrum, 3> bands;
    std::shared_ptr<SharedFxSpectrum> sharedSpectrum;
    bool retained = false, analyzeSpectrum;
    double lastFrameMs = 0, lastTickMs = 0;
};

class WaveshaperVisual final : public FxMonitorView, public juce::SettableTooltipClient {
public:
    WaveshaperVisual(Processor& owner, size_t slot) : FxMonitorView(owner, slot, false) {
        setName("Waveshaper transfer and stereo waveforms");
        setInterceptsMouseClicks(true, false);
        setTooltip("Static memoryless transfer uses effective modulated parameter snapshots for drive, shape, shape amount, output, mix and bypass. Raw uses this curve at project rate regardless of Quality. Off/2x/4x use ADAA, with IIR oversampling at 2x/4x. All have zero explicit integer delay, not zero phase; parallel paths may comb. ADAA, resampling, DC removal and optional RMS level matching are dynamic and are not simulated here. Below: actual pre/post L and R, fixed amplitude scale; no stereo summing.");
    }
    // Snapshot memoryless curve, not an ADAA/DC simulation or live DSP state.
    static double settledTransfer(double x, double driveDb, double outputDb, double mix, int shape, bool enabled,
                                  double shapeAmount = 0.5) {
        if (!enabled) return x;
        const double driven = x * std::pow(10.0, driveDb / 20);
        const double wet = Waveshaper::transfer(driven, shape, shapeAmount);
        return x * (1 - mix) + wet * std::pow(10.0, outputDb / 20) * mix;
    }
    void paint(juce::Graphics& g) override {
        paintBackground(g);
        const auto palette = visualPalette(*this, neon);
        auto next = monitorOwner.getModulationSnapshot();
        // Match knob feedback: an overlapping publication must not flash base values.
        if (next.consistent) modulationSnapshot = std::move(next);
        const auto parameter = [&](const juce::String& id, float fallback = 0) {
            return visualParameter(monitorOwner, id, fallback, &modulationSnapshot);
        };
        const bool enabled = parameter(fxParameterId(monitorSlot, "On"), 1) >= 0.5f;
        auto bounds = getLocalBounds().reduced(7);
        const bool raw = parameter(toneParameterId(monitorSlot, "WaveRaw")) >= 0.5f;
        const int quality = std::clamp(int(parameter(toneParameterId(monitorSlot, "WaveQuality"))), 0, 2);
        const bool matched = parameter(toneParameterId(monitorSlot, "WaveLevelMatch")) >= 0.5f;
                const juce::String mode = (raw ? juce::String("Raw @ 1x") : juce::String("ADAA / ") + Waveshaper::qualityNames[size_t(quality)])
                    + (matched ? " | pre-match curve" : "");
        g.drawText(enabled ? "STATIC | " + mode
                           : juce::String("BYPASS | unity transfer"), bounds.removeFromTop(16), juce::Justification::centredLeft);
        auto curve = bounds.removeFromTop(91).toFloat().withTrimmedLeft(24).withTrimmedRight(7);
        const double drive = parameter(toneParameterId(monitorSlot, "WaveDrive"));
        const double outputDb = parameter(toneParameterId(monitorSlot, "WaveOutput"));
        const double mix = juce::jlimit(0.0, 1.0, double(parameter(fxParameterId(monitorSlot, "Mix"), 100)) / 100);
        const int shape = effectiveWaveShape(monitorOwner, monitorSlot, &modulationSnapshot);
        const double shapeAmount = parameter(toneParameterId(monitorSlot, "WaveShapeAmount"), 50) * 0.01;
        auto yFor = [&](double y) { return curve.getCentreY() - float(juce::jlimit(-1.0, 1.0, y)) * curve.getHeight() * 0.5f; };
        g.setColour(palette.border.withAlpha(0.45f));
        for (int i = 0; i <= 4; ++i) {
            const float t = float(i) / 4;
            g.drawHorizontalLine(int(curve.getY() + t * curve.getHeight()), curve.getX(), curve.getRight());
            g.drawVerticalLine(int(curve.getX() + t * curve.getWidth()), curve.getY(), curve.getBottom());
        }
        g.setColour(palette.muted.withAlpha(0.3f));
        g.drawLine(curve.getX(), curve.getBottom(), curve.getRight(), curve.getY(), 0.75f);
        juce::Path p;
        bool outside = false;
        for (int i = 0; i <= 256; ++i) {
            const double x = double(i) / 128 - 1;
            const double y = settledTransfer(x, drive, outputDb, mix, shape, enabled, shapeAmount);
            outside |= std::abs(y) > 1;
            const float px = curve.getX() + curve.getWidth() * float(i) / 256;
            if (i == 0) p.startNewSubPath(px, yFor(y)); else p.lineTo(px, yFor(y));
        }
        auto fill = p;
        fill.lineTo(curve.getRight(), curve.getCentreY());
        fill.lineTo(curve.getX(), curve.getCentreY()); fill.closeSubPath();
        g.setGradientFill(juce::ColourGradient(palette.accent.withAlpha(0.20f), curve.getX(), curve.getY(),
            palette.accent.withAlpha(0.025f), curve.getX(), curve.getBottom(), false));
        g.fillPath(fill);
        g.setColour(palette.accent); g.strokePath(p, juce::PathStrokeType(1.15f));
        g.setColour(palette.muted);
        g.drawText("+1", 2, int(curve.getY()), 24, 12, juce::Justification::centredLeft);
        g.drawText("-1", 2, int(curve.getBottom()) - 12, 24, 12, juce::Justification::centredLeft);
        g.drawText(outside ? "Input -1 ... +1 | output outside +/-1 off scale" : "Input -1 ... +1 | Output -1 ... +1", bounds.removeFromTop(16), juce::Justification::centred);
        const auto ms = 1000.0 * FxMonitorFrame::sampleCount
                    / visualSampleRate(hasLiveFrame() ? frame.sampleRate : monitorOwner.getSampleRate());
        g.drawText("PRE dim / POST bright | L / R | " + juce::String(ms, 1) + " ms", bounds.removeFromTop(16), juce::Justification::centredLeft);
        for (size_t ch = 0; ch < 2; ++ch) {
            auto lane = bounds.removeFromTop(29).toFloat().withTrimmedLeft(17);
            g.setColour(palette.muted);
            g.drawText(ch == 0 ? "L" : "R", 7, int(lane.getY()), 14, 26, juce::Justification::centredLeft);
            g.setColour(palette.border.withAlpha(0.5f));
            g.drawHorizontalLine(int(lane.getCentreY()), lane.getX(), lane.getRight());
            if (!hasLiveFrame()) continue;
            auto draw = [&](const auto& samples, juce::Colour colour) {
                // Pixel min/max envelopes preserve captured sample peaks, not fake motion.
                g.setColour(colour.withAlpha(colour.getFloatAlpha() * opacity));
                const int pixels = std::max(1, int(lane.getWidth()));
                for (int x = 0; x < pixels; ++x) {
                    const size_t begin = size_t(x) * FxMonitorFrame::sampleCount / size_t(pixels);
                    const size_t end = std::min(FxMonitorFrame::sampleCount, std::max(begin + 1, size_t(x + 1) * FxMonitorFrame::sampleCount / size_t(pixels)));
                    float lo = std::isfinite(samples[begin]) ? samples[begin] : 0, hi = lo;
                    for (size_t i = begin; i < end; ++i) if (std::isfinite(samples[i])) { lo = std::min(lo, samples[i]); hi = std::max(hi, samples[i]); }
                    const float a = lane.getCentreY() - juce::jlimit(-1.0f, 1.0f, hi) * 12;
                    const float b = lane.getCentreY() - juce::jlimit(-1.0f, 1.0f, lo) * 12;
                    g.drawVerticalLine(int(lane.getX()) + x, a, std::max(a + 0.7f, b));
                }
            };
            draw(frame.input[ch], palette.muted.withAlpha(0.4f));
            draw(frame.output[ch], palette.accent.withAlpha(0.85f));
        }
        g.setColour(palette.muted);
        g.drawText(isStreamStalled() ? "No new frames | fading last L/R capture"
                               : hasLiveFrame() ? "Waveforms: +/-1 FS (over-range off scale)" : "No live audio | waveform scale +/-1 FS", bounds.removeFromTop(16), juce::Justification::centredLeft);
    }
private:
    ModulationSnapshot modulationSnapshot;
};

inline constexpr std::array<const char*, 3> crossoverTransitionNames{"Wide", "Medium", "Narrow"};
inline constexpr std::array<const char*, 3> crossoverSlopeNames{"24 dB/oct", "48 dB/oct", "96 dB/oct"};

class CrossoverVisual final : public FxMonitorView, public juce::SettableTooltipClient {
public:
    CrossoverVisual(Processor& owner, size_t slot) : FxMonitorView(owner, slot, true) {
        setName("Crossover response, pre-effects spectra and band RMS");
        setInterceptsMouseClicks(true, false);
        setTooltip("Solid curves show the untrimmed response of the active crossover mode. "
                   "Legacy IIR adds no latency but alters phase. Linear Phase FIR adds 512 samples; unprocessed bands sum to delayed dry. "
                   "Thin traces show actual crossover outputs before downstream effects (Hann FFT, stereo power, peak dBFS on the right). "
                   "Meters measure stereo RMS at the same tap. Crossover bypass shows one full-band output.");
    }
    static std::array<double, 3> responseMagnitudes(double hz, double rate, double low, double high, int count,
                                                     int slopeChoice = 0) {
        return Multiband::responseMagnitudes(hz, visualSampleRate(rate), low, high, count, slopeChoice);
    }
    void paint(juce::Graphics& g) override {
        paintBackground(g);
        auto bounds = getLocalBounds().reduced(7);
        const bool enabled = visualParameter(monitorOwner, fxParameterId(monitorSlot, "On"), 1) >= 0.5f;
        const int count = visualParameter(monitorOwner, toneParameterId(monitorSlot, "BandCount"), 3) < 2.5f ? 2 : 3;
        const int meterCount = enabled ? count : 1;
        const bool available = hasLiveFrame() && frame.nodeKind == int(NodeType::crossover) && frame.bandCount == meterCount;
        const double rate = visualSampleRate(available ? frame.sampleRate : monitorOwner.getSampleRate());
        const double low = visualParameter(monitorOwner, toneParameterId(monitorSlot, "CrossoverLow"), 250);
        const double high = visualParameter(monitorOwner, toneParameterId(monitorSlot, "CrossoverHigh"), 4000);
        const int slopeChoice = int(std::clamp(visualParameter(monitorOwner, crossoverSlopeParameterId(monitorSlot)), 0.0f, 2.0f));
        const auto fullBandColour = juce::Colour(0xffa8b3bb);
        const auto colour = [&](int band) { return enabled ? crossoverColour(band) : fullBandColour; };
        const bool linearPhase = monitorOwner.multibandLinearPhase(monitorSlot, true);
        const auto& names = linearPhase ? crossoverTransitionNames : crossoverSlopeNames;
        g.drawText(enabled ? juce::String(names[size_t(slopeChoice)]) + (linearPhase ? " | Linear-phase FIR" : " | Legacy IIR")
                           : juce::String("BYPASS | One full-band output"), bounds.removeFromTop(16), juce::Justification::centredLeft);
        auto axes = bounds.removeFromTop(14);
        g.drawText("Response dB", axes.removeFromLeft(100), juce::Justification::centredLeft);
        g.drawText(enabled ? "Band FFT dBFS" : "Full FFT dBFS", axes, juce::Justification::centredRight);
        constexpr int meterSectionHeight = 17 + 16 + 3 * 20 + 16;
        const int plotHeight = juce::jlimit(0, 106, bounds.getHeight() - meterSectionHeight);
        auto area = bounds.removeFromTop(plotHeight).toFloat().withTrimmedLeft(27).withTrimmedRight(30);
        if (available) {
            juce::Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(area.toNearestInt());
            for (int band = 0; band < meterCount; ++band)
                paintSpectrumTrace(g, area, enabled ? bandSpectrum(size_t(band)) : outputSpectrum(), colour(band), 0.65f);
        }
        paintSpectrumScale(g, area);
        for (int db : {0, -12, -24, -36, -48}) {
            const auto y = area.getY() - float(db) * area.getHeight() / 48;
            g.setColour(juce::Colour(0xff819398).withAlpha(0.17f)); g.drawHorizontalLine(int(y), area.getX(), area.getRight());
            g.setColour(juce::Colour(0xffa8b3bb)); g.drawText(juce::String(db), 0, int(y) - 6, 30, 12, juce::Justification::centredRight);
        }
        for (float hz : {100.0f, 1000.0f, 10000.0f}) {
            const float x = area.getX() + area.getWidth() * std::log(hz / 20) / std::log(1000.0f);
            g.setColour(juce::Colour(0xff819398).withAlpha(0.17f)); g.drawVerticalLine(int(x), area.getY(), area.getBottom());
            g.setColour(juce::Colour(0xffa8b3bb)); g.drawText(hz < 1000 ? "100" : hz < 10000 ? "1k" : "10k", int(x) - 15, int(area.getBottom()), 30, 13, juce::Justification::centred);
        }
        std::array<juce::Path, 3> curves;
        if (enabled) {
            updateResponsePlot(rate, low, high, count, slopeChoice, linearPhase);
            for (size_t i = 0; i < responsePointCount; ++i) {
                const auto& magnitudes = responsePlot[i];
                const float x = area.getX() + area.getWidth() * float(i) / float(responsePlot.size() - 1);
                for (int band = 0; band < count; ++band) {
                    const double db = 20 * std::log10(std::max(1.0e-12, magnitudes[size_t(band)]));
                    const float y = area.getY() - float(juce::jlimit(-48.0, 0.0, db)) * area.getHeight() / 48;
                    auto& p = curves[size_t(band)];
                    if (i == 0) p.startNewSubPath(x, y); else p.lineTo(x, y);
                }
            }
        } else {
            const float end = float(std::log(std::min(rate * 0.5, 20000.0) / 20) / std::log(1000.0));
            curves[0].startNewSubPath(area.getX(), area.getY());
            curves[0].lineTo(area.getX() + area.getWidth() * end, area.getY());
        }
        g.setColour(visualPalette(*this, neon).inset.withAlpha(0.9f));
        for (int band = 0; band < meterCount; ++band)
            g.strokePath(curves[size_t(band)], juce::PathStrokeType(3.6f));
        for (int band = 0; band < meterCount; ++band) {
            g.setColour(colour(band));
            g.strokePath(curves[size_t(band)], juce::PathStrokeType(1.8f));
        }
        bounds.removeFromTop(17);
        g.setColour(juce::Colour(0xffa8b3bb));
        g.drawText("Pre-FX stereo RMS | -60 ... 0 dBFS", bounds.removeFromTop(16), juce::Justification::centredLeft);
        for (int band = 0; band < meterCount; ++band) {
            auto row = bounds.removeFromTop(20);
            const auto label = !enabled ? "Full" : band == 0 ? "Low" : band == count - 1 ? "High" : "Mid";
            g.setColour(colour(band));
            g.drawText(label, row.removeFromLeft(35), juce::Justification::centredLeft);
            const float rms = available ? frame.bandRms[size_t(band)] * opacity : 0;
            const float db = std::isfinite(rms) && rms > 0 ? 20 * std::log10(rms) : -100;
            const float measuredDb = available && frame.bandRms[size_t(band)] > 0
                ? 20 * std::log10(frame.bandRms[size_t(band)]) : -100;
            g.drawText(available && !isStreamStalled() ? (measuredDb < -99 ? "-inf" : juce::String(measuredDb, 1)) : "--", row.removeFromRight(42), juce::Justification::centredRight);
            auto bar = row.reduced(2, 6).toFloat();
            g.setColour(juce::Colour(0xff819398).withAlpha(0.15f)); g.fillRect(bar);
            g.setColour(db > 0 ? juce::Colour(0xffee8b82) : colour(band));
            g.fillRect(bar.withWidth(bar.getWidth() * juce::jlimit(0.0f, 1.0f, (db + 60) / 60)));
        }
        g.setColour(juce::Colour(0xffa8b3bb));
        g.drawText(!available ? "No matching capture | Response only"
                               : isStreamStalled() ? "No new frames | Fading last capture"
                               : "Solid: response | Thin: pre-FX FFT", bounds.removeFromTop(16), juce::Justification::centredLeft);
    }

private:
    void updateResponsePlot(double rate, double low, double high, int count, int slopeChoice, bool linearPhase) {
        const auto key = std::tuple{rate, low, high, count, slopeChoice, linearPhase};
        if (key == responsePlotKey) return;

        std::optional<Multiband::Response> firResponse;
        if (linearPhase) firResponse.emplace(rate, low, high, count, slopeChoice);
        responsePointCount = 0;
        for (size_t i = 0; i < responsePlot.size(); ++i) {
            const double hz = 20 * std::pow(1000.0, double(i) / double(responsePlot.size() - 1));
            if (hz > rate * 0.5) break;
            responsePlot[i] = firResponse ? firResponse->magnitudes(hz)
                                          : LegacyMultiband::responseMagnitudes(hz, rate, low, high, count, slopeChoice);
            ++responsePointCount;
        }
        responsePlotKey = key;
    }

    std::tuple<double, double, double, int, int, bool> responsePlotKey{};
    std::array<std::array<double, 3>, 300> responsePlot{};
    size_t responsePointCount = 0;
};

} // namespace vocalstack::toneui
