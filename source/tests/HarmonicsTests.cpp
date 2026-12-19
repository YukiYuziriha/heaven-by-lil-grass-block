#include "Routing.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace vocalstack;
namespace {
constexpr double pi = 3.14159265358979323846;
void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
struct Measurement { double wanted = 0, unwanted = 0, otherLane = 0, phase = 0; };
Measurement measure(double rate, double amplitude, int harmonic, float dynamics = 0, float drive = 0, float spread = 0, bool match = false, bool solo = false, bool band1On = true, float strength = 1) {
    Harmonics effect;
    HarmonicsSettings settings;
    for (size_t i = 0; i < 5; ++i) settings.values[i] = solo ? 0 : -96;
    settings.values[size_t(harmonic - 1)] = 0;
    if (solo) settings.values[size_t(HarmonicsParameter::soloH1) + size_t(harmonic - 1)] = 1;
    settings.values[size_t(HarmonicsParameter::band1On)] = band1On ? 1.f : 0.f;
    settings.values[size_t(HarmonicsParameter::strength)] = strength;
    settings.values[size_t(HarmonicsParameter::band1Frequency)] = 1000;
    settings.values[size_t(HarmonicsParameter::band1Bandwidth)] = 12;
    settings.values[size_t(HarmonicsParameter::dynamics)] = dynamics;
    settings.values[size_t(HarmonicsParameter::drive)] = drive;
    settings.values[size_t(HarmonicsParameter::spread)] = spread;
    effect.prepare(rate, match);
    const int count = int(rate);
    double real = 0, imag = 0, leak = 0, leakImag = 0, rightReal = 0, rightImag = 0;
    for (int i = 0; i < 2 * count; ++i) {
        double phase = 2 * pi * 500 * i / rate;
        float left = float(amplitude * std::cos(phase)), right = left;
        effect.process(left, right, settings);
        require(std::isfinite(left) && std::isfinite(right), "Harmonics nonfinite output");
        if (i < count) continue;
        real += left * std::cos(harmonic * phase); imag += left * std::sin(harmonic * phase);
        rightReal += right * std::cos(harmonic * phase); rightImag += right * std::sin(harmonic * phase);
        leak += left * std::cos(phase); leakImag += left * std::sin(phase);
    }
    return {2 * std::hypot(real, imag) / count, 2 * std::hypot(leak, leakImag) / count,
        2 * std::hypot(rightReal, rightImag) / count, std::atan2(imag, real)};
}
}
int main() {
    for (const bool match : {false, true}) {
        Harmonics plain, monitored;
        plain.prepare(48000, match); monitored.prepare(48000, match);
        HarmonicsSettings settings;
        settings.values[size_t(HarmonicsParameter::h1)] = -96;
        settings.values[size_t(HarmonicsParameter::band1Frequency)] = 1000;
        settings.values[size_t(HarmonicsParameter::band1Bandwidth)] = 12;
        std::array<double, 4> real{}, imag{};
        for (int i = 0; i < 16000; ++i) {
            const double phase = 2 * pi * 500 * i / 48000;
            float l = float(.1 * std::cos(phase)), r = l * .7f;
            float ml = l, mr = r;
            plain.process(l, r, settings);
            monitored.process(ml, mr, settings, true);
            require(l == ml && r == mr, "monitor must not alter audio");
            const auto& orders = monitored.orderSamples();
            double sumL = 0, sumR = 0;
            for (size_t order = 0; order < 4; ++order) {
                sumL += orders[order][0]; sumR += orders[order][1];
                if (i >= 6400) {
                    real[order] += orders[order][0] * std::cos((order + 2) * phase);
                    imag[order] += orders[order][0] * std::sin((order + 2) * phase);
                }
            }
            require(std::abs(sumL - l) < 1e-6 && std::abs(sumR - r) < 1e-6, "harmonic tap sum must equal generated signal");
        }
        for (size_t i = 0; i < 4; ++i)
            require(std::hypot(real[i], imag[i]) > 5, "individual harmonic tap lacks its expected order");
    }
    for (const double rate : {44100., 48000., 96000.}) {
        for (int harmonic = 2; harmonic <= 5; ++harmonic) {
            const auto nominal = measure(rate, .1, harmonic);
            require(nominal.wanted > .045 && nominal.wanted < .15, "Selected harmonic amplitude");
            require(nominal.unwanted < .25 * nominal.wanted, "Quadrature harmonic selectivity");
        }
        const auto quiet = measure(rate, .0001, 2);
        require(quiet.wanted < .00004, "Below -60 dBFS floor, harmonic output must diminish");
        const auto center = measure(rate, .1, 2);
        const auto driven = measure(rate, .1, 2, 0, 30);
        require(std::abs(center.wanted - driven.wanted) < 1e-5, "Drive must be inert at zero Dynamics");
        const auto panned = measure(rate, .1, 2, 0, 0, -1);
        require(panned.wanted > .1 && panned.otherLane < 1e-6, "Negative spread must pan H2 left");
    }
    const auto dynamic = measure(48000., .1, 2, 1);
    const auto drivenDynamic = measure(48000., .1, 2, 1, 20);
    require(drivenDynamic.wanted > 4 * dynamic.wanted, "Drive must increase the response when Dynamics is enabled");
    const auto strengthOne = measure(48000., .1, 2);
    const auto strengthTwo = measure(48000., .1, 2, 0, 0, 0, false, false, true, 2);
    require(std::abs(strengthTwo.wanted - std::sqrt(10.) * strengthOne.wanted) < 1e-6, "Strength at 200% must add 10 dB to generated harmonics");
    const auto allBandsOff = measure(48000., .1, 2, 0, 0, 0, false, false, false);
    require(allBandsOff.wanted == 0 && allBandsOff.unwanted == 0, "Disabled generation bands must be silent");
    const auto solo = measure(48000., .1, 3, 0, 0, 0, false, true);
    require(solo.wanted > .045 && solo.unwanted < .25 * solo.wanted, "Solo isolates selected harmonic");
    const auto matched = measure(48000., .1, 2, 0, 0, 0, true);
    require(matched.wanted > .045 && matched.wanted < .15, "Matched phase isolated harmonic amplitude");
    require(matched.unwanted < .25 * matched.wanted, "Matched phase selectivity");
    require(std::abs(matched.phase + pi / 2) < .15, "Matched H2 phase must track input timing with the 90-degree harmonic rotation");
    Harmonics effect;
    HarmonicsSettings settings;
    settings.values[size_t(HarmonicsParameter::strength)] = 0;
    effect.prepare(48000);
    for (int i = 0; i < 1024; ++i) {
        float left = .2f, right = -.13f;
        effect.process(left, right, settings);
        require(left == (i >= Harmonics::minimalLatency ? .2f : 0.f)
            && right == (i >= Harmonics::minimalLatency ? -.13f : 0.f),
            "Strength zero must pass latency-aligned dry at unity");
    }
    effect.prepare(48000, true);
    for (int i = 0; i <= 1921; ++i) {
        float left = i == 0 ? .25f : 0.f, right = left;
        effect.process(left, right, settings);
        require(left == (i == 1920 ? .25f : 0.f) && right == left, "Match dry delay must be exactly 40 ms");
    }
    for (bool match : {false, true}) {
        effect.prepare(48000, match);
        HarmonicsSettings automation;
        for (int i = 0; i < 24000; ++i) {
            if (i % 137 == 0) {
                const float f = float(i) / 24000;
                automation.values[size_t(HarmonicsParameter::band1Frequency)] = 20 * std::pow(1000.f, f);
                automation.values[size_t(HarmonicsParameter::band1Bandwidth)] = .17f + 11.83f * f;
                automation.values[size_t(HarmonicsParameter::band1On)] = float(i / 137 % 2);
                automation.values[size_t(HarmonicsParameter::band4On)] = float(i / 137 % 3 == 0);
                automation.values[size_t(HarmonicsParameter::pitchTracking)] = float(i / 137 % 5 == 0);
                automation.values[size_t(HarmonicsParameter::soloH3)] = float(i / 137 % 7 == 0);
            }
            float left = .2f * std::sin(i * .05f), right = -.15f * std::cos(i * .11f);
            effect.process(left, right, automation);
            require(std::isfinite(left) && std::isfinite(right) && std::abs(left) < 4 && std::abs(right) < 4,
                "Harmonics automation must remain finite and bounded");
        }
        effect.reset();
        for (int i = 0; i < 2500; ++i) {
            float left = 0, right = 0;
            effect.process(left, right, automation);
            require(left == 0 && right == 0, "Harmonics reset must clear filter and delay histories");
        }
    }
    Graph graph{{{1, NodeType::lead}, {100, NodeType::harmonics}, {13, NodeType::output}},
        {{1, 100, 0}, {100, 13, 0}}};
    require(RoutingExecutor::graphLatency(graph, 48000) == Harmonics::minimalLatency, "Minimal graph latency");
    {
        RoutingExecutor routing;
        routing.prepare(48000, Harmonics::minimalLatency);
        require(bool(routing.requestGraph(graph)), "Minimal Harmonics graph should compile");
        RoutingControls controls;
        controls.fxAutomation = true;
        auto& fx = controls.fxSettings[1];
        fx.mix = 1;
        for (size_t h = 0; h < 5; ++h) fx.harmonics.values[h] = -96;
        fx.harmonics.values[size_t(HarmonicsParameter::h2)] = 0;
        fx.harmonics.values[size_t(HarmonicsParameter::band1Frequency)] = 1000;
        fx.harmonics.values[size_t(HarmonicsParameter::band1Bandwidth)] = 12;
        double real = 0, imag = 0;
        for (int i = 0; i < 48000; ++i) {
            const double phase = 2 * pi * 500 * i / 48000;
            RoutingSources input;
            input.lead = {float(.1 * std::cos(phase)), float(.1 * std::cos(phase))};
            const auto output = routing.process(input, controls);
            if (i >= 24000) { real += output.left * std::cos(2 * phase); imag += output.left * std::sin(2 * phase); }
        }
        require(2 * std::hypot(real, imag) / 24000 > .045, "Minimal graph must generate H2 from actual sustained audio");
    }
    graph.nodes[1].enabled = false;
    for (bool match : {false, true}) {
        graph.nodes[1].harmonicsMatch = match;
        const int latency = match ? 1920 : Harmonics::minimalLatency;
        const int period = latency + 1;
        require(RoutingExecutor::graphLatency(graph, 48000) == latency, "Harmonics graph must retain bypass latency");
        RoutingExecutor routing;
        routing.prepare(48000, latency);
        require(bool(routing.requestGraph(graph)), "Harmonics graph with delay compensation should compile");
        RoutingControls controls;
        controls.fxAutomation = true;
        controls.fxSettings[1].harmonics.values[size_t(HarmonicsParameter::strength)] = 0;
        for (int i = 0; i < 3 * period; ++i) {
            RoutingSources input;
            controls.fxSettings[1].enabled = i < 2 * period;
            controls.fxSettings[1].mix = i < period ? 1.f : 0.f;
            if (i % period == 0) input.lead = {.25f, -.125f};
            const auto output = routing.process(input, controls);
            const float expected = i % period == latency ? .25f : 0.f;
            require(std::abs(output.left - expected) < 1e-6f && std::abs(output.right + .5f * expected) < 1e-6f,
                "Harmonics graph must align exact wet H1, Mix zero and bypass");
        }
    }
    std::cout << "Harmonics tests passed\n";
}
