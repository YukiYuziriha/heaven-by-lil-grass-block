#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace heaven {

struct TuneSettings {
    float retuneMs = 0, holdCents = 20;
    float amount = 100, flex = 0, humanize = 0; // percent
    float referenceHz = 440, transpose = 0;
    unsigned notes = 0xfff; // absolute pitch classes, bit 0 = C
    float impact = 0, tailMs = 30; // extra cents on note changes, decay time
};

// Monophonic. One instance per independent take.
class Tune {
public:
    void prepare(int sampleRate) {
        *this = Tune{};
        rate = sampleRate;
        stride = std::max(1, rate / 6000);
        hop = std::max(1, int(std::round(rate / 400.f)));
        splice = rate / 500;
    }

    int latency() const { return rate * 10 / 1000; }

    float process(float input, float milliseconds, float holdCents = 20) {
        return process(input, TuneSettings{milliseconds, holdCents});
    }

    float process(float input, const TuneSettings& settings) {
        return processStereo(input, input, settings)[0];
    }

    float detectedPitch() const noexcept { return note < 0 ? 0.f : lastPitch; }
    float ratio() const noexcept { return 1.f + speed; }
    bool detectsNextSample() const noexcept { return untilUpdate <= 1; }

    std::array<float, 2> processStereo(float left, float right, const TuneSettings& settings) noexcept {
        audio[pos & mask] = {left, right};
        const float input = .5f * (left + right);
        sum += input;
        if (++count == stride) {
            const unsigned index = ++last & 255;
            history[index] = history[index + 256] = sum / stride;
            silent = sum == 0 ? std::min(silent + 1, 175) : 0;
            sum = 0;
            count = 0;
        }
        if (--untilUpdate <= 0) {
            detect(settings);
            step = (target - ramp) / hop;
            untilUpdate = hop;
        }
        float milliseconds = std::clamp(settings.retuneMs, 0.f, 400.f) * relax;
        if (milliseconds != previous) {
            previous = milliseconds;
            alpha = milliseconds <= 0 ? 1 : -std::expm1(-1000.f / (rate * milliseconds));
        }
        ramp += step;
        speed += alpha * (ramp - speed);
        // Keep one period of travel with a small advance at the wrap point.
        // Shorten the splice when large shifts consume a cycle in under 2 ms.
        offset -= speed;
        const float advance = rate * .0005f;
        if (!fade && note < 0 && std::abs(offset) > .01f) {
            jump = offset;
            fade = fadeSize = splice;
        } else if (!fade && ((speed > 0 && offset < -advance) ||
                             (speed < 0 && offset > period - advance))) {
            jump = std::copysign(period, offset);
            fade = fadeSize = std::min(splice, int(.75f * period / std::max(.01f, std::abs(speed))));
        }
        auto y = read(offset);
        if (fade) {
            float t = 1.f - float(fade) / fadeSize;
            const auto next = read(offset - jump);
            for (unsigned c = 0; c < 2; ++c) y[c] += t * (next[c] - y[c]);
            if (!--fade) offset -= jump;
        }
        ++pos;
        return y;
    }

private:
    static constexpr unsigned mask = 8191;
    std::array<std::array<float, 2>, mask+1> audio{};
    // Mirrored ring keeps every candidate window contiguous across wraparound.
    std::array<float, 512> history{};
    int silent = 175;
    unsigned pos = 0, last = 0;
    int rate = 48000, stride = 8, count = 0, hop = 120, untilUpdate = 0;
    int splice = 96, fadeSize = 96, held = 0;
    float relax = 1, accent = 0;
    int crossing = 0;
    float lastPitch = 0, motion = 0, variation = 0;
    int note = -1, fade = 0;
    float sum = 0, offset = 0, jump = 0, period = 200;
    float ramp = 0, step = 0;
    float target = 0, speed = 0, alpha = 1, previous = -1;

    std::array<float, 2> read(float extra) const {
        float delay = std::clamp(latency() + extra, 2.f, float(mask-2));
        unsigned i = unsigned(delay);
        float t = delay - i;
        auto sample = [&](unsigned channel) {
            auto at = [&](int j) { return audio[(pos - i - j) & mask][channel]; };
            const float a = at(-1), b = at(0), c = at(1), d = at(2);
            return b + .5f*t*(c-a+t*(2*a-5*b+4*c-d+t*(3*(b-c)+d-a)));
        };
        return {sample(0), sample(1)};
    }

