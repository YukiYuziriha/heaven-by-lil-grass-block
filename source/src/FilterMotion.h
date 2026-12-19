#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace vocalstack {

struct FilterMotionTrack {
    bool enabled = false;
    float offset = 0.0f;      // Semitones, independent of tracking depth.
    float tracking = 100.0f;  // Percent.
};

struct FilterMotionEnvelope {
    bool enabled = false;
    float amount = 12.0f;  // Signed semitones.
    float attack = 15.0f, hold = 0.0f, decay = 100.0f; // Milliseconds.
    float sustain = 60.0f; // Percent.
    float release = 150.0f; // Milliseconds.
};

struct FilterMotionSettings {
    bool keytrack = false, audioPitch = false;
    bool keytrackPerBand = false, envelopePerBand = false;
    float offset = 0.0f; // Authored frequency shift, independent of modulation.
    FilterMotionTrack track;
    std::array<FilterMotionTrack, 8> bandTracks {};
    FilterMotionEnvelope envelope;
    std::array<FilterMotionEnvelope, 8> bandEnvelopes {};
};

// Share one input per MIDI/mono audio source. All processing is allocation-free;
// call from the same thread as the voices consuming it.
class FilterMotionInput {
public:
    // Pitch detection supports 8–384 kHz; MIDI still works outside that range.
    void prepare(double sampleRate) noexcept {
        stride = 0;
        if (sampleRate >= 8000.0 && sampleRate <= 384000.0) {
            stride = int(std::ceil(sampleRate / maxPitchRate));
            pitchRate = sampleRate / stride;
            minLag = int(pitchRate / 1200.0);
            maxLag = int(std::ceil(pitchRate / 50.0));
            window = 3 * maxLag + 1;
            hop = int(std::round(pitchRate * 0.010));
        }
        reset();
    }

    void reset() noexcept {
        held.fill(0);
        currentKey = lastNote = -1;
        serial = 0;
        resetPitch();
    }

    // Call when discontinuing feed() if old audio pitch must not be reused.
    // Retains MIDI state and does not need to clear the unused ring samples.
    void resetPitch() noexcept {
        write = filled = sinceAnalysis = averaged = 0;
        sum = 0.0;
        pitch.reset();
        candidateCount = 0;
    }

    // Raw MIDI channel status byte plus two data bytes. Last held key wins across
    // channels; a repeat note-on replaces the same channel/key entry. Supports
    // velocity-zero note-off and channel CC 120/123, not sustain or pitch bend.
    void midi(unsigned status, unsigned note, unsigned velocity) noexcept {
        if (status > 255 || note > 127 || velocity > 127)
            return;
        const auto channel = status & 0x0f;
        const auto key = int(channel * 128 + note);
        switch (status & 0xf0) {
            case 0x90:
                if (velocity != 0) {
                    held[std::size_t(key)] = ++serial;
                    currentKey = key;
                    lastNote = int(note);
                    return;
                }
                [[fallthrough]];
            case 0x80:
                held[std::size_t(key)] = 0;
                if (currentKey == key)
                    selectHeld();
                break;
            case 0xb0:
                if (note == 120 || note == 123) {
                    const auto first = int(channel * 128);
                    std::fill_n(held.begin() + first, 128, std::uint64_t { 0 });
                    if (currentKey >= first && currentKey < first + 128)
                        selectHeld();
                }
                break;
        }
    }

    // Feed pre-effect mono samples only when pitch detection is needed. A fixed
    // history and YIN-style difference search estimate ~50–1200 Hz, with ~60
    // ms of history and ~10 ms updates. Silence/unconfident audio has no pitch.
    void feed(float mono, bool collectCandidates = false) noexcept {
        if (stride == 0)
            return;
        sum += std::isfinite(mono) ? double(mono) : 0.0;
        if (++averaged < stride)
            return;
        history[std::size_t(write)] = float(sum / stride);
        write = (write + 1) % window;
        sum = 0.0;
        averaged = 0;
        if (filled < window) {
            if (++filled < window)
                return;
        } else if (++sinceAnalysis < hop) {
            return;
        }
        sinceAnalysis = 0;
        analyse(collectCandidates);
    }

