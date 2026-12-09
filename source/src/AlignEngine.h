#pragma once
// C++ port of the VoxSync alignment engine (default "Tightest Timing" path:
// analysis -> banded DTW -> time map -> WSOLA render -> soft limiter).
// Mirrors the Rust reference line by line so output can be compared with it.
// Pure C++17, no JUCE, no allocation-free guarantees: run it on a worker thread.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <vector>

namespace heaven::align
{
constexpr int kBands = 24;
using Feature = std::array<float, kBands + 1>;

struct Settings
{
    float maxTimeShiftSeconds = 5.0f;
    bool smartAlign = true;
    unsigned renderQuality = 10;
    bool softLimiting = true;
};

struct Analysis
{
    size_t hop = 0;
    std::vector<Feature> feats;
    std::vector<float> db;
    std::vector<bool> silent;
};

struct Result
{
    std::vector<float> output;
    std::vector<float> map;
    std::vector<bool> guideSilent;
    size_t hop = 0;
};

namespace detail
{
inline size_t nextPow2(size_t v) { size_t p = 1; while (p < v) p <<= 1; return p; }

inline std::vector<float> hann(size_t n)
{
    std::vector<float> w(n);
    const float pi = 3.14159265358979323846f;
    for (size_t i = 0; i < n; ++i)
        w[i] = 0.5f - 0.5f * std::cos(2.0f * pi * (float) i / (float) n);
    return w;
}

// iterative radix-2 complex FFT, forward, in place
inline void fft(std::vector<std::complex<float>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = -2.0 * 3.14159265358979323846 / (double) len;
        std::vector<std::complex<float>> tw(len / 2);
        for (size_t k = 0; k < len / 2; ++k)
            tw[k] = { (float) std::cos(ang * (double) k), (float) std::sin(ang * (double) k) };
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = a[i + k];
                const auto v = a[i + k + len / 2] * tw[k];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
    }
}
} // namespace detail

inline size_t hopFor(unsigned sr) { return std::max<size_t>(sr / 100, 1); }

inline Analysis analyze(const std::vector<float>& x, unsigned sr)
{
    using namespace detail;
    Analysis out;
    const size_t hop = hopFor(sr);
    const size_t winLen = std::max<size_t>(nextPow2((size_t) ((float) sr * 0.046f)), 256);
    const auto win = hann(winLen);
    const size_t frames = x.size() / hop + 1;
    auto mel = [](float f) { return 2595.0f * std::log10(1.0f + f / 700.0f); };
    auto imel = [](float m) { return 700.0f * (std::pow(10.0f, m / 2595.0f) - 1.0f); };
    const float fmax = std::min((float) sr / 2.0f, 8000.0f);
    const float m0 = mel(80.0f), m1 = mel(fmax);
    std::vector<float> edges(kBands + 2);
    for (int k = 0; k < kBands + 2; ++k)
        edges[(size_t) k] = imel(m0 + (m1 - m0) * (float) k / (float) (kBands + 1));
    const float binHz = (float) sr / (float) winLen;

    std::vector<std::complex<float>> buf(winLen);
    std::vector<float> mag(winLen / 2);
    out.hop = hop;
    out.feats.reserve(frames);
    out.db.reserve(frames);
    for (size_t f = 0; f < frames; ++f)
    {
        const std::ptrdiff_t start = (std::ptrdiff_t) (f * hop) - (std::ptrdiff_t) winLen / 2;
        float energy = 0.0f;
        for (size_t i = 0; i < winLen; ++i)
        {
            const std::ptrdiff_t k = start + (std::ptrdiff_t) i;
            const float s = (k >= 0 && (size_t) k < x.size()) ? x[(size_t) k] : 0.0f;
            energy += s * s;
            buf[i] = { s * win[i], 0.0f };
        }
        fft(buf);
        for (size_t i = 0; i < winLen / 2; ++i)
            mag[i] = std::hypot(buf[i].real(), buf[i].imag());
        Feature v {};
        for (int b = 0; b < kBands; ++b)
        {
            const float lo = edges[(size_t) b], mid = edges[(size_t) b + 1], hi = edges[(size_t) b + 2];
            float acc = 0.0f;
            const size_t i0 = (size_t) (lo / binHz);
            const size_t i1 = std::min((size_t) (hi / binHz) + 1, winLen / 2);
            for (size_t i = i0; i < i1; ++i)
            {
                const float fr = (float) i * binHz;
                const float w = fr < mid ? (fr - lo) / (mid - lo) : (hi - fr) / (hi - mid);
                if (w > 0.0f) acc += w * mag[i] * mag[i];
            }
            v[(size_t) b] = std::log(acc + 1e-9f);
        }
        float sum = 0.0f;
        for (int b = 0; b < kBands; ++b) sum += v[(size_t) b];
        const float mean = sum / (float) kBands;
        for (int b = 0; b < kBands; ++b) v[(size_t) b] -= mean;
        out.db.push_back(10.0f * std::log10(energy / (float) winLen + 1e-12f));
        out.feats.push_back(v);
    }
    float peak = -200.0f;
    for (float d : out.db) peak = std::max(peak, d);
    out.silent.resize(frames);
    for (size_t f = 0; f < frames; ++f) out.silent[f] = out.db[f] < peak + (-50.0f);
    for (size_t f = 0; f < frames; ++f)
    {
        auto& v = out.feats[f];
        if (out.silent[f])
        {
            v = {};
            v[kBands] = -6.0f;
        }
        else
        {
            for (int b = 0; b < kBands; ++b) v[(size_t) b] *= 0.5f;
            v[kBands] = std::max((out.db[f] - peak) / 8.0f, -6.0f);
        }
    }
    return out;
}

