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
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace heaven::align
{
constexpr int kBands = 24;
using Feature = std::array<float, kBands + 1>;

enum class PitchRange : int { normal = 0, high = 1, low = 2 };
inline std::pair<float, float> rangeHz(PitchRange r)
{
    return r == PitchRange::high ? std::pair<float, float>{150.0f, 1100.0f}
         : r == PitchRange::low ? std::pair<float, float>{45.0f, 450.0f}
                                : std::pair<float, float>{60.0f, 850.0f};
}

// Same fields and defaults as the original ("Default Tightest Timing").
struct Settings
{
    bool timeAlign = true;
    float tightnessAlignment = 0.0f;
    bool smartAlign = true;
    bool fewerEdits = false;
    bool usePitchInAlignment = false;
    bool protectTransients = false;
    float sensitivityTransients = 72.0f;
    float maxTimeShiftSeconds = 5.0f;
    PitchRange dubRange = PitchRange::normal, guideRange = PitchRange::normal;
    bool pitchEdit = false;
    float tightnessPitch = 2.0f, strengthPitch = 100.0f, offsetPitch = 0.0f, tuningStrength = 99.871094f,
          variation = 100.0f;
    unsigned filterLength = 49;
    bool formantsEditing = true;
    float formantShift = 0.0f;
    bool levelEdit = false;
    float tightnessLevel = 0.0f, levelGainOffset = 0.0f, attackLevel = 0.010f, decayLevel = 0.030f,
          strengthLevel = 100.0f;
    bool useDubForAverageLevel = false;
    unsigned renderQuality = 10;
    bool softLimiting = true;
    bool operator==(const Settings& o) const;
};

struct Analysis
{
    size_t hop = 0;
    std::vector<Feature> feats;
    std::vector<float> db;
    std::vector<bool> silent;
    std::vector<float> flux, pitch;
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

inline std::vector<float> yinTrack(const std::vector<float>& x, unsigned sr, size_t hop, size_t frames,
                                   std::pair<float, float> range, const std::vector<bool>& silent)
{
    const size_t dec = 4;
    const float dsr = (float) sr / (float) dec;
    std::vector<float> y;
    for (size_t i = 0; i < x.size(); i += dec)
    {
        const size_t e = std::min(i + dec, x.size());
        float sum = 0.0f;
        for (size_t k = i; k < e; ++k) sum += x[k];
        y.push_back(sum / (float) (e - i));
    }
    const size_t maxLag = std::max<size_t>((size_t) (dsr / range.first), 4);
    const size_t minLag = std::max<size_t>((size_t) (dsr / range.second), 2);
    const size_t w = maxLag;
    std::vector<float> d(maxLag + 1, 0.0f), out(frames, 0.0f), cmnd(maxLag + 1);
    for (size_t f = 0; f < frames; ++f)
    {
        if (silent[f]) continue;
        const size_t c = f * hop / dec;
        if (c < w / 2 || c + w / 2 + maxLag + 1 >= y.size()) continue;
        const size_t s = c - w / 2;
        for (size_t tau = 1; tau <= maxLag; ++tau)
        {
            float acc = 0.0f;
            for (size_t i = 0; i < w; ++i) { const float a = y[s + i] - y[s + i + tau]; acc += a * a; }
            d[tau] = acc;
        }
        float run = 0.0f;
        size_t best = 0;
        std::fill(cmnd.begin(), cmnd.end(), 1.0f);
        for (size_t tau = 1; tau <= maxLag; ++tau)
        {
            run += d[tau];
            cmnd[tau] = run > 0.0f ? d[tau] * (float) tau / run : 1.0f;
        }
        for (size_t tau = minLag; tau < maxLag; ++tau)
            if (cmnd[tau] < 0.15f)
            {
                size_t t = tau;
                while (t + 1 < maxLag && cmnd[t + 1] < cmnd[t]) ++t;
                best = t;
                break;
            }
        if (best == 0) continue;
        const float a = cmnd[best - 1], b = cmnd[best], cc = cmnd[std::min(best + 1, maxLag)];
        const float den = a - 2.0f * b + cc;
        const float shift = std::fabs(den) > 1e-9f ? 0.5f * (a - cc) / den : 0.0f;
        const float lag = (float) best + std::clamp(shift, -1.0f, 1.0f);
        out[f] = dsr / lag;
    }
    const auto src = out;
    for (size_t f = 1; f + 1 < frames; ++f)
        if (src[f] > 0.0f && src[f - 1] == 0.0f && src[f + 1] == 0.0f) out[f] = 0.0f;
    return out;
}

inline Analysis analyze(const std::vector<float>& x, unsigned sr, std::pair<float, float> range = {60.0f, 850.0f},
                        bool needPitch = false)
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
    std::vector<float> mag(winLen / 2), prevMag(winLen / 2, 0.0f);
    out.hop = hop;
    out.flux.reserve(frames);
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
        float fl = 0.0f;
        for (size_t i = 0; i < winLen / 2; ++i)
        {
            mag[i] = std::hypot(buf[i].real(), buf[i].imag());
            fl += std::max(mag[i] - prevMag[i], 0.0f);
        }
        prevMag = mag;
        out.flux.push_back(fl);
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
    if (needPitch) out.pitch = yinTrack(x, sr, hop, frames, range, out.silent);
    return out;
}

inline std::vector<float> movingAverage(const std::vector<float>& v, size_t w)
{
    if (w <= 1 || v.empty()) return v;
    const size_t h = w / 2;
    std::vector<double> pre(v.size() + 1, 0.0);
    for (size_t i = 0; i < v.size(); ++i) pre[i + 1] = pre[i] + (double) v[i];
    std::vector<float> out(v.size());
    for (size_t i = 0; i < v.size(); ++i)
    {
        const size_t a = i > h ? i - h : 0;
        const size_t b = std::min(i + h + 1, v.size());
        out[i] = (float) ((pre[b] - pre[a]) / (double) (b - a));
    }
    return out;
}

inline std::vector<size_t> onsets(const Analysis& a, float sensitivity)
{
    const size_t n = a.flux.size();
    std::vector<size_t> out;
    if (n < 3) return out;
    float sum = 0.0f;
    size_t cnt = 0;
    for (size_t i = 0; i < n; ++i) if (!a.silent[i]) { sum += a.flux[i]; ++cnt; }
    if (cnt == 0) return out;
    const float mean = sum / (float) cnt;
    const float thresh = mean * (1.0f + (100.0f - sensitivity) / 25.0f);
    size_t last = 0;
    for (size_t f = 1; f + 1 < n; ++f)
        if (a.flux[f] > thresh && a.flux[f] >= a.flux[f - 1] && a.flux[f] >= a.flux[f + 1] && (out.empty() || f - last > 5))
        {
            out.push_back(f);
            last = f;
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
    if (!s.timeAlign || ng < 2 || nd < 2)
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
            float c = featureCost(g.feats[j], d.feats[(size_t) i]);
            if (s.usePitchInAlignment)
            {
                const float pa = g.pitch[j], pb = d.pitch[(size_t) i];
                float pc = 0.0f;
                if (pa > 0.0f && pb > 0.0f)
                {
                    float q = 12.0f * std::log2(pa / pb);
                    q = q - 12.0f * std::round(q / 12.0f);
                    pc = std::min(std::fabs(q) / 6.0f, 1.0f);
                }
                c = c + pc;
            }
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
        size_t win = 1 + (size_t) (s.tightnessAlignment * 0.6f);
        if (s.fewerEdits) win += 8;
        std::vector<float> off(ng);
        for (size_t q = 0; q < ng; ++q) off[q] = map[q] - (float) q;
        off = movingAverage(off, win);
        for (size_t q = 0; q < ng; ++q) map[q] = (float) q + off[q];
        if (s.protectTransients)
            for (size_t o : onsets(d, s.sensitivityTransients))
            {
                size_t jj = ng;
                for (size_t q = 0; q < ng; ++q) if (map[q] >= (float) o) { jj = q; break; }
                if (jj == ng) continue;
                const float base = map[jj];
                for (size_t kk = 1; kk <= 3; ++kk)
                    if (jj + kk < ng) map[jj + kk] = base + (float) kk;
            }
    }
    auto clampf = [](float v, float lo_, float hi_) { return v < lo_ ? lo_ : (v > hi_ ? hi_ : v); };
    map[0] = clampf(map[0], 0.0f, (float) nd - 1.0f);
    for (size_t q = 1; q < ng; ++q)
        map[q] = std::min(clampf(map[q], map[q - 1] + 0.25f, map[q - 1] + 4.0f), (float) nd - 1.0f);
    return true;
}

inline bool wsola(const std::vector<float>& x, const std::vector<float>& map, size_t hop, size_t outLen,
                  unsigned sr, unsigned quality, std::vector<float>& out, const std::atomic<bool>* cancel = nullptr,
                  const std::vector<float>* companion = nullptr, std::vector<float>* companionOut = nullptr)
{
    using namespace detail;
    const size_t n = std::max<size_t>(nextPow2((size_t) ((float) sr * 0.023f)), 128);
    const size_t hs = n / 2;
    const auto win = hann(n);
    const std::ptrdiff_t tol = (std::ptrdiff_t) (((float) std::max(quality, 1u) * 25.0f) * (float) sr / 44100.0f);
    out.assign(outLen + n, 0.0f);
    if (companion && companionOut) companionOut->assign(outLen + n, 0.0f);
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
            if (t + i < out.size()) {
                const auto source = chosen + std::ptrdiff_t(i);
                out[t + i] += at(source) * win[i];
                if (companion && companionOut && source >= 0 && size_t(source) < companion->size())
                    (*companionOut)[t + i] += (*companion)[size_t(source)] * win[i];
            }
    }
    out.resize(outLen);
    if (companion && companionOut) companionOut->resize(outLen);
    return true;
}