    // Selected MIDI note, or the last selected note after gate closure (-1 on reset).
    int mostRecentNote() const noexcept { return lastNote; }
    bool gate() const noexcept { return currentKey >= 0; }
    std::uint64_t noteOnSerial() const noexcept { return serial; }
    std::optional<float> detectedMidiPitch() const noexcept { return pitch; }
    std::optional<float> detectedPitchHz(float low, float high) const noexcept {
        if (low >= high) return std::nullopt;
        if (low <= 50 && high >= 1200 && pitch)
            return std::max(50.f, 440.f * std::exp2((*pitch - 69.f) / 12.f));
        for (size_t i = 0; i < candidateCount; ++i) {
            const auto hz = candidates[i];
            if (hz >= low && hz <= high) return hz;
        }
        return std::nullopt;
    }

private:
    void selectHeld() noexcept {
        std::uint64_t newest = 0;
        currentKey = -1;
        for (std::size_t i = 0; i < held.size(); ++i) {
            if (held[i] > newest) {
                newest = held[i];
                currentKey = int(i);
            }
        }
        if (currentKey >= 0)
            lastNote = currentKey % 128;
    }

    void analyse(bool collectCandidates) noexcept {
        pitch.reset();
        candidateCount = 0;
        const int compare = 2 * maxLag;
        std::array<double, 3 * maxSupportedLag + 1> frame;
        for (int i = 0, j = write; i < window; ++i) {
            if (--j < 0)
                j = window - 1;
            frame[std::size_t(i)] = history[std::size_t(j)];
        }

        double mean = 0.0, power = 0.0;
        for (int i = 0; i < hop; ++i) {
            const auto x = frame[std::size_t(i)];
            mean += x;
            power += x * x;
        }
        mean /= hop;
        if (power / hop - mean * mean < 1.0e-6) // -60 dBFS AC RMS floor.
            return;

        std::array<double, maxSupportedLag + 2> difference, normalized;
        double cumulative = 0.0;
        for (int lag = 1; lag <= maxLag + 1; ++lag) {
            double error = 0.0;
            for (int i = 0; i < compare; ++i) {
                const auto delta = frame[std::size_t(i)] - frame[std::size_t(i + lag)];
                error += delta * delta;
            }
            const auto k = std::size_t(lag);
            difference[k] = error;
            cumulative += error;
            normalized[k] = cumulative > 0.0 ? error * lag / cumulative : 1.0;
            if (lag <= minLag)
                continue;
            const auto left = normalized[k - 2], b = normalized[k - 1], right = normalized[k];
            if (b > left || b > right)
                continue;
            const auto slope = 0.5 * (right - left);
            const auto bend = left - 2.0 * b + right;
            const auto minimum = bend > 0.0 ? b - 0.5 * slope * slope / bend : b;
            if (minimum >= 0.15)
                continue;

            const auto a = difference[k - 2], center = difference[k - 1];
            const auto c = difference[k];
            const auto curvature = a - 2.0 * center + c;
            const auto correction = curvature > 0.0
                ? std::clamp(0.5 * (a - c) / curvature, -0.5, 0.5) : 0.0;
            const auto hz = pitchRate / (lag - 1 + correction);
            if (!pitch) pitch = float(69.0 + 12.0 * std::log2(hz / 440.0));
            if (!collectCandidates) return;
            // Repeated periods of an already qualified candidate are the
            // same periodicity, not a second lower fundamental.
            bool repeatedPeriod = false;
            for (size_t i = 0; i < candidateCount; ++i) {
                const double multiple = candidates[i] / hz;
                if (multiple >= 1.5 && std::abs(multiple - std::round(multiple)) < .025 * multiple) {
                    repeatedPeriod = true;
                    break;
                }
            }
            if (!repeatedPeriod && candidateCount < candidates.size()) candidates[candidateCount++] = float(hz);
        }
    }