inline float featureCost(const Feature& a, const Feature& b)
{
    float s = 0.0f;
    for (int k = 0; k <= kBands; ++k) { const float d = a[(size_t) k] - b[(size_t) k]; s += d * d; }
    return std::sqrt(s);
}

// Banded DTW: for every guide frame, the matching dub frame (fractional).
inline bool timeMap(const Analysis& g, const Analysis& d, const Settings& s,
                    std::vector<float>& map, const std::atomic<bool>* cancel = nullptr)
{
    const size_t ng = g.feats.size(), nd = d.feats.size();
    if (ng < 2 || nd < 2)
    {
        map.resize(ng);
        for (size_t j = 0; j < ng; ++j) map[j] = std::min((float) j, (float) nd - 1.0f);
        return true;
    }
    const float ratio = (float) nd / (float) ng;
    const size_t diff = ng > nd ? ng - nd : nd - ng;
    size_t band = std::max<size_t>(std::max<size_t>((size_t) (s.maxTimeShiftSeconds * 100.0f), 10), diff + 10);
    const size_t cap = 40000000 / std::max<size_t>(ng, 1) / 2;
    band = std::min(band, std::max<size_t>(cap, 10));
    const size_t width = 2 * band + 1;
    auto lo = [&](size_t j) { return (std::ptrdiff_t) ((float) j * ratio) - (std::ptrdiff_t) band; };
    const float inf = std::numeric_limits<float>::infinity();
    std::vector<float> prev(width, inf), cur(width, inf);
    std::vector<uint8_t> dir(ng * width, 0);
    for (size_t j = 0; j < ng; ++j)
    {
        if (cancel && j % 64 == 0 && cancel->load(std::memory_order_relaxed)) return false;
        const std::ptrdiff_t l = lo(j);
        const std::ptrdiff_t lp = j > 0 ? lo(j - 1) : 0;
        for (size_t k = 0; k < width; ++k)
        {
            cur[k] = inf;
            std::ptrdiff_t i = l + (std::ptrdiff_t) k;
            if (i < 0 || i >= (std::ptrdiff_t) nd) continue;
            const float c = featureCost(g.feats[j], d.feats[(size_t) i]);
            const bool voiced = !g.silent[j] && !d.silent[(size_t) i];
            const float w = (s.smartAlign && voiced) ? 1.3f : 1.0f;
            if (j == 0 && i == 0) { cur[k] = c; continue; }
            float best = inf;
            uint8_t bd = 0;
            if (j > 0)
            {
                std::ptrdiff_t kp = (i - 1) - lp;
                if (kp >= 0 && (size_t) kp < width && prev[(size_t) kp] + c < best) { best = prev[(size_t) kp] + c; bd = 1; }
                kp = i - lp;
                if (kp >= 0 && (size_t) kp < width && prev[(size_t) kp] + c * w < best) { best = prev[(size_t) kp] + c * w; bd = 2; }
            }
            if (k > 0 && cur[k - 1] + c * w < best) { best = cur[k - 1] + c * w; bd = 3; }
            cur[k] = best;
            dir[j * width + k] = bd;
        }
        std::swap(prev, cur);
    }
    size_t j = ng - 1;
    {
        const std::ptrdiff_t l = lo(j);
        std::ptrdiff_t kk = std::clamp<std::ptrdiff_t>(((std::ptrdiff_t) nd - 1) - l, 0, (std::ptrdiff_t) width - 1);
        size_t k = (size_t) kk;
        if (!std::isfinite(prev[k]))
        {
            std::ptrdiff_t bestDist = std::numeric_limits<std::ptrdiff_t>::max();
            size_t bestK = k;
            bool found = false;
            for (size_t q = 0; q < width; ++q)
                if (std::isfinite(prev[q]))
                {
                    const auto dd = std::abs((std::ptrdiff_t) q - (std::ptrdiff_t) k);
                    if (dd < bestDist) { bestDist = dd; bestK = q; found = true; }
                }
            if (!found) return false;
            k = bestK;
        }
        std::vector<float> sum(ng, 0.0f);
        std::vector<uint32_t> cnt(ng, 0);
        for (;;)
        {
            const std::ptrdiff_t i = lo(j) + (std::ptrdiff_t) k;
            sum[j] += (float) i;
            cnt[j] += 1;
            const uint8_t dd = dir[j * width + k];
            if (dd == 1)
            {
                if (j == 0) break;
                const std::ptrdiff_t ni = i - 1;
                --j;
                k = (size_t) (ni - lo(j));
            }
            else if (dd == 2)
            {
                if (j == 0) break;
                --j;
                k = (size_t) (i - lo(j));
            }
            else if (dd == 3) --k;
            else break;
        }
        map.resize(ng);
        for (size_t q = 0; q < ng; ++q)
            map[q] = cnt[q] > 0 ? sum[q] / (float) cnt[q] : (float) q * ratio;
        // tightness 0 / fewer_edits off: window 1 -> offset smoothing is identity,
        // but the Rust code still rebuilds map[j] = j + (map[j] - j) in f32.
        for (size_t q = 0; q < ng; ++q)
        {
            const float off = map[q] - (float) q;
            map[q] = (float) q + off;
        }
    }
    auto clampf = [](float v, float lo_, float hi_) { return v < lo_ ? lo_ : (v > hi_ ? hi_ : v); };
    map[0] = clampf(map[0], 0.0f, (float) nd - 1.0f);
    for (size_t q = 1; q < ng; ++q)
        map[q] = std::min(clampf(map[q], map[q - 1] + 0.25f, map[q - 1] + 4.0f), (float) nd - 1.0f);
    return true;
}

