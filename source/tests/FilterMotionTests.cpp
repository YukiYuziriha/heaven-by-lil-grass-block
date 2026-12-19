#include "FilterMotion.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <numbers>
#include <string_view>

namespace {
using namespace vocalstack;
int failures = 0;

void check(bool ok, std::string_view message) {
    if (!ok) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

bool near(double actual, double expected, double tolerance = 1.0e-5) {
    return std::abs(actual - expected) <= tolerance;
}

void midiAndTracking() {
    FilterMotionInput input;
    FilterMotionVoice voice;
    FilterMotionSettings settings;
    const auto offsets = [&](bool standalone = false, double base = 0.0, std::size_t bands = 8) {
        return voice.offsets(settings, input, 48000, 0, standalone, bands, base);
    };
    input.prepare(48000);
    check(!input.gate() && input.mostRecentNote() == -1 && input.noteOnSerial() == 0,
          "reset MIDI state");
    settings.track.enabled = true;
    settings.track.offset = 2;
    check(offsets()[0] == 0, "master keytracking switch defaults off");
    settings.keytrack = true;
    settings.offset = -3;
    check(offsets()[0] == -3, "before the first pitch only the authored frequency shift applies");
    settings.offset = 0;
    input.midi(0x90, 48, 100);
    check(input.gate() && input.mostRecentNote() == 48 && input.noteOnSerial() == 1,
          "C3 note on");
    check(offsets()[0] == 2, "MIDI 48 neutral apart from tracking offset");

    input.midi(0x92, 60, 127);
    input.midi(0x90, 67, 1);
    input.midi(0x81, 67, 1);
    input.midi(0x90, 128, 1);
    check(input.mostRecentNote() == 67 && input.noteOnSerial() == 3, "channel and data validation");
    const auto global = offsets();
    for (auto semitones : global)
        check(semitones == 21, "global track shifts all eight EQ bands together");
    input.midi(0x90, 67, 0);
    check(input.gate() && input.mostRecentNote() == 60 && input.noteOnSerial() == 3,
          "velocity-zero release falls back without a new note-on");
    input.midi(0xb0, 123, 0);
    check(input.gate() && input.mostRecentNote() == 60, "all notes off is channel-specific");
    check(offsets()[0] == 14, "fallback note updates the tracked pitch");
    input.midi(0x82, 60, 64);
    check(!input.gate() && input.mostRecentNote() == 60, "closing MIDI gate retains pitch");
    check(offsets()[0] == 14, "last note remains latched after note-off");
    settings.keytrackPerBand = true;
    settings.bandTracks[1] = { true, -1, 50 };
    settings.bandTracks[2] = { true, 3, -100 };
    const auto perBand = offsets(false, 440.0, 3);
    check(perBand[0] == 0 && perBand[1] == 5 && perBand[2] == -9 && perBand[3] == 0,
          "per-band settings replace global settings; EQ ignores base cutoff");
    settings.track.offset = 0;
    const auto standalone = offsets(true, 1000.0, 1);
    check(near(1000.0 * std::exp2(standalone[0] / 12.0), 440.0 * std::exp2(-9.0 / 12.0), 0.001)
              && standalone[1] == 0,
          "standalone tracks to the fundamental from an arbitrary base cutoff");
    settings.track.tracking = 0;
    check(offsets(true, 1000.0)[0] == 0, "zero tracking depth leaves base cutoff unchanged");
    input.reset();
    voice.reset();
    settings.track.tracking = 100;
    check(offsets(true, 1000.0)[0] == 0, "voice reset clears held pitch");
}

void envelopeStages() {
    FilterMotionInput input;
    FilterMotionVoice voice;
    FilterMotionSettings settings;
    settings.envelope = { true, 8, 10, 5, 20, 25, 10 };
    const auto tick = [&](int samples) { return voice.offsets(settings, input, 48000, samples, false, 4)[0]; };
    check(tick(500) == 0, "envelope idle before note");
    input.midi(0x90, 48, 100);
    check(tick(0) == 0 && tick(240) == 4, "linear attack, zero-length event observation");
    const auto attack = voice.envelopeSnapshot(0);
    check(attack.stage == FilterMotionEnvelopeStage::attack && near(attack.level, .5)
              && near(attack.stageElapsedMs, 5) && near(attack.noteElapsedMs, 5), "attack telemetry uses DSP time");
    check(tick(240) == 8 && tick(240) == 8, "attack reaches peak and holds");
    check(tick(480) == 5 && tick(480) == 2 && tick(480) == 2, "decay to 25% sustain");
    const auto sustain = voice.envelopeSnapshot(0);
    check(sustain.stage == FilterMotionEnvelopeStage::sustain && near(sustain.stageElapsedMs, 10)
              && near(sustain.noteElapsedMs, 45), "sustain telemetry tracks actual hold time");
    input.midi(0x90, 52, 127);
    check(tick(240) == 5, "overlapping note-on retriggers from current level");
    check(near(voice.envelopeSnapshot(0).attackStartLevel, .25), "retrigger publishes actual attack start level");
    input.midi(0x80, 52, 0);
    check(tick(120) == 6.5f, "fallback to held note does not release or retrigger");
    input.midi(0x80, 48, 0);
    check(tick(240) == 3.25f, "release begins immediately from attack level");
    const auto release = voice.envelopeSnapshot(0);
    check(release.stage == FilterMotionEnvelopeStage::release && near(release.releaseStartMs, 7.5)
              && near(release.releaseStartLevel, .8125) && near(release.noteElapsedMs, 12.5)
              && near(release.level, .40625), "release telemetry records the true note-off point and level");
    check(tick(240) == 0 && tick(240) == 0 && voice.envelopeSnapshot(0).stage == FilterMotionEnvelopeStage::idle
              && voice.envelopeSnapshot(0).level == 0 && voice.envelopeSnapshot(0).trigger == release.trigger,
          "completed release clears the live stage but preserves the trigger for UI polling");

    settings.envelopePerBand = true;
    settings.bandEnvelopes[0] = { true, -12, 0, 0, 0, 50, 0 };
    settings.bandEnvelopes[1] = { true, 6, 10, 0, 0, 100, 0 };
    input.midi(0x90, 60, 110);
    settings.keytrack = true;
    settings.track.enabled = true;
    const auto bandOffsets = voice.offsets(settings, input, 48000, 240, false, 99);
    check(bandOffsets[0] == 6 && bandOffsets[1] == 15 && bandOffsets[2] == 12 && bandOffsets[7] == 12,
          "independent band envelopes add to global tracking, band count is bounded");
    settings.envelope.enabled = false;
    check(voice.offsets(settings, input, 48000, 0, true, 1, 440)[0] == -9,
          "standalone ignores per-band envelopes");
    settings.bandEnvelopes[1].amount = std::numeric_limits<float>::quiet_NaN();
    check(voice.offsets(settings, input, 48000, 0, false, 2)[1] == 12,
          "nonfinite parameters cannot poison output");
}

void envelopeSpanInvariance() {
    FilterMotionInput input;
    FilterMotionVoice whole, split;
    FilterMotionSettings settings;
    settings.envelope = { true, 12, 5.3f, 0.9f, 18.1f, 40, 17.3f };
    input.midi(0x90, 48, 90);
    const auto single = whole.offsets(settings, input, 44100, 713, false, 1)[0];
    float fragmented = 0;
    for (int n : { 15, 222, 1, 185, 290 })
        fragmented = split.offsets(settings, input, 44100, n, false, 1)[0];
    check(near(single, fragmented), "irregular spans match one span across attack, hold and decay");
    input.midi(0x80, 48, 0);
    const auto release = whole.offsets(settings, input, 44100, 409, false, 1)[0];
    for (int n : { 1, 128, 280 })
        fragmented = split.offsets(settings, input, 44100, n, false, 1)[0];
    check(near(release, fragmented), "irregular spans match one span during release");
    settings.envelope.release = 1;
    check(split.offsets(settings, input, 44100, 0, false, 1)[0] == 0,
          "shortened release respects elapsed time");
}

void audioPitch() {
    FilterMotionInput input;
    FilterMotionVoice voice;
    FilterMotionSettings settings;
    settings.keytrack = settings.track.enabled = true;
    settings.envelope = { true, 4, 0, 0, 0, 100, 0 };
    for (const int rate : { 8000, 44100, 48000, 96000, 192000, 384000 }) {
        input.prepare(rate);
        for (const double hz : { 55.0, 146.4, 440.0, 1080.0 }) {
            input.resetPitch();
            check(!input.detectedMidiPitch(), "pitch reset invalidates detection immediately");
            for (int i = 0; i < rate / 8; ++i) {
                const auto phase = 2.0 * std::numbers::pi * hz * i / rate;
                input.feed(float(0.1 + 0.35 * std::sin(phase) + 0.2 * std::sin(2 * phase)));
            }
            const auto pitch = input.detectedMidiPitch();
            const auto expected = 69.0 + 12.0 * std::log2(hz / 440.0);
            if (!pitch || !near(*pitch, expected, 0.6))
                std::cerr << "Pitch at " << rate << " Hz, tone " << hz << " Hz: " << pitch.value_or(-1) << '\n';
            check(pitch && near(*pitch, expected, 0.6), "fractional mono pitch at supported sample rate");
        }
    }

    voice.reset();
    const auto tick = [&] { return voice.offsets(settings, input, 384000, 0, true, 1, 1080)[0]; };
    check(tick() == 0, "optional audio source is ignored while disabled");
    settings.audioPitch = true;
    const auto detectedShift = tick();
    check(near(detectedShift, 4.0, 0.6), "valid audio pitch opens envelope gate");
    input.midi(0x90, 81, 100);
    check(near(tick(), 4 + 12 * std::log2(880.0 / 1080.0)), "held MIDI takes priority over audio pitch");
    input.midi(0x80, 81, 100);
    check(near(tick(), detectedShift), "audio fallback takes over when MIDI gate closes");
    for (int i = 0; i < 384000 / 10; ++i)
        input.feed(i == 0 ? std::numeric_limits<float>::infinity() : 0.0f);
    check(!input.detectedMidiPitch() && near(tick(), detectedShift - 4.0),
          "silence invalidates pitch, releases audio gate and holds last shift");

    std::uint32_t noise = 1;
    for (int i = 0; i < 384000 / 8; ++i) {
        noise = 1664525u * noise + 1013904223u;
        input.feed(float(double(noise) / 2147483648.0 - 1.0));
    }
    check(!input.detectedMidiPitch(), "unpitched noise is rejected");
    input.midi(0x90, 61, 100);
    input.resetPitch();
    check(input.gate() && input.mostRecentNote() == 61, "pitch reset preserves held MIDI keys");
}
void restrictedPitch() {
    for (double rate : {44100., 48000., 96000.}) {
        FilterMotionInput input;
        input.prepare(rate);
        for (int i = 0; i < int(rate / 5); ++i)
            input.feed(float(.2 * std::sin(2 * std::numbers::pi * 200 * i / rate)), true);
        check(near(input.detectedPitchHz(180, 220).value_or(0), 200, 1), "in-range fundamental");
        check(!input.detectedPitchHz(80, 120), "repeated period cannot qualify as a lower pitch");
        check(!input.detectedPitchHz(300, 500), "out-of-range pitch must fall back");
        check(!input.detectedPitchHz(400, 100), "invalid range rejects pitch");
        check(near(input.detectedPitchHz(50, 1200).value_or(0), 200, 1), "full range preserves global pitch");
        input.resetPitch();
        check(!input.detectedPitchHz(180, 220), "reset clears candidate history");
    }
}
} // namespace

int main() {
    midiAndTracking();
    envelopeStages();
    envelopeSpanInvariance();
    audioPitch();
    restrictedPitch();
    if (failures == 0)
        std::cout << "FilterMotion tests passed\n";
    return failures != 0;
}
