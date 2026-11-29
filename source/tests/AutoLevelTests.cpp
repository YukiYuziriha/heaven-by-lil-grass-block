#include "AutoLevel.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>

#include <numbers>
#include <string_view>
#include <vector>

namespace {
using vocalstack::AutoLevel;
using vocalstack::AutoLevelSettings;
using vocalstack::AutoLevelStatus;
constexpr int rate = 48000;
int failures = 0;

void check(bool ok, std::string_view name) {
    if (!ok) { std::cerr << "FAIL: " << name << '\n'; ++failures; }
}

bool near(double actual, double expected, double tolerance) {
    return std::abs(actual - expected) <= tolerance;
}

double db(double amplitude) { return 20 * std::log10(amplitude); }

// 200 Hz gives whole cycles in each nominal 10 ms detector bin.
float tone(int sample, double rmsDb, int hz = rate) {
    return float(std::numbers::sqrt2 * std::pow(10., rmsDb / 20.) *
                 std::sin(2 * std::numbers::pi * 200 * (sample % hz) / hz));
}

struct Meter {
    double power = 0;
    float peak = 0;
    int count = 0;
    void add(float sample) {
        power += double(sample) * sample;
        peak = std::max(peak, std::abs(sample));
        ++count;
    }
    double rmsDb() const { return 10 * std::log10(power / count); }
    double peakDb() const { return db(peak); }
};

void feed(AutoLevel& dsp, double rmsDb, int samples) {
    for (int i = 0; i < samples; ++i) {
        const float x = tone(i, rmsDb);
        dsp.process(x, x);
    }
}

void steady() {
    for (float tolerance : {0.f, 1.f}) {
        for (double inputDb : {-24., -12., -18.5}) {
            AutoLevel dsp;
            dsp.prepare(rate);
            AutoLevelSettings settings;
            settings.toleranceDb = tolerance;
            dsp.setSettings(settings);
            const double error = settings.targetDb - inputDb;
            const double expected = std::copysign(std::max(0., std::abs(error) - tolerance), error);
            Meter output;
            double lastOutsideMs = 0, overshoot = 0;
            for (int i = 0; i < 12 * rate; ++i) {
                const float x = tone(i, inputDb);
                const auto y = dsp.process(x, x);
                const double correction = dsp.snapshot().correctionDb;
                const double ms = (i + 1) * 1000. / rate;
                if (std::abs(correction - expected) > .2) lastOutsideMs = ms;

                overshoot = std::max(overshoot, std::copysign(1., expected) * (correction - expected));
                if (i >= 11 * rate) output.add(y[0]);
            }
            std::cout << "steady in=" << inputDb << " tol=" << tolerance << " out=" << output.rmsDb()
                      << " correction=" << dsp.snapshot().correctionDb << " last_outside_0.2db_ms=" << lastOutsideMs
                      << " overshoot_db=" << overshoot << '\n';
            check(near(output.rmsDb(), inputDb + expected, .06), "steady RMS and soft tolerance");
            check(lastOutsideMs < 6000 && overshoot < .05, "steady correction settles monotonically");
            if (expected == 0) check(dsp.snapshot().status == AutoLevelStatus::withinTarget, "deadband status");
        }
    }
}

void stereoAndReset() {
    AutoLevel mono, antiPhase, leftOnly;
    for (auto* dsp : {&mono, &antiPhase, &leftOnly}) dsp->prepare(rate);
    double linkError = 0;
    Meter monoOut, singleOut;
    for (int i = 0; i < rate * 12; ++i) {
        const float x = tone(i, -15);
        const auto a = mono.process(x, x);
        const auto b = antiPhase.process(x, -x);
        const auto c = leftOnly.process(x, 0);
        linkError = std::max(linkError, double(std::abs(a[0] - b[0]) + std::abs(b[0] + b[1]) + std::abs(c[1])));
        if (i >= 11 * rate) { monoOut.add(a[0]); singleOut.add(c[0]); }
    }
    check(linkError == 0, "same gain in both channels; phase and inactive channel preserved");
    check(near(monoOut.rmsDb(), -17, .06) && near(singleOut.rmsDb(), -15, .06), "channel-mean power and independent state");
    mono.reset();
    const auto y = mono.process(.2f, -.1f);
    check(y[0] == .2f && y[1] == -.1f && mono.snapshot().correctionDb == 0 &&
          mono.snapshot().status == AutoLevelStatus::waiting, "reset is neutral, with no added latency");
    const auto invalid = mono.process(std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN());
    check(invalid[0] == 0 && invalid[1] == 0, "sanitizes non-finite input");
}

void silenceDecayAndPlosive() {
    AutoLevel dsp;
    dsp.prepare(rate);
    feed(dsp, -70, rate);
    check(dsp.snapshot().correctionDb == 0 && dsp.snapshot().status == AutoLevelStatus::silence, "room tone cannot arm rider");
    AutoLevelSettings settings;
    settings.manualActivity = true;
    settings.activityThresholdDb = -80;
    dsp.setSettings(settings);
    feed(dsp, -70, 12 * rate);
    check(near(dsp.snapshot().correctionDb, 6, .06), "manual activity threshold and boost cap");
    dsp.setSettings({});
    dsp.reset();
    feed(dsp, -24, 12 * rate);
    const float boost = dsp.snapshot().correctionDb;
    const auto click = dsp.process(.9f, -.9f);
    float minGain = boost;
    for (int i = 1; i < rate; ++i) {
        const float x = tone(i, -24);
        dsp.process(x, x);
        minGain = std::min(minGain, dsp.snapshot().correctionDb);
    }
    std::cout << "plosive peak_in=" << db(.9) << " peak_out=" << db(click[0])
              << " correction_dip=" << boost - minGain << '\n';
    check(click[0] > 1 && near(db(click[0] / .9f), boost, .001), "unexpected peak is not clamped or delayed");
    check(boost - minGain < .75f, "one click does not cause a lasting correction swing");
    // Deliberately straddle a bin boundary with a short, high-energy plosive.
    minGain = dsp.snapshot().correctionDb;
    for (int i = 0; i < rate; ++i) {
        const float x = i >= 420 && i < 660 ? tone(i, -5) : tone(i, -24);
        dsp.process(x, x);
        minGain = std::min(minGain, dsp.snapshot().correctionDb);
    }
    std::cout << "5ms burst correction_dip=" << boost - minGain << '\n';
    check(boost - minGain < .75f, "short plosive across detector bins doesn't duck the following tone");
    const float beforeGap = dsp.snapshot().correctionDb;
    settings = {};
    settings.averageMs = 10000;
    dsp.setSettings(settings);
    bool silent = true;
    for (int i = 0; i < rate * 3 / 10; ++i) {
        const auto y = dsp.process(0, 0);
        silent &= y[0] == 0 && y[1] == 0;
    }
    check(silent && near(dsp.snapshot().correctionDb, beforeGap, .05) &&
          dsp.snapshot().status == AutoLevelStatus::holding, "short literal silence holds correction and outputs zero");
    bool roomTonePasses = true;
    for (int i = 0; i < 27 * rate / 10; ++i) {
        const float x = tone(i, -70);
        const auto y = dsp.process(x, x);
        roomTonePasses &= x == 0 || (std::isfinite(y[0]) && y[0] != 0);
    }
    std::cout << "3s gap correction=" << dsp.snapshot().correctionDb << '\n';
    check(roomTonePasses && dsp.snapshot().correctionDb < .25 && dsp.snapshot().status == AutoLevelStatus::silence,
          "prolonged quiet retires boost without gating room tone");
    feed(dsp, -17.5, 7 * rate / 10);
    check(std::abs(dsp.snapshot().correctionDb) < .15 && dsp.snapshot().status == AutoLevelStatus::withinTarget,
          "long gap reacquires from fresh audio even with a long averaging window");

    dsp.setSettings({});
    dsp.reset();
    feed(dsp, -12, 12 * rate);
    const float beforeDecay = dsp.snapshot().correctionDb;
    float highest = beforeDecay;
    bool tailPasses = true;
    for (int i = 0; i < 3 * rate; ++i) {
        const float x = tone(i, -12 - 18. * i / rate);
        const auto y = dsp.process(x, x);
        highest = std::max(highest, dsp.snapshot().correctionDb);
        tailPasses &= x == 0 || (std::isfinite(y[0]) && y[0] != 0);
    }
    std::cout << "decay max correction rise=" << highest - beforeDecay << '\n';
    check(tailPasses && highest - beforeDecay < .55f, "decaying vocal tail stays audible without releasing the cut");
}

void sustainedHeadroom() {
    AutoLevel dsp;
    dsp.prepare(rate);
    feed(dsp, -24, 12 * rate);
    // Tall recurring crests, but RMS well below target. Right-channel peaks
    // must restrict the same boost used on the quiet left channel.
    for (int i = 0; i < 7 * rate; ++i) {
        const float x = tone(i, -24);
        dsp.process(x, i % (rate / 100) == 0 ? .75f : x);
    }
    const float correction = dsp.snapshot().correctionDb;
    std::cout << "recurring crest correction=" << correction << '\n';
    check(near(correction, -2 - db(.75), .06) && dsp.snapshot().status == AutoLevelStatus::limited,
          "sustained linked peaks restrict requested boost without peak limiting");
}

void loudReturn(int gapMs) {
    AutoLevel dsp;
    dsp.prepare(rate);
    feed(dsp, -24, 12 * rate);
    feed(dsp, -120, gapMs * rate / 1000);
    const float carried = dsp.snapshot().correctionDb;
    Meter dry, wet, first100, finalSecond;
    double underOneMs = -1, lastAboveOneMs = 0, lastOutsideCutMs = 0;
    float previous = carried, maxGainStep = 0;
    for (int i = 0; i < 10 * rate; ++i) {
        const float x = tone(i, -12);
        const auto y = dsp.process(x, x);
        const float correction = dsp.snapshot().correctionDb;
        const double ms = (i + 1) * 1000. / rate;
        if (correction > 1) lastAboveOneMs = ms;
        else if (underOneMs < 0) underOneMs = ms;
        if (!near(correction, -5, .25)) lastOutsideCutMs = ms;
        maxGainStep = std::max(maxGainStep, std::abs(correction - previous));
        previous = correction;
        dry.add(x);
        wet.add(y[0]);
        if (i < rate / 10) first100.add(y[0]);
        if (i >= 9 * rate) finalSecond.add(y[0]);
    }
    std::cout << "return gap_ms=" << gapMs << " carry_db=" << carried << " in_rms=" << dry.rmsDb()
              << " in_peak=" << dry.peakDb() << " out_peak=" << wet.peakDb()
              << " first100_rms=" << first100.rmsDb() << " below_1db_ms=" << underOneMs
              << " last_outside_0.25db_cut_ms=" << lastOutsideCutMs << " final_rms=" << finalSecond.rmsDb()
              << " max_step_millidb=" << maxGainStep * 1000 << '\n';
    check(near(carried, 5, .06) && near(wet.peakDb() - dry.peakDb(), carried, .03), "first loud peak still carries previous boost");
    check(underOneMs >= 40 && lastAboveOneMs < 250 && maxGainStep < .002,
          "sustained loud return sheds boost promptly and smoothly, not on the first transient");
    check(lastOutsideCutMs < 6500 && near(finalSecond.rmsDb(), -17, .07), "loud return converges to normal RMS correction");
}

void automation() {
    AutoLevel dsp;
    dsp.prepare(rate);
    AutoLevelSettings p;
    feed(dsp, -24, rate * 12);
    const float before = dsp.snapshot().correctionDb;
    p.amount = 0;
    p.outputTrimDb = 3;
    dsp.setSettings(p);
    const auto first = dsp.process(.05f, .05f);
    check(near(db(first[0] / .05f), before, .01), "amount and output trim changes are smoothed");
    feed(dsp, -24, 12 * rate);
    const auto trimmed = dsp.process(.05f, .05f);
    check(near(dsp.snapshot().correctionDb, 0, .01) && near(db(trimmed[0] / .05f), 3, .01), "zero amount leaves output trim independent");
    p.amount = 50;
    p.targetDb = -30;
    p.responseMs = 100;
    p.averageMs = 250;
    p.maxCutDb = 2;
    dsp.setSettings(p);
    feed(dsp, -24, 2 * rate);
    check(near(dsp.snapshot().correctionDb, -2, .01) && dsp.snapshot().status == AutoLevelStatus::limited, "target automation and max cut");
    p.averageMs = 10000;
    p.maxCutDb = 12;
    dsp.setSettings(p);
    feed(dsp, -24, 2 * rate);
    check(near(dsp.snapshot().correctionDb, -2.5, .01), "amount scaling and window expansion");
    p.responseMs = std::numeric_limits<float>::quiet_NaN();
    p.targetDb = std::numeric_limits<float>::infinity();
    dsp.setSettings(p);
    feed(dsp, -24, rate * 12);
    check(near(dsp.snapshot().correctionDb, 2.5, .03), "invalid automation values fall back safely");
}

std::array<double, 4> render(int hz, bool irregular) {
    AutoLevel dsp;
    dsp.prepare(hz);
    const std::array<int, 7> blocks{1, 17, 511, 64, 3, 1001, 128};
    std::array<double, 4> result{};
    int frame = 0;
    for (int segment = 0; segment < 4; ++segment) {
        AutoLevelSettings p;
        p.targetDb = segment < 2 ? -18.f : -20.f;
        p.averageMs = segment == 2 ? 250.f : 3750.f;
        p.responseMs = segment == 3 ? 700.f : 1000.f;
        for (int end = frame + 3 * hz, block = 0; frame < end; ++block) {
            dsp.setSettings(p);
            const int stop = std::min(end, frame + (irregular ? blocks[block % blocks.size()] : 256));
            for (; frame < stop; ++frame) {
                const float x = tone(frame, segment < 2 ? -24 : -12, hz);
                const auto y = dsp.process(x, x * -.75f);
                result[segment] += double(y[0]) * y[0];
            }
        }
        result[segment] = 10 * std::log10(result[segment] / (3 * hz));
    }
    return result;
}

void blockAndRate() {
    const auto reference = render(rate, false);
    for (int hz : {44100, 48000, 96000}) {
        const auto a = render(hz, false), b = render(hz, true);
        check(a == b, "irregular and fixed blocks render identically at the same automation positions");
        for (std::size_t i = 0; i < a.size(); ++i)
            check(near(a[i], reference[i], .025), "sample-rate-equivalent automated RMS");
    }
}

void benchmark() {
    constexpr int block = 256, blocks = 1500;
    constexpr double audioSeconds = double(block * blocks) / rate;
    std::array<float, 480> signal{};
    for (int i = 0; i < int(signal.size()); ++i) signal[i] = tone(i, -24);
    std::cout << "DSP only, single thread, 48 kHz stereo, 256-sample blocks; median of 5 runs\n";
    for (int count : {1, 10, 32}) {
        std::vector<AutoLevel> instances(count);
        for (auto& dsp : instances) { dsp.prepare(rate); feed(dsp, -24, rate); }
        std::array<double, 5> times{};
        double checksum = 0;
        for (auto& seconds : times) {
            const auto start = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b) {
                for (int n = 0; n < count; ++n) {
                    int phase = (b * block + n * 13) % int(signal.size());
                    const float scale = b / 94 % 2 ? 3.f : 1.f;
                    for (int i = 0; i < block; ++i) {
                        const float x = signal[phase] * scale;
                        const auto y = instances[n].process(x, x * -.8f);
                        checksum += std::abs(y[0]) + std::abs(y[1]);
                        if (++phase == int(signal.size())) phase = 0;
                    }
                }
            }
            seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        }
        std::sort(times.begin(), times.end());
        const double seconds = times[times.size() / 2];
        std::cout << count << " instances: " << seconds * 1000 << " ms / " << audioSeconds
                  << " s audio, " << seconds * 100 / audioSeconds << "% of one realtime thread, "
                  << seconds * 1.e9 / (blocks * block * count) << " ns/stereo frame/instance, checksum=" << checksum << '\n';
    }
}
}

int main(int argc, char** argv) {
    std::cout << std::fixed << std::setprecision(3);
    if (argc == 2 && std::string_view(argv[1]) == "--benchmark") {
        benchmark();
        return EXIT_SUCCESS;
    }
    steady();
    stereoAndReset();
    silenceDecayAndPlosive();
    sustainedHeadroom();
    loudReturn(0);
    loudReturn(300);
    automation();
    blockAndRate();
    std::cout << failures << " Auto Level DSP failures\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