    static constexpr int maxPitchRate = 8000;
    static constexpr int maxSupportedLag = maxPitchRate / 50;
    std::array<std::uint64_t, 16 * 128> held {};
    std::uint64_t serial = 0;
    int currentKey = -1, lastNote = -1;
    std::array<float, 3 * maxSupportedLag + 1> history {};
    std::optional<float> pitch;
    std::array<float, maxSupportedLag> candidates{};
    size_t candidateCount = 0;
    double pitchRate = 0.0, sum = 0.0;
    int stride = 0, minLag = 0, maxLag = 0, window = 0, hop = 0;
    int write = 0, filled = 0, sinceAnalysis = 0, averaged = 0;
};

enum class FilterMotionEnvelopeStage { idle, attack, hold, decay, sustain, release };

struct FilterMotionEnvelopeSnapshot {
    FilterMotionEnvelopeStage stage = FilterMotionEnvelopeStage::idle;
    float level = 0, stageElapsedMs = 0, noteElapsedMs = 0;
    float attackStartLevel = 0, releaseStartLevel = 0, releaseStartMs = 0;
    unsigned trigger = 0; // Persists after even a complete zero-length envelope.
    bool operator==(const FilterMotionEnvelopeSnapshot&) const = default;
};

class FilterMotionVoice {
public:
    void reset() noexcept { *this = {}; }

    FilterMotionEnvelopeSnapshot envelopeSnapshot(size_t lane) const noexcept {
        if (lane == 0) return envelope.snapshot();
        if (lane <= bandEnvelopes.size()) return bandEnvelopes[lane - 1].snapshot();
        return {};
    }

    // Call once per processing span, after applying MIDI events at its start.
    // Returns end-of-span semitone offsets; callers ramp/filter cutoff changes as
    // needed. A zero-length span observes events without advancing envelope time.
    // A held MIDI note wins over enabled audio pitch. Either source opens the
    // envelope gate; closing it holds the last tracked pitch but releases the
    // envelope. Only MIDI note-ons retrigger an already-open envelope.
    // Reset alongside input.reset()/prepare(). Each effect instance owns a voice.
    // Tracking adds its offset plus (latched pitch - reference) * tracking / 100;
    // without a pitch, only the independent authored shift applies. The envelope adds its
    // current level times amount. Per-band settings replace, not add to, globals.
    // EQ is relative to MIDI 48; standalone uses only the global settings and
    // uses baseCutoffHz as the reference if positive/finite (else also MIDI 48).
    // Apply the result as baseHz * exp2(offset / 12). Unused entries stay zero.
    std::array<float, 8> offsets(const FilterMotionSettings& settings, const FilterMotionInput& input,
                                 double sampleRate, int samples, bool standalone, std::size_t bands,
                                 double baseCutoffHz = 0.0) noexcept {
        const bool noteOn = input.noteOnSerial() != 0 && input.noteOnSerial() != lastSerial;
        lastSerial = input.noteOnSerial();
        const auto audio = settings.audioPitch ? input.detectedMidiPitch() : std::nullopt;
        const bool gate = input.gate() || audio.has_value();
        if (input.gate() || (noteOn && !audio))
            latchedPitch = float(input.mostRecentNote());
        else if (audio)
            latchedPitch = *audio;

        const auto ms = sampleRate > 0.0 && std::isfinite(sampleRate) && samples > 0
            ? double(samples) / sampleRate * 1000.0 : 0.0;
        const auto base = standalone && baseCutoffHz > 0.0 && std::isfinite(baseCutoffHz)
            ? 69.0 + 12.0 * (std::log2(baseCutoffHz) - std::log2(440.0)) : 48.0;
        const bool perBandTrack = !standalone && settings.keytrackPerBand;
        const bool perBandEnvelope = !standalone && settings.envelopePerBand;
        const auto globalTrack = perBandTrack ? 0.0 : trackShift(settings, settings.track, base);
        const auto globalEnvelope = envelope.advance(settings.envelope, gate, noteOn, ms);
        std::array<float, 8> result {};
        bands = std::min(bands, result.size());
        for (std::size_t i = 0; i < result.size(); ++i) {
            // Enabled envelopes keep their own phase under global/per-band switches.
            const auto bandEnvelope = bandEnvelopes[i].advance(settings.bandEnvelopes[i], gate, noteOn, ms);
            if (i < bands) {
                const auto shift = perBandTrack ? trackShift(settings, settings.bandTracks[i], base) : globalTrack;
                const auto total = finite(settings.offset) + shift + (perBandEnvelope ? bandEnvelope : globalEnvelope);
                constexpr auto limit = double(std::numeric_limits<float>::max());
                result[i] = float(std::clamp(total, -limit, limit));
            }
        }
        return result;
    }

private:
    static double finite(float value) noexcept { return std::isfinite(value) ? double(value) : 0.0; }

