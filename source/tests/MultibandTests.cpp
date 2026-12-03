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

// With an even-order Butterworth prototype, its squared LP and HP branches
// sum to an all-pass: reverse each unsquared section's denominator for its numerator.
// This reference uses prewarped analog poles and direct form I, not the splitter.
struct PhaseReference {
    struct Section {
        double a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        double process(double x) {
            const double y = a2*x + a1*x1 + x2 - a1*y1 - a2*y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }
    };
    std::array<Section, 4> sections{};
    int size;
    PhaseReference(double hz, double rate, int lrOrder) : size(lrOrder / 4) {
        const double k = std::tan(pi*hz/rate);
        for (int i = 0; i < size; ++i) {
            const double d = 2*k*std::sin(pi*(2*i+1)/lrOrder);
            const double a0 = 1+d+k*k;
            sections[i].a1 = 2*(k*k-1)/a0;
            sections[i].a2 = (1-d+k*k)/a0;
        }
    }
    double process(double x) {
        for (int i = 0; i < size; ++i) x = sections[i].process(x);
        return x;
    }
};

void responses() {
    struct Case { double rate; float low, high; };
    constexpr Case cases[]{{32000.,180,2300}, {44100.,90,6100}, {48000.,250,4000},
                           {96000.,530,11000}, {192000.,1200,28000}};
    constexpr int slopes[]{24, 48, 96};
    const auto relativeDb = [](double error, double input) { return 10*std::log10(error/input); };
    for (int slope = 0; slope < 3; ++slope) for (int count : {2,3}) {
        const int lrOrder = slopes[slope] / 6;
        for (const auto& c : cases) {
            const auto [rate, lo, hi] = c;
            Multiband split; split.prepare(rate);
            PhaseReference lowPhase(lo, rate, lrOrder), highPhase(hi, rate, lrOrder);
            const double skirt = rate/pi*std::atan(2*std::tan(pi*lo/rate));
            constexpr size_t probes = 7;
            const std::array<double, probes> frequencies{0., lo, skirt, std::sqrt(double(lo)*hi), hi, rate*.41, rate*.5};
            std::array<std::complex<double>, probes> rotation{}, phasor{};
            std::array<std::array<std::complex<double>, 3>, probes> spectra{};
            for (size_t f = 0; f < frequencies.size(); ++f) {
                rotation[f] = std::polar(1., -2*pi*frequencies[f]/rate);
                phasor[f] = 1.;
            }
            constexpr int rightDelay = 7; // Exercise separate channel history; neither reference is time-aligned after the fact.
            std::array<double, rightDelay> expectedHistory{};
            double rawEnergy = 0, matchedEnergy = 0, inputEnergy = 0, matchedPeak = 0;
            const int length = int(std::ceil(32*rate/lo));
            for (int i = 0; i < length; ++i) {
                const float x = i == 0 ? 1.f : 0.f, r = i == rightDelay ? -.5f : 0.f;
                audio = true; const auto b = split.process(x,r,count,lo,hi,slope); audio = false;
                const double low = lowPhase.process(x);
                const double expected = count == 2 ? low : highPhase.process(low);
                const double expectedRight = -.5*expectedHistory[i%rightDelay];
                expectedHistory[i%rightDelay] = expected;
                if (count == 2) check(b[2][0] == 0 && b[2][1] == 0, "two-band third port not silent");
                for (int ch = 0; ch < 2; ++ch) {
                    const double sum = double(b[0][ch]) + b[1][ch] + b[2][ch];
                    const double dry = ch == 0 ? x : r;
                    const double raw = sum - dry;
                    const double matched = sum - (ch == 0 ? expected : expectedRight);
                    check(std::isfinite(sum), "nonfinite crossover");
                    rawEnergy += raw*raw; matchedEnergy += matched*matched; inputEnergy += dry*dry;
                    matchedPeak = std::max(matchedPeak, std::abs(matched));
                }
                for (size_t f = 0; f < frequencies.size(); ++f) {
                    for (int band = 0; band < count; ++band)
                        spectra[f][band] += double(b[band][0])*phasor[f];
                    phasor[f] *= rotation[f];
                }
            }
            std::cout << slopes[slope] << " dB/oct, " << count << " bands, " << rate << " Hz, "
                      << lo << '/' << hi << " Hz: raw null " << relativeDb(rawEnergy,inputEnergy)
                      << " dB, phase-matched null " << relativeDb(matchedEnergy,inputEnergy)
                      << " dB (energy relative to input)\n";
            check(rawEnergy/inputEnergy > .0025, "raw dry unexpectedly nulled");
            check(matchedEnergy/inputEnergy < 1e-12 && matchedPeak < 1e-6, "phase-matched dry did not null");
            for (size_t f = 0; f < frequencies.size(); ++f) {
                const auto& b = spectra[f];
                near(std::abs(b[0]+b[1]+b[2]), 1., 2e-6, "crossover recombination magnitude not flat");
                const auto graph = Multiband::responseMagnitudes(frequencies[f],rate,lo,hi,count,slope);
                for (int band = 0; band < 3; ++band)
                    near(std::abs(b[band]), graph[band], 2e-6, "graph magnitude disagrees with DSP");
            }
            near(std::abs(spectra[1][0]), .5, 2e-6, "low branch cutoff not -6 dB");
            near(std::abs(spectra[2][0]), 1/(1+std::pow(2.,lrOrder)), 2e-7, "wrong crossover slope");
            if (count == 2) near(std::abs(spectra[1][1]), .5, 2e-6, "high branch cutoff not -6 dB");
            split.reset(); Multiband fresh; fresh.prepare(rate);
            for (int i = 0; i < 128; ++i) {
                const float x = float(std::sin(i*.07)*.1);
                check(split.process(x,0,count,lo,hi,slope) == fresh.process(x,0,count,lo,hi,slope),
                      "reset retained crossover history");
            }
        }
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
        RoutingExecutor executor; executor.prepare(48000);
        auto g = bandGraph(count,duplicate);
        g.nodes[1].crossoverSlope = slope;
        check(bool(executor.requestGraph(g)), "band routing rejected");
        Multiband reference; reference.prepare(48000);
        for (int i = 0; i < 10000; ++i) {
            RoutingSources s; s.lead = {float(.2*std::sin(i*.03)),float(.1*std::cos(i*.13))};
            const auto b = reference.process(s.lead.left,s.lead.right,count,250,4000,slope);
            audio = true; const auto out = executor.process(s,{}); audio = false;
            if (i <= 3000 || i > 3500) {
                near(out.left,b[0][0]+b[1][0]+b[2][0],2e-6,"complementary/duplicated low merge attenuated");
                near(out.right,b[0][1]+b[1][1]+b[2][1],2e-6,"band merge right mismatch");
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
void automationAndSilence() {
    Multiband split; split.prepare(48000);
    for (int i = 0; i < 20000; ++i) {
        const int bands = (i/137)%2+2;
        const float lo = i%13 == 0 ? std::numeric_limits<float>::quiet_NaN() : float(10+i%2000);
        const float hi = i%17 == 0 ? std::numeric_limits<float>::infinity() : float(3000+i%10000);
        const int slope = (i/301)%3;
        audio = true; const auto b = split.process(.1f,-.2f,bands,lo,hi,slope); audio = false;
        for (const auto& channel : b) for (float x : channel) check(std::isfinite(x),"automation poisoned crossover");
    }
    split.reset();
    for (int i = 0; i < 5000; ++i)
        for (const auto& band : split.process(0,0)) for (float x : band) check(x == 0,"reset silence failed");
    Multiband fresh; fresh.prepare(48000);
    for (int slope : {2,1,0,2}) {
        fresh.reset();
        for (int i = 0; i < 128; ++i) {
            const float x = i == 0 ? .25f : 0.f;
            check(split.process(x,-x,3,200,5000,slope) == fresh.process(x,-x,3,200,5000,slope),
                  "slope change retained crossover history");
        }
    }
    check(Multiband::latencySamples == 0 && Waveshaper::latencySamples == 0 && Equalizer::latencySamples == 0,"latency changed");
}
int main() {
    try {
        responses(); routing(); automationAndSilence();
        check(allocations == 0 && destructions == 0,"audio allocation/destruction");
        std::cout << "Multiband: LR4/LR8/LR16 magnitude, phase and nulls; routing, automation and RT ownership passed\n";
    } catch (const std::exception& e) { audio = false; std::cerr << e.what() << '\n'; return 1; }
}