inline float centsOf(float f) { return 1200.0f * std::log2(f / 440.0f) + 6900.0f; }

inline std::vector<float> pitchRatios(const std::vector<float>& g, const std::vector<float>& dpitch, const Settings& s)
{
    const size_t n = std::min(g.size(), dpitch.size());
    std::vector<float> gc(g.size());
    for (size_t i = 0; i < g.size(); ++i) gc[i] = g[i] > 0.0f ? centsOf(g[i]) : 0.0f;
    const size_t fl = std::max<size_t>(s.filterLength, 1);
    std::vector<float> gs(n, 0.0f), corr(n, 0.0f);
    for (size_t j = 0; j < n; ++j)
    {
        if (gc[j] == 0.0f) continue;
        const size_t a = j > fl / 2 ? j - fl / 2 : 0;
        const size_t b = std::min(j + fl / 2 + 1, n);
        float sum = 0.0f;
        int c = 0;
        for (size_t k = a; k < b; ++k) if (gc[k] != 0.0f) { sum += gc[k]; ++c; }
        gs[j] = sum / (float) c;
    }
    for (size_t j = 0; j < n; ++j)
    {
        if (gc[j] == 0.0f || dpitch[j] <= 0.0f) continue;
        const float target = gs[j] + s.variation / 100.0f * (gc[j] - gs[j]) + s.offsetPitch;
        float c = target - centsOf(dpitch[j]);
        c -= 1200.0f * std::round(c / 1200.0f);
        corr[j] = c * s.strengthPitch / 100.0f * s.tuningStrength / 100.0f;
    }
    const size_t w = (size_t) ((10.0f - std::clamp(s.tightnessPitch, 0.0f, 10.0f)) * 1.5f + 1.0f);
    corr = movingAverage(corr, w);
    std::vector<float> out(corr.size());
    for (size_t i = 0; i < corr.size(); ++i) out[i] = std::pow(2.0f, corr[i] / 1200.0f);
    return out;
}

