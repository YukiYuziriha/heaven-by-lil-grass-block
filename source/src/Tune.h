#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace heaven {

// Monophonic, chromatic, fixed A440. One instance per independent take.
class Tune {
public:
    void prepare(int sampleRate) {
        *this = Tune{};
        rate = sampleRate;
        stride = std::max(1, rate / 6000);
        hop = rate / 400;
    }

    int latency() const { return rate * 10 / 1000; }

    float process(float input, float milliseconds, float holdCents = 20) {
        audio[pos & mask] = input;
        sum += input;
        if (++count == stride) {
            history[++last & 255] = sum / stride;
            sum = 0;
            count = 0;
        }
        if (--untilUpdate <= 0) {
            detect(holdCents);
            untilUpdate = hop;
        }
        milliseconds = std::clamp(milliseconds, 0.f, 400.f);
        if (milliseconds != previous) {
            previous = milliseconds;
            alpha = milliseconds <= 0 ? 1 : -std::expm1(-1000.f / (rate * milliseconds));
        }
        speed += alpha * (target - speed);
        // Keep the tap centred by splicing one period at a time.
        offset -= speed;
        if (!fade && note < 0 && std::abs(offset) > .01f) {
            jump = offset;
            fade = hop;
        } else if (!fade && std::abs(offset) > period * .5f) {
            jump = std::copysign(period, offset);
            fade = hop;
        }
        float y = read(offset);
        if (fade) {
            float t = 1.f - float(fade) / hop;
            y += t * t * (3 - 2 * t) * (read(offset - jump) - y);
            if (!--fade) offset -= jump;
        }
        ++pos;
        return y;
    }

private:
    static constexpr unsigned mask = 8191;
    std::array<float, mask+1> audio{};
    std::array<float, 256> history{};
    unsigned pos = 0, last = 0;
    int rate = 48000, stride = 8, count = 0, hop = 120, untilUpdate = 0;
    int crossing = 0;
    int note = -1, fade = 0;
    float sum = 0, offset = 0, jump = 0, period = 200;
    float target = 0, speed = 0, alpha = 1, previous = -1;

    float read(float extra) const {
        float delay = latency() + extra;
        unsigned i = unsigned(delay);
        float t = delay - i;
        auto at = [&](int j) { return audio[(pos - i - j) & mask]; };
        const float a = at(-1), b = at(0), c = at(1), d = at(2);
        return b + .5f*t*(c-a+t*(2*a-5*b+4*c-d+t*(3*(b-c)+d-a)));
    }

    void detect(float hold) {
        // Normalized squared difference on a decimated copy.
        float cost[100]{};
        int best = 0;
        for (int lag = 5; lag < 96; ++lag) {
            float diff = 0, energy = 0;
            for (int i = 0; i < 80; ++i) {
                float a = history[(last-i)&255], b = history[(last-i-lag)&255];
                diff += (a-b)*(a-b);
                energy += a*a+b*b;
            }
            cost[lag] = (diff+1.e-7f)/(energy+1.e-7f);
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
            speed = 0;
            return;
        }
        float l = cost[best-1], m = cost[best], r = cost[best+1];
        period = stride * (best + .5f*(l-r)/std::max(1.e-9f, l+r-2*m));
        float pitch = 69 + 12*std::log2(rate/(440.f*period));
        // Brief crossings get more hysteresis than sustained slides.
        float distance = std::abs(note-pitch);
        crossing = distance > .5f ? std::min(6, crossing+1) : 0;
        float margin = std::clamp(hold, 0.f, 45.f) * .01f;
        margin += (std::min(.05f, margin) - margin) * (crossing / 6.f);
        if (distance > .5f + margin) {
            note = int(std::round(pitch));
            crossing = 0;
        }
        target = std::exp2((note-pitch)/12.f) - 1;
    }
};

} // namespace heaven
