#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

namespace vocalstack {

struct AudioFFT {
    using Complex = std::complex<float>;
    size_t n = 0;
    std::vector<size_t> reverse;
    std::vector<Complex> roots;
    void prepare(size_t size) {
        n = size; reverse.resize(n); roots.resize(n / 2);
        for (size_t i = 0; i < n; ++i) {
            size_t x = i, r = 0;
            for (size_t j = n; j > 1; j >>= 1) { r = (r << 1) | (x & 1); x >>= 1; }
            reverse[i] = r;
        }
        for (size_t i = 0; i < roots.size(); ++i) {
            const double angle = -6.283185307179586 * double(i) / double(n);
            roots[i] = {float(std::cos(angle)), float(std::sin(angle))};
        }
    }
    void reorder(Complex* x) const noexcept {
        for (size_t i = 0; i < n; ++i) if (i < reverse[i]) std::swap(x[i], x[reverse[i]]);
    }
    void pass(Complex* x, size_t width, bool inverse) const noexcept {
        const size_t half = width / 2, stride = n / width;
        for (size_t base = 0; base < n; base += width)
            for (size_t j = 0; j < half; ++j) {
                const auto w = inverse ? std::conj(roots[j * stride]) : roots[j * stride];
                const auto a = x[base + j], z = x[base + j + half];
                const Complex b{z.real() * w.real() - z.imag() * w.imag(), z.real() * w.imag() + z.imag() * w.real()};
                x[base + j] = a + b; x[base + j + half] = a - b;
            }
    }
    void run(Complex* x, bool inverse = false) const noexcept {
        reorder(x);
        for (size_t width = 2; width <= n; width <<= 1) pass(x, width, inverse);
        if (inverse) for (size_t i = 0; i < n; ++i) x[i] /= float(n);
    }
};

} // namespace vocalstack