inline std::vector<float> psola(const std::vector<float>& y, unsigned sr, size_t hop, const std::vector<float>& pitch,
                                const std::vector<float>& ratio, const Settings& s,
                                std::vector<float>* linked = nullptr)
{
    const size_t len = y.size();
    const float pi = 3.14159265358979323846f;
    auto frameOf = [&](size_t t) { return std::min(t / hop, pitch.empty() ? (size_t) 0 : pitch.size() - 1); };
    auto pitchAt = [&](size_t fr) { return fr < pitch.size() ? pitch[fr] : 0.0f; };
    auto period = [&](size_t t) { const float f = pitchAt(frameOf(t)); return f > 0.0f ? (float) sr / f : (float) sr * 0.01f; };
    std::vector<size_t> marks;
    size_t a = 0;
    while (a < len)
    {
        marks.push_back(a);
        const float t = period(a);
        size_t next = a + (size_t) std::max(t, 2.0f);
        if (pitchAt(frameOf(a)) > 0.0f)
        {
            const size_t q = (size_t) (t / 4.0f);
            const size_t lo = std::max(next > q ? next - q : 0, a + (size_t) (t / 2.0f));
            const size_t hi = std::min(next + q, len > 0 ? len - 1 : 0);
            if (lo < hi)
            {
                size_t bestP = lo; // max_by returns the last of equal maxima
                for (size_t p = lo + 1; p < hi; ++p) if (!(y[bestP] > y[p])) bestP = p;
                next = bestP;
            }
        }
        a = std::max(next, a + 1);
    }
    std::vector<float> out(len, 0.0f), wsum(len, 0.0f);
    std::vector<float> linkedOut(linked ? len : 0, 0.0f);
    float ts = 0.0f;
    size_t mi = 0;
    while ((size_t) ts < len)
    {
        const size_t t = (size_t) ts;
        while (mi + 1 < marks.size() && std::llabs((long long) marks[mi + 1] - (long long) t) <= std::llabs((long long) marks[mi] - (long long) t)) ++mi;
        const float ta = (float) marks[mi];
        const size_t fr = frameOf(t);
        const bool voiced = pitchAt(fr) > 0.0f;
        const float r = voiced ? (fr < ratio.size() ? ratio[fr] : 1.0f) : 1.0f;
        const float tp = period(marks[mi]);
        float phi = std::pow(2.0f, s.formantShift / 12.0f);
        if (!s.formantsEditing) phi *= r;
        const float half = std::max(tp / phi, 2.0f);
        const long long gl = (long long) (2.0f * half);
        for (long long i = 0; i < gl; ++i)
        {
            const long long o = (long long) t - (long long) half + i;
            if (o < 0 || o >= (long long) len) continue;
            const float w = 0.5f - 0.5f * std::cos(2.0f * pi * (float) i / (float) gl);
            const float src = ta + ((float) i - half) * phi;
            const float k = std::floor(src);
            if (k < 0.0f || (size_t) k + 1 >= len) continue;
            const float f = src - k;
            const float v = y[(size_t) k] * (1.0f - f) + y[(size_t) k + 1] * f;
            out[(size_t) o] += v * w;
            if (linked) linkedOut[(size_t) o] += ((*linked)[(size_t) k] * (1.0f - f) + (*linked)[(size_t) k + 1] * f) * w;
            wsum[(size_t) o] += w;
        }
        ts += std::max(tp / r, 1.0f);
    }
    for (size_t i = 0; i < len; ++i)
        out[i] = wsum[i] > 0.05f ? out[i] / wsum[i] : y[i] * (wsum[i] / 0.05f);
    if (linked) {
        for (size_t i = 0; i < len; ++i)
            linkedOut[i] = wsum[i] > 0.05f ? linkedOut[i] / wsum[i] : (*linked)[i] * (wsum[i] / 0.05f);
        *linked = std::move(linkedOut);
    }
    return out;
}