    void detect(const TuneSettings& s) {
        // Normalized squared difference on a decimated copy.
        float cost[100]{};
        int best = 0;
        const float* newest = history.data() + 256 + (last & 255);
        for (int lag = 5; silent < 175 && lag < 96; ++lag) {
#if defined(_M_X64) || defined(__SSE2__)
            // Four adjacent lags in parallel, preserving the scalar addition
            // order within each lag and the original early-exit decision.
            if ((lag & 3) == 1) {
                auto diff = _mm_setzero_ps(), energy = _mm_setzero_ps();
                for (int i = 0; i < 80; ++i) {
                    const auto a = _mm_set1_ps(newest[-i]);
                    const auto b = _mm_loadu_ps(newest - i - lag - 3);
                    const auto d = _mm_sub_ps(a, b);
                    diff = _mm_add_ps(diff, _mm_mul_ps(d, d));
                    energy = _mm_add_ps(energy, _mm_add_ps(_mm_mul_ps(a, a), _mm_mul_ps(b, b)));
                }
                const auto eps = _mm_set1_ps(1.e-7f);
                const auto c = _mm_div_ps(_mm_add_ps(diff, eps), _mm_add_ps(energy, eps));
                _mm_storeu_ps(cost + lag, _mm_shuffle_ps(c, c, _MM_SHUFFLE(0, 1, 2, 3)));
            }
#else
            float diff = 0, energy = 0;
            for (int i = 0; i < 80; ++i) {
                float a = newest[-i], b = newest[-i-lag];
                diff += (a-b)*(a-b);
                energy += a*a+b*b;
            }
            cost[lag] = (diff+1.e-7f)/(energy+1.e-7f);
#endif
            int k = lag-1;
            if (k >= 6 && cost[k] < cost[k-1] && cost[k] <= cost[lag]
                && cost[k] < (best ? .65f*cost[best] : .32f)) {
                best = k;
                if (cost[k] < .08f) break;
            }
        }
        if (!best) {
            note = -1;
            crossing = 0;
            target = 0;
            speed = ramp = accent = 0;
            lastPitch = motion = variation = 0;
            held = 0;
            relax = 1;
            return;
        }
        float l = cost[best-1], m = cost[best], r = cost[best+1];
        period = stride * (best + .5f*(l-r)/std::max(1.e-9f, l+r-2*m));
        float pitch = 69 + 12*std::log2(rate/(std::clamp(s.referenceHz, 400.f, 480.f)*period));
        unsigned allowed = s.notes & 0xfff;
        if (!allowed) allowed = 0xfff;
        auto enabled = [allowed](int n) { return (allowed & (1u << (n % 12))) != 0; };
        int nearest = int(std::round(pitch));
        if (!enabled(nearest)) {
            int low = nearest, high = nearest;
            while (!enabled(--low)) {}
            while (!enabled(++high)) {}
            nearest = pitch-low < high-pitch ? low : high;
        }

        // Distance past the midpoint between the current and proposed notes.
        float beyond = .5f * (std::abs(note-pitch) - std::abs(nearest-pitch));
        crossing = beyond > 0 ? std::min(6, crossing+1) : 0;
        float margin = std::clamp(s.holdCents, 0.f, 45.f) * .01f;
        margin += (std::min(.05f, margin) - margin) * (crossing / 6.f);
        // Keep the requested margin through a deliberate, steady glide.
        float delta = lastPitch ? pitch-lastPitch : 0;
        lastPitch = pitch;
        motion += .25f*(delta-motion);
        variation += .25f*(std::abs(delta-motion)-variation);
        if (variation < .01f && std::abs(motion) > .009f)
            margin = std::abs(motion) > .085f ? 0.f : std::clamp(s.holdCents, 0.f, 45.f)*.01f;
        if (note < 0 || !enabled(note) || beyond > margin) {
            if (note >= 0)
                accent = std::copysign(std::clamp(s.impact, 0.f, 200.f)*.01f, float(nearest-note));
            note = nearest;
            crossing = held = 0;
        }
        held = std::min(rate, held+hop);
        float sustain = std::clamp((float(held)/rate - .12f)/.2f, 0.f, 1.f);
        relax = 1 + 3*sustain*std::clamp(s.humanize, 0.f, 100.f)*.01f;

        float error = note-pitch;
        float strength = std::clamp(s.amount, 0.f, 100.f)*.01f;
        if (s.flex > 0) {
            float edge = .55f - .0045f*std::min(s.flex, 100.f);
            strength *= std::clamp(.5f + (edge-std::abs(error))*10, 0.f, 1.f);
        }
        float shift = (error+accent)*strength + std::clamp(s.transpose, -12.f, 12.f);
        target = std::exp2(shift/12.f) - 1;
        if (accent != 0)
            accent *= std::exp(-1000.f*hop/(rate*std::clamp(s.tailMs, 3.f, 200.f)));
    }
};

} // namespace heaven