    double trackShift(const FilterMotionSettings& settings, const FilterMotionTrack& track,
                      double reference) const noexcept {
        if (!settings.keytrack || !track.enabled || !latchedPitch)
            return 0.0;
        const auto relative = double(*latchedPitch) - reference;
        return finite(track.offset) + relative * (finite(track.tracking) / 100.0);
    }

    struct EnvelopeState {
        using Stage = FilterMotionEnvelopeStage;
        Stage stage = Stage::idle;
        double level = 0.0, start = 0.0, elapsed = 0.0;
        double noteElapsed = 0, attackStart = 0, releaseStart = 0, releaseStartTime = 0;
        unsigned trigger = 0;

        FilterMotionEnvelopeSnapshot snapshot() const noexcept {
            if (stage == Stage::idle) {
                FilterMotionEnvelopeSnapshot result;
                result.trigger = trigger;
                return result;
            }
            return {stage, float(level), float(elapsed), float(noteElapsed), float(attackStart),
                float(releaseStart), float(releaseStartTime), trigger};
        }

        void enter(Stage next) noexcept {
            stage = next;
            start = level;
            elapsed = 0.0;
        }

        // Linear segments, retriggering from the current level. Note-off skips
        // directly to release unless another key (or selected audio gate) remains.
        // Duration edits preserve elapsed time and take effect on the next span.
        double advance(const FilterMotionEnvelope& params, bool gate, bool noteOn, double ms) noexcept {
            if (!params.enabled) {
                *this = {};
                return 0.0;
            }
            if (gate && (noteOn || stage == Stage::idle || stage == Stage::release)) {
                noteElapsed = releaseStart = releaseStartTime = 0;
                attackStart = level;
                ++trigger;
                enter(Stage::attack);
            } else if (!gate && stage != Stage::idle && stage != Stage::release) {
                releaseStart = level;
                releaseStartTime = noteElapsed;
                enter(Stage::release);
            }
            noteElapsed = stage == Stage::idle ? 0 : noteElapsed + ms;

            const auto sustain = std::clamp(finite(params.sustain) / 100.0, 0.0, 1.0);
            for (;;) {
                double duration, target;
                Stage next;
                switch (stage) {
                    default:
                    case Stage::idle: return 0.0;
                    case Stage::attack: duration = finite(params.attack); target = 1.0; next = Stage::hold; break;
                    case Stage::hold: duration = finite(params.hold); target = 1.0; next = Stage::decay; break;
                    case Stage::decay: duration = finite(params.decay); target = sustain; next = Stage::sustain; break;
                    case Stage::sustain: elapsed += ms; level = sustain; return level * finite(params.amount);
                    case Stage::release: duration = finite(params.release); target = 0.0; next = Stage::idle; break;
                }
                const auto remaining = std::max(0.0, duration - elapsed);
                if (ms < remaining) {
                    elapsed += ms;
                    level = start + (target - start) * (elapsed / duration);
                    return level * finite(params.amount);
                }
                ms -= remaining;
                level = target;
                enter(next);
            }
        }
    };

    std::optional<float> latchedPitch;
    std::uint64_t lastSerial = 0;
    EnvelopeState envelope;
    std::array<EnvelopeState, 8> bandEnvelopes {};
};

} // namespace vocalstack