inline std::vector<float> envelopeDb(const std::vector<float>& x, unsigned sr, size_t hop, size_t frames, float attack, float decay)
{
    const float ac = std::exp(-1.0f / (std::max(attack, 0.0005f) * (float) sr));
    const float dc = std::exp(-1.0f / (std::max(decay, 0.0005f) * (float) sr));
    float e = 0.0f;
    std::vector<float> out(frames, -120.0f);
    for (size_t i = 0; i < x.size(); ++i)
    {
        const float a = std::fabs(x[i]);
        e = a > e ? ac * e + (1.0f - ac) * a : dc * e + (1.0f - dc) * a;
        const size_t f = i / hop;
        if (f < frames) out[f] = std::max(out[f], 20.0f * std::log10(e + 1e-9f));
    }
    return out;
}

inline std::vector<float> levelGain(const std::vector<float>& guide, const std::vector<float>& y, unsigned sr, size_t hop, const Settings& s)
{
    const size_t frames = std::max(guide.size(), y.size()) / hop + 1;
    const auto g = envelopeDb(guide, sr, hop, frames, s.attackLevel, s.decayLevel);
    const auto d = envelopeDb(y, sr, hop, frames, s.attackLevel, s.decayLevel);
    std::vector<float> gain(frames, 0.0f), voiced;
    for (size_t j = 0; j < frames; ++j)
    {
        if (d[j] < -60.0f) continue;
        const float gg = std::max(g[j], -70.0f);
        gain[j] = std::clamp((gg - d[j]) * s.strengthLevel / 100.0f, -30.0f, 30.0f);
        if (g[j] > -50.0f) voiced.push_back(gain[j]);
    }
    if (s.useDubForAverageLevel && !voiced.empty())
    {
        float sum = 0.0f;
        for (float v : voiced) sum += v;
        const float m = sum / (float) voiced.size();
        for (float& v : gain) v -= m;
    }
    const size_t w = 1 + (size_t) (s.tightnessLevel * 0.3f);
    auto out = movingAverage(gain, w);
    for (float& v : out) v += s.levelGainOffset;
    return out;
}

