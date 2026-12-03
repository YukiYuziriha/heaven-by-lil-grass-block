#include "LegacyMultiband.h"
#include "Routing.h"
#include <complex>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>

namespace {
bool audio = false;
int allocations = 0, destructions = 0;
void check(bool ok, const char* text) { if (!ok) throw std::runtime_error(text); }
void near(double a, double b, double tolerance, const char* text) { check(std::abs(a-b) < tolerance, text); }
constexpr double pi = 3.14159265358979323846;
}
void* operator new(size_t n) {
    if (audio) ++allocations;
    if (auto p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { if (audio && p) ++destructions; std::free(p); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, size_t) noexcept { ::operator delete(p); }
using namespace vocalstack;

static_assert(LegacyMultiband::latencySamples == 0);
static_assert(Multiband::latencySamples == 512);
constexpr int delay = Multiband::latencySamples;

StereoSample stereoInput(int i) {
    if (i < 0) return {};
    return {float(.2*std::sin(i*.03) + .13*std::cos(i*.31)),
            float(.1*std::cos(i*.13) - .23*std::sin(i*.083))};
}

void checkNull(const Multiband::Bands& b, StereoSample expected, int count) {
    if (count == 2) check(b[2][0] == 0 && b[2][1] == 0, "two-band third port not silent");
    const std::array<float, 2> dry{expected.left, expected.right};
    for (int ch = 0; ch < 2; ++ch) {
        near(double(b[0][ch]) + b[1][ch] + b[2][ch], dry[ch], 2e-7, "512-sample dry null failed");
        near((b[0][ch] + b[1][ch]) + b[2][ch], dry[ch], 2e-7, "float band sum did not null");
    }
}

void responses() {
    struct Case { double rate; float low, high; };
    constexpr Case cases[]{{32000.,180,2300}, {44100.,90,6100}, {48000.,250,4000},
                           {96000.,530,11000}, {192000.,1200,28000}};
    for (int slope = 0; slope < 3; ++slope) for (int count : {2,3}) {
        for (const auto& [rate, lo, hi] : cases) {
            Multiband split; split.prepare(rate);
            const Multiband::Response response(rate, lo, hi, count, slope);
            constexpr size_t probes = 7;
            const std::array<double, probes> frequencies{0., lo, 2.*lo, std::sqrt(double(lo)*hi), hi, rate*.41, rate*.5};
            std::array<std::complex<double>, probes> rotation{}, phasor{};
            std::array<std::array<std::array<std::complex<double>, 2>, 3>, probes> spectra{};
            for (size_t f = 0; f < probes; ++f) {
                rotation[f] = std::polar(1., -2*pi*frequencies[f]/rate);
                phasor[f] = 1.;
            }
            constexpr int rightOffset = 7;
            for (int i = 0; i <= 2*delay + rightOffset + 32; ++i) {
                const float l = i == 0 ? 1.f : 0.f, r = i == rightOffset ? -.5f : 0.f;
                audio = true; const auto b = split.process(l,r,count,lo,hi,slope); audio = false;
                checkNull(b, {i == delay ? 1.f : 0.f, i == delay+rightOffset ? -.5f : 0.f}, count);
                for (size_t f = 0; f < probes; ++f) {
                    for (int band = 0; band < count; ++band)
                        for (int ch = 0; ch < 2; ++ch) spectra[f][band][ch] += double(b[band][ch])*phasor[f];
                    phasor[f] *= rotation[f];
                }
            }
            for (size_t f = 0; f < probes; ++f) {
                const double omega = 2*pi*frequencies[f]/rate;
                const auto graph = response.magnitudes(frequencies[f]);
                check(graph == Multiband::responseMagnitudes(frequencies[f],rate,lo,hi,count,slope),
                      "one-shot response disagrees with precomputed response");
                for (int ch = 0; ch < 2; ++ch) {
                    const auto inverseImpulse = std::polar(1., omega * (delay + (ch ? rightOffset : 0))) * (ch ? -2. : 1.);
                    for (int band = 0; band < 3; ++band) {
                        const auto centered = spectra[f][band][ch] * inverseImpulse;
                        near(centered.imag(), 0., 2e-6, "band is not symmetric about its latency");
                        near(std::abs(centered), graph[band], 2e-6, "graph magnitude disagrees with DSP");
                    }
                }
            }
            near(response.magnitudes(0)[0], 1., 2e-6, "low-pass DC gain not unity");
            near(response.magnitudes(rate*.5)[count-1], 1., 2e-5, "high-pass Nyquist gain not unity");
        }
    }
    double previousWidthProbe = 0;
    for (int slope : {0,1,2}) {
        const Multiband::Response response(48000, 4000, 8000, 2, slope);
        const double separation = response.magnitudes(3850)[0] - response.magnitudes(4150)[0];
        check(separation > previousWidthProbe + .05, "transition did not narrow with increasing choice");
        previousWidthProbe = separation;
    }
}

Graph bandGraph(int count = 3, bool duplicate = false) {
    Graph g{{{1,NodeType::lead},{100,NodeType::crossover},{2,NodeType::output}},{{1,100,0}}};
    g.nodes[1].bandCount = count;
    for (int p = 0; p < count; ++p) g.links.push_back({100,2,0,p});
    if (duplicate) {
        g.nodes.push_back({101,NodeType::equalizer});
        g.links.push_back({100,101,0,0}); g.links.push_back({101,2,0});
    }
    return g;
}
void routing() {
    for (int slope = 0; slope < 3; ++slope) for (int count : {2,3}) for (bool duplicate : {false,true}) {
        RoutingExecutor executor; executor.prepare(48000, Multiband::latencySamples);
        auto g = bandGraph(count,duplicate);
        g.nodes[1].crossoverLinearPhase = true;
        g.nodes[1].crossoverSlope = slope;
        check(bool(executor.requestGraph(g)), "band routing rejected");
        constexpr int warmup = 1024;
        for (int i = 0; i < 6000; ++i) {
            RoutingSources s; s.lead = stereoInput(i - warmup);
            audio = true; const auto out = executor.process(s,{}); audio = false;
            if (i <= 3000 || i > 4024) {
                const auto expected = stereoInput(i - warmup - delay);
                near(out.left,expected.left,2e-6,"complementary/duplicated low merge did not match delayed dry");
                near(out.right,expected.right,2e-6,"band merge right did not match delayed dry");
            }
            if (i == 3000) {
                std::reverse(g.nodes.begin(),g.nodes.end());
                check(bool(executor.requestGraph(g)), "reordered crossover rejected");
            }
        }
    }
    auto g = bandGraph();
    g.links.push_back(g.links.back()); check(!RoutingExecutor::validate(g), "duplicate source port accepted");
    g = bandGraph(); g.links.back().sourcePin = 3;
    check(!RoutingExecutor::validate(g), "fourth port accepted");
    g = bandGraph(); g.links[0].sourcePin = 1;
    check(!RoutingExecutor::validate(g), "non-crossover multiple outputs accepted");
    g = bandGraph(); g.nodes[1].bandCount = 4;
    check(!RoutingExecutor::validate(g), "invalid band count accepted");
    g = bandGraph(); g.nodes[1].crossoverHigh = 20;
    check(!RoutingExecutor::validate(g), "crossed cutoffs accepted");
    g = bandGraph(); g.links.clear(); check(bool(RoutingExecutor::validate(g)), "disconnected crossover rejected");
    // Legacy Sum migration preserves each band's source port, not only node ID.
    g = bandGraph(); g.nodes.push_back({3,NodeType::sum});
    for (auto& l : g.links) if (l.destination == 2) l.destination = 3;
    g.links.push_back({3,2,0});
    g = removeLegacySumNodes(g);
    check(bool(RoutingExecutor::validate(g)), "band ports lost in Sum migration");
    for (int p = 0; p < 3; ++p) {
        bool found = false;
        for (const auto& l : g.links) if (l.source == 100 && l.sourcePin == p && l.destination == 2) found = true;
        check(found,"migrated band missing");
    }
}

void routingBypass() {
    RoutingExecutor executor; executor.prepare(48000, Multiband::latencySamples);
    auto g = bandGraph();
    g.nodes[1].crossoverLinearPhase = true;
    g.nodes.push_back({200,NodeType::mix});
    g.nodes.back().mix = .5f;
    for (auto& link : g.links) if (link.destination == 2) {
        link.destination = 200;
        link.inputPin = 1;
    }
    g.links.push_back({1,200,0});
    g.links.push_back({200,2,0});
    check(bool(executor.requestGraph(g)), "parallel crossover routing rejected");
    RoutingControls controls;
    controls.fxAutomation = true;
    auto& crossover = controls.fxSettings[routingFxSlot(100)];
    crossover.crossoverSlope = 2;
    for (int i = 0; i < 4600; ++i) {
        crossover.enabled = i < 1700 || i >= 3100;
        RoutingSources s; s.lead = stereoInput(i - 1024);
        audio = true; const auto out = executor.process(s,controls); audio = false;
        const auto dry = stereoInput(i - 1024 - delay);
        near(out.left,dry.left,2e-6,"parallel dry left misaligned across internal bypass");
        near(out.right,dry.right,2e-6,"parallel dry right misaligned across internal bypass");
    }
}

void legacyRouting() {
    constexpr double rate = 48000;
    constexpr float low = 1000, high = 4000;
    for (int slope : {0,1,2}) for (int count : {2,3}) {
        auto g = bandGraph(count);
        g.nodes[1].crossoverLow = low;
        g.nodes[1].crossoverHigh = high;
        g.nodes[1].crossoverSlope = slope;
        check(RoutingExecutor::graphLatency(g) == 0, "default legacy crossover adds graph latency");
        RoutingExecutor executor; executor.prepare(rate);
        check(bool(executor.requestGraph(g)), "legacy crossover rejected with zero latency reserve");

        RoutingControls controls;
        controls.fxAutomation = true;
        auto& fx = controls.fxSettings[routingFxSlot(100)];
        fx.enabled = true;
        fx.bandCount = count;
        fx.crossoverSlope = slope;
        fx.crossoverLow = low;
        fx.crossoverHigh = high;
        std::array<double, 2> dryPower{}, wetPower{}, residualPower{};
        // 750 Hz has a 64-sample period. Measure whole cycles once the IIR and graph settle.
        for (int i = 0; i < 8192; ++i) {
            RoutingSources s;
            s.lead = {float(.25 * std::sin(i*pi/32)), float(.125 * std::cos(i*pi/32))};
            audio = true; const auto out = executor.process(s,controls); audio = false;
            if (i < 4096) continue;
            const std::array<double, 2> dry{s.lead.left, s.lead.right}, wet{out.left, out.right};
            for (int ch = 0; ch < 2; ++ch) {
                dryPower[ch] += dry[ch]*dry[ch];
                wetPower[ch] += wet[ch]*wet[ch];
                const double residual = wet[ch] - dry[ch];
                residualPower[ch] += residual*residual;
            }
        }
        for (int ch = 0; ch < 2; ++ch) {
            near(std::sqrt(wetPower[ch]/dryPower[ch]), 1., 2e-6, "settled legacy band sum is not unity gain");
            check(residualPower[ch] > .01*dryPower[ch], "legacy band sum unexpectedly nulls with raw dry");
        }

        fx.enabled = false;
        g.nodes[1].enabled = false;
        check(RoutingExecutor::graphLatency(g) == 0, "bypassed legacy crossover adds graph latency");
        for (int i = 0; i < 1024; ++i) {
            RoutingSources s; s.lead = stereoInput(i);
            audio = true; const auto out = executor.process(s,controls); audio = false;
            check(out.left == s.lead.left && out.right == s.lead.right, "legacy bypass is not exact zero-delay dry");
        }
    }
}

void automationAndSilence() {
    Multiband split; split.prepare(48000);
    for (int i = 0; i < 12000; ++i) {
        const int bands = (i/137)%2+2;
        const float lo = i%13 == 0 ? std::numeric_limits<float>::quiet_NaN() : float(10+i%2000);
        const float hi = i%17 == 0 ? std::numeric_limits<float>::infinity() : float(3000+i%10000);
        const int slope = (i/301)%3;
        const auto in = stereoInput(i);
        audio = true; const auto b = split.process(in.left,in.right,bands,lo,hi,slope); audio = false;
        checkNull(b, stereoInput(i-delay), bands);
    }
    split.reset();
    for (int i = 0; i <= 2*delay; ++i)
        for (const auto& band : split.process(0,0,3,200,5000,2))
            for (float x : band) check(x == 0,"reset silence failed");
}

void cutoffSmoothing() {
    Multiband changing, steady, target;
    changing.prepare(48000); steady.prepare(48000); target.prepare(48000);
    const float oldCutoff = 1000, newCutoff = 6000;
    // At 3 kHz the old kernel rejects the tone and the target passes it.
    // A control-tick step at sample 4096 falls on the cosine's delayed peak.
    for (int i = 0; i < 24000; ++i) {
        const float tone = float(.25 * std::cos(i * pi / 8));
        const auto ramped = changing.process(tone,-tone,2,i < 4096 ? oldCutoff : newCutoff,8000,2);
        const auto settled = target.process(tone,-tone,2,newCutoff,8000,2);
        if (i <= 4096) {
            const auto before = steady.process(tone,-tone,2,oldCutoff,8000,2);
            if (i == 4096) {
                check(std::abs(settled[0][0] - before[0][0]) > .2f, "smoothing test tone did not separate the kernels");
                near(ramped[0][0], before[0][0], .002, "cutoff step was not smoothed");
            }
        }
        if (i > 22100) check(ramped == settled, "smoothed kernel did not reach target");
    }
}

void bypassTimeline() {
    for (int slope : {0,1,2}) for (int count : {2,3}) {
        Multiband split, alwaysOn;
        split.prepare(48000); alwaysOn.prepare(48000);
        for (int i = 0; i < 5000; ++i) {
            const auto in = stereoInput(i);
            const auto expected = alwaysOn.process(in.left,in.right,count,250,4000,slope);
            const auto dry = stereoInput(i-delay);
            if (i < 1100 || (i >= 2100 && i < 2367)) {
                audio = true; const auto out = split.delayOnly(in.left,in.right); audio = false;
                check(out[0] == dry.left && out[1] == dry.right, "bypass is not an exact stereo delay");
            } else {
                audio = true; const auto out = split.process(in.left,in.right,count,250,4000,slope); audio = false;
                check(out == expected, "re-enable did not preserve FIR history through bypass");
            }
        }
    }
}

int main() {
    try {
        responses(); routing(); routingBypass(); legacyRouting(); automationAndSilence(); cutoffSmoothing(); bypassTimeline();
        check(allocations == 0 && destructions == 0,"audio allocation/destruction");
        std::cout << "Multiband: FIR response and 512-sample stereo null, legacy unity and zero-delay bypass, routing and automation passed\n";
    } catch (const std::exception& e) { audio = false; std::cerr << e.what() << '\n'; return 1; }
}
