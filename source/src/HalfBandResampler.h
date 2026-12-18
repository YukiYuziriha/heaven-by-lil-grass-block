#pragma once
#include <array>
#include <cmath>

namespace vocalstack {

// Polyphase half-band low-pass: two six-section allpass branches. Coefficients
// are fixed at normalized frequency, so no rate-dependent RT filter design.
// H(z) = (A0(z^2) + z^-1 A1(z^2))/2. Cross-branch decimation at the odd
// phase gives unity-magnitude allpass reconstruction for a linear transfer,
// NOT unity phase. Each second stage doubles the intermediate sample rate.
struct HalfBandResampler {
    static constexpr std::array<double, 6> evenCoefficients{
        .036681502163648017, .2746317593794541, .56109896978791948,
        .769741833862266, .8922608180038789, .962094548378084};
    static constexpr std::array<double, 6> oddCoefficients{
        .13654762463195771, .42313861743656667, .6775400499741616,
        .839889624849638, .9315419599631839, .9878163707328971};
    std::array<double, 6> evenState{}, oddState{};
    static double allpass(double x, const std::array<double, 6>& coefficients,
                          std::array<double, 6>& state) noexcept {
        for (size_t i = 0; i < state.size(); ++i) {
            const double y = coefficients[i] * x + state[i];
            state[i] = x - coefficients[i] * y;
            if (std::abs(state[i]) < 1e-30) state[i] = 0; // suppress denormal tails
            x = y;
        }
        return x;
    }
    void setConstant(double x) noexcept {
        for (size_t i = 0; i < evenState.size(); ++i) {
            evenState[i] = (1 - evenCoefficients[i]) * x;
            oddState[i] = (1 - oddCoefficients[i]) * x;
        }
    }
    std::array<double, 2> up(double x) noexcept {
        return {allpass(x, evenCoefficients, evenState), allpass(x, oddCoefficients, oddState)};
    }
    double down(const std::array<double, 2>& x) noexcept {
        return 0.5 * (allpass(x[0], oddCoefficients, oddState)
                    + allpass(x[1], evenCoefficients, evenState));
    }
};

} // namespace vocalstack