// guide and dub: mono, same sample rate. Output has guide.size() samples.
inline bool process(const std::vector<float>& guide, const std::vector<float>& dub, unsigned sr,
                    const Settings& s, Result& r, const std::atomic<bool>* cancel = nullptr)
{
    const bool needPitch = s.pitchEdit || s.usePitchInAlignment;
    const auto ga = analyze(guide, sr, rangeHz(s.guideRange), needPitch);
    if (cancel && cancel->load()) return false;
    const auto da = analyze(dub, sr, rangeHz(s.dubRange), needPitch);
    r.hop = ga.hop;
    r.guideSilent = ga.silent;
    if (! timeMap(ga, da, s, r.map, cancel)) return false;
    if (! wsola(dub, r.map, ga.hop, guide.size(), sr, s.renderQuality, r.output, cancel)) return false;
    if (s.pitchEdit)
    {
        const auto ya = analyze(r.output, sr, rangeHz(s.dubRange), true);
        const auto ratios = pitchRatios(ga.pitch, ya.pitch, s);
        r.output = psola(r.output, sr, ga.hop, ya.pitch, ratios, s);
    }
    if (cancel && cancel->load()) return false;
    if (s.levelEdit)
    {
        const auto db = levelGain(guide, r.output, sr, ga.hop, s);
        for (size_t i = 0; i < r.output.size(); ++i)
        {
            const float f = (float) i / (float) ga.hop;
            const size_t k = std::min((size_t) f, db.size() - 1);
            const size_t k2 = std::min(k + 1, db.size() - 1);
            const float v = db[k] + (db[k2] - db[k]) * (f - (float) k);
            r.output[i] *= std::pow(10.0f, v / 20.0f);
        }
    }
    if (s.softLimiting)
        for (float& v : r.output)
        {
            const float a = std::fabs(v);
            if (a > 0.9f)
                v = std::copysign(1.0f, v) * (0.9f + 0.1f * std::tanh((a - 0.9f) / 0.1f));
        }
    return true;
}
// ---- settings text form (project state) and the factory presets ----
inline std::string settingsToSpec(const Settings& s)
{
    char b[1024];
    std::snprintf(b, sizeof b,
        "time_align=%d tight_align=%.9g smart=%d fewer=%d pitch_in_align=%d protect=%d sens=%.9g maxshift=%.9g dub_range=%d guide_range=%d "
        "pitch_edit=%d tight_pitch=%.9g strength_pitch=%.9g offset_pitch=%.9g variation=%.9g filter=%u formants=%d formant_shift=%.9g "
        "level_edit=%d tight_level=%.9g gain_offset=%.9g attack=%.9g decay=%.9g strength_level=%.9g dub_avg=%d quality=%u limiter=%d",
        s.timeAlign, s.tightnessAlignment, s.smartAlign, s.fewerEdits, s.usePitchInAlignment, s.protectTransients,
        s.sensitivityTransients, s.maxTimeShiftSeconds, (int) s.dubRange, (int) s.guideRange, s.pitchEdit, s.tightnessPitch,
        s.strengthPitch, s.offsetPitch, s.variation, s.filterLength, s.formantsEditing, s.formantShift, s.levelEdit,
        s.tightnessLevel, s.levelGainOffset, s.attackLevel, s.decayLevel, s.strengthLevel, s.useDubForAverageLevel,
        s.renderQuality, s.softLimiting);
    return b;
}