inline bool wsola(const std::vector<float>& x, const std::vector<float>& map, size_t hop, size_t outLen,
                  unsigned sr, unsigned quality, std::vector<float>& out, const std::atomic<bool>* cancel = nullptr)
{
    using namespace detail;
    const size_t n = std::max<size_t>(nextPow2((size_t) ((float) sr * 0.023f)), 128);
    const size_t hs = n / 2;
    const auto win = hann(n);
    const std::ptrdiff_t tol = (std::ptrdiff_t) (((float) std::max(quality, 1u) * 25.0f) * (float) sr / 44100.0f);
    out.assign(outLen + n, 0.0f);
    auto at = [&](std::ptrdiff_t p) -> float { return (p >= 0 && (size_t) p < x.size()) ? x[(size_t) p] : 0.0f; };
    auto srcPos = [&](size_t t) -> float
    {
        const float f = (float) t / (float) hop;
        const size_t k = (size_t) f;
        if (k + 1 >= map.size())
            return (map.empty() ? 0.0f : map.back()) * (float) hop
                   + std::max(f - (float) (map.size() - 1), 0.0f) * (float) hop;
        const float fr = f - (float) k;
        return (map[k] + (map[k + 1] - map[k]) * fr) * (float) hop;
    };
    bool havePrev = false;
    std::ptrdiff_t prev = 0;
    const size_t frames = outLen / hs + 1;
    for (size_t fi = 0; fi < frames; ++fi)
    {
        if (cancel && fi % 256 == 0 && cancel->load(std::memory_order_relaxed)) return false;
        const size_t t = fi * hs;
        const std::ptrdiff_t p = (std::ptrdiff_t) srcPos(t + n / 2) - (std::ptrdiff_t) n / 2;
        std::ptrdiff_t chosen = p;
        if (havePrev)
        {
            const std::ptrdiff_t nat = prev + (std::ptrdiff_t) hs;
            float eNat = 0.0f;
            for (size_t i = 0; i < n; i += 4) { const float a = at(nat + (std::ptrdiff_t) i); eNat += a * a; }
            if (eNat > 1e-7f)
            {
                float best = std::numeric_limits<float>::lowest();
                for (std::ptrdiff_t dd = -tol; dd <= tol; dd += 2)
                {
                    const std::ptrdiff_t c = p + dd;
                    float dot = 0.0f, e = 1e-9f;
                    for (size_t i = 0; i < n; i += 4)
                    {
                        const float a = at(c + (std::ptrdiff_t) i);
                        dot += a * at(nat + (std::ptrdiff_t) i);
                        e += a * a;
                    }
                    const float score = dot / std::sqrt(e);
                    if (score > best) { best = score; chosen = c; }
                }
            }
        }
        prev = chosen;
        havePrev = true;
        for (size_t i = 0; i < n; ++i)
            if (t + i < out.size())
                out[t + i] += at(chosen + (std::ptrdiff_t) i) * win[i];
    }
    out.resize(outLen);
    return true;
}

// guide and dub: mono, same sample rate. Output has guide.size() samples.
inline bool process(const std::vector<float>& guide, const std::vector<float>& dub, unsigned sr,
                    const Settings& s, Result& r, const std::atomic<bool>* cancel = nullptr)
{
    const auto ga = analyze(guide, sr);
    if (cancel && cancel->load()) return false;
    const auto da = analyze(dub, sr);
    r.hop = ga.hop;
    r.guideSilent = ga.silent;
    if (! timeMap(ga, da, s, r.map, cancel)) return false;
    if (! wsola(dub, r.map, ga.hop, guide.size(), sr, s.renderQuality, r.output, cancel)) return false;
    if (s.softLimiting)
        for (float& v : r.output)
        {
            const float a = std::fabs(v);
            if (a > 0.9f)
                v = std::copysign(1.0f, v) * (0.9f + 0.1f * std::tanh((a - 0.9f) / 0.1f));
        }
    return true;
}
} // namespace heaven::align