inline Settings settingsFromSpec(const std::string& spec)
{
    Settings s;
    auto rng = [](float v) { return v == 1 ? PitchRange::high : v == 2 ? PitchRange::low : PitchRange::normal; };
    std::istringstream in(spec);
    std::string kv;
    while (in >> kv)
    {
        const auto eq = kv.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = kv.substr(0, eq);
        float f = 0.0f;
        try { f = std::stof(kv.substr(eq + 1)); } catch (...) { continue; }
        const bool b = f != 0.0f;
        if (k == "time_align") s.timeAlign = b; else if (k == "tight_align") s.tightnessAlignment = f;
        else if (k == "smart") s.smartAlign = b; else if (k == "fewer") s.fewerEdits = b;
        else if (k == "pitch_in_align") s.usePitchInAlignment = b; else if (k == "protect") s.protectTransients = b;
        else if (k == "sens") s.sensitivityTransients = f; else if (k == "maxshift") s.maxTimeShiftSeconds = f;
        else if (k == "dub_range") s.dubRange = rng(f); else if (k == "guide_range") s.guideRange = rng(f);
        else if (k == "pitch_edit") s.pitchEdit = b; else if (k == "tight_pitch") s.tightnessPitch = f;
        else if (k == "strength_pitch") s.strengthPitch = f; else if (k == "offset_pitch") s.offsetPitch = f;
        else if (k == "variation") s.variation = f; else if (k == "filter") s.filterLength = (unsigned) f;
        else if (k == "formants") s.formantsEditing = b; else if (k == "formant_shift") s.formantShift = f;
        else if (k == "level_edit") s.levelEdit = b; else if (k == "tight_level") s.tightnessLevel = f;
        else if (k == "gain_offset") s.levelGainOffset = f; else if (k == "attack") s.attackLevel = f;
        else if (k == "decay") s.decayLevel = f; else if (k == "strength_level") s.strengthLevel = f;
        else if (k == "dub_avg") s.useDubForAverageLevel = b; else if (k == "quality") s.renderQuality = (unsigned) f;
        else if (k == "limiter") s.softLimiting = b;
    }
    return s;
}

inline bool Settings::operator==(const Settings& o) const { return settingsToSpec(*this) == settingsToSpec(o); }

struct Preset { const char* folder; const char* name; Settings settings; };

inline std::vector<Preset> factoryPresets()
{
    auto mk = [](float tight, bool fewer, bool smart, PitchRange r) {
        Settings s;
        s.tightnessAlignment = tight; s.fewerEdits = fewer; s.smartAlign = smart; s.dubRange = r;
        return s;
    };
    const float loose = 33.333336f;
    std::vector<Preset> v{
        {"", "Default Tightest Timing", mk(0.0f, false, true, PitchRange::normal)},
        {"", "Tightest Timing", mk(0.0f, false, true, PitchRange::normal)},
        {"", "Tightest Timing - Fewer Edits", mk(0.0f, true, true, PitchRange::normal)},
        {"", "Slightly Loose Timing", mk(loose, false, true, PitchRange::normal)},
        {"", "Dub With Gaps - Slightly Loose - No Gap Absorb", mk(loose, true, false, PitchRange::normal)}};
    for (auto [folder, r] : {std::pair<const char*, PitchRange>{"High Pitch Dub", PitchRange::high}, {"Low Pitch Dub", PitchRange::low}})
    {
        v.push_back({folder, "Tightest Timing", mk(0.0f, false, true, r)});
        v.push_back({folder, "Tightest Timing - Fewer Edits", mk(0.0f, true, true, r)});
        v.push_back({folder, "Slightly Loose Timing", mk(loose, false, true, r)});
    }
    return v;
}
} // namespace heaven::align
