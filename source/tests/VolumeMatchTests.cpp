#include "VocalEngine.h"
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace vocalstack;
using Status = VolumeMatchStatus;
namespace {
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void near(float value, float expected, float tolerance, const char* message) {
    check(std::isfinite(value) && std::abs(value - expected) <= tolerance, message);
}
Graph effectGraph(NodeType type) {
    return {{{1, NodeType::lead}, {100, type}, {13, NodeType::output}}, {{1, 100, 0}, {100, 13, 0}}};
}
VolumeMatchSnapshot fxSnapshot(RoutingExecutor& r, const RoutingControls& c) {
    return volume_match::unpack(r.volumeMatchSnapshots(c)[1]);
}
const RoutingSources source{{.2f, -.1f}};

void gainAndGate() {
    RoutingExecutor r;
    r.prepare(48000);
    check(bool(r.requestGraph(effectGraph(NodeType::gain))), "Gain graph rejected");
    RoutingControls c;
    c.fxAutomation = true;
    auto& fx = c.fxSettings[1];
    fx.mix = .25f;
    fx.utility.values[size_t(UtilityParameter::gainDb)] = 12;
    const float expected = .2f * (.75f + .25f * std::pow(10.f, .6f));
    near(r.process(source, c).left, expected, 1.e-6f, "Match Off altered the Gain/Mix law");
    c.volumeMatchEnabled[1] = true;
    const float first = r.process(source, c).left;
    check(first < expected && first > .2f, "Match didn't fade in");
    for (int i = 0; i < 960; ++i) r.process(source, c);
    near(r.process(source, c).left, .2f, 1.e-6f, "Partial-Mix Gain was not exactly compensated");
    check(fxSnapshot(r, c).status == Status::matched, "Exact Gain match did not capture trim");
    fx.mix = 0;
    for (int i = 0; i < 10000; ++i) r.process(source, c);
    near(r.process(source, c).left, .2f * .2f / expected, 1.e-6f, "Match was tied to Mix rather than the effect output");
    c.volumeMatchEnabled[1] = false;
    for (int i = 0; i < 960; ++i) r.process(source, c);
    check(r.process(source, c).left == source.lead.left, "Match Off did not settle to bit-exact dry");
    c.volumeMatchRequests[1] = volume_match::command(0, volume_match::clear);
    c.volumeMatchEnabled[1] = true;
    fx.mix = 1;
    fx.utility.values[size_t(UtilityParameter::gainDb)] = -120;
    for (int i = 0; i < 48000; ++i) r.process(source, c);
    check(r.process(source, c).left == 0 && !fxSnapshot(r, c).hasTrim, "Gain Match undid exact mute");

    check(bool(r.requestGraph(effectGraph(NodeType::gate))), "Gate graph rejected");
    fx.utility.values[size_t(UtilityParameter::gateThreshold)] = -10;
    fx.utility.values[size_t(UtilityParameter::gateRange)] = 6; // Closed output remains well above the RMS floor.
    fx.utility.values[size_t(UtilityParameter::gateHold)] = 0;
    for (int i = 0; i < 96000; ++i) r.process(source, c);
    check(!fxSnapshot(r, c).hasTrim, "A closed gate contributed to learning");
    fx.utility.values[size_t(UtilityParameter::gateThreshold)] = -40;
    for (int i = 0; i < 96000; ++i) r.process(source, c);
    const auto open = fxSnapshot(r, c);
    check(open.status == Status::matched, "An open gate did not learn from sustained material");
    near(open.trimDb, 0, .1f, "Open gate picked up closed-gate attenuation");
}

void delayEligibility() {
    RoutingExecutor r;
    r.prepare(48000);
    check(bool(r.requestGraph(effectGraph(NodeType::delay))), "Delay graph rejected");
    RoutingControls c;
    c.fxAutomation = c.volumeMatchEnabled[1] = true;
    auto& fx = c.fxSettings[1];
    fx.mix = .6f;
    fx.creative.values[size_t(CreativeParameter::delayTime)] = 1500;
    fx.creative.values[size_t(CreativeParameter::delayFeedback)] = 80;
    for (int i = 0; i < 60000; ++i) r.process(source, c);
    check(!fxSnapshot(r, c).hasTrim, "Delay learned before its first echo");
    float peak = 0;
    for (int i = 0; i < 160000; ++i) peak = std::max(peak, std::abs(r.process({}, c).left));
    check(peak > .01f && !fxSnapshot(r, c).hasTrim, "A substantial tail learned without source activity");

    FixedVolumeMatch matcher;
    matcher.prepare(10000);
    matcher.configure(true, 0);
    using Profile = FixedVolumeMatch::Profile;
    float transition = 1.f;
    for (int i = 0; i < 10000; ++i)
        transition = matcher.process(.2f, .2f, .1f, .1f, true, true, Profile::diffuse);
    check(transition > 1.f && transition < 2.f, "Diffuse correction skipped its fade");
    for (int i = 0; i < 20000; ++i)
        check(matcher.process(0, 0, .1f, .1f, true, true, Profile::diffuse) == transition,
              "The automatic fade changed the tail without active input");
    matcher.configure(true, volume_match::command(0, volume_match::relearn));
    for (int i = 0; i < 10000; ++i)
        matcher.process(.2f, .2f, .005f, .005f, true, true, Profile::diffuse);
    const auto weak = matcher.snapshot();
    check(weak.status == Status::learning && weak.hasTrim, "Weak wet-only signal replaced the held trim");
    near(weak.trimDb, 6.0206f, .001f, "Unreliable learning changed the trim");
}

void master(double rate, int channels, int latency) {
    Settings s;
    s.levelOn = s.doubleOn = s.formantOn = false;
    s.outputGainDb = 6;
    VocalEngine engine;
    engine.prepare(rate, channels, channels, s, latency, false);
    check(bool(engine.requestGraph(effectGraph(NodeType::gain))), "Master test graph rejected");
    s.fxAutomation = true;
    s.fxSettings[1].mix = 1;
    s.fxSettings[1].utility.values[size_t(UtilityParameter::gainDb)] = 4;
    constexpr std::array<int, 5> blockSizes{1, 7, 137, 511, 63};
    std::array<float, 511> leftIn{}, rightIn{}, leftOut{}, rightOut{};
    const float* inputs[]{leftIn.data(), rightIn.data()};
    float* outputs[]{leftOut.data(), rightOut.data()};
    auto render = [&](double seconds, bool silence = false, bool bypass = false) {
        int remaining = int(seconds * rate);
        int block = 0;
        leftIn.fill(silence ? 0 : .2f);
        rightIn.fill(silence ? 0 : -.15f);
        while (remaining > 0) {
            const int n = std::min(remaining, blockSizes[size_t(block++) % blockSizes.size()]);
            engine.process(inputs, outputs, n, s, bypass);
            for (int i = 0; i < n; ++i)
                check(std::isfinite(leftOut[i]) && (channels == 1 || std::isfinite(rightOut[i])), "Nonfinite master output");
            remaining -= n;
        }
        return leftOut[0];
    };
    auto state = [&] { return volume_match::unpack(engine.masterGainMatchSnapshot()); };
    near(render(.25), .6324555f, 2.e-5f, "Master Off altered final output");
    s.masterGainMatch = true;
    render(1.1, true);
    check(state().status == Status::learning && !state().hasTrim, "Master matched silence");
    near(render(1.25), .2f, 2.e-5f, "Master trim did not match the full chain");
    near(state().trimDb, -10, .001f, "Wrong master held trim");
    engine.resetMeters();
    render(.05);
    near(engine.meters().output[0].maxPeak, .2f, 2.e-5f, "Out meter is upstream of Gain Match");
    check(engine.latency() == latency, "Master trim changed latency");
    near(render(.4, false, true), .2f, 1.e-6f, "Host bypass changed latency-aligned dry gain");
    s.masterGainMatch = false;
    near(render(.3), .6324555f, 2.e-5f, "Master Off failed to restore unmatched output");
    check(state().status == Status::off && state().hasTrim, "Master Off lost held trim");
    s.outputGainDb = 0;
    s.masterGainMatch = true;
    near(render(1.25), .1002374f, 2.e-5f, "Turning master back on relearned after chain change");
    s.masterGainMatchRequest = volume_match::command(0, volume_match::relearn);
    render(.5, true);
    check(state().status == Status::learning, "Master Relearn request did not restart learning");
    near(state().trimDb, -10, .001f, "Relearn in silence discarded a valid correction");
    near(render(1.25), .2f, 2.e-5f, "Master did not relearn after chain change");
    near(state().trimDb, -4, .001f, "Master relearned wrong trim");
    s.fxVolumeMatch[1] = true;
    near(render(.2), .126191f, 2.e-5f, "Per-FX match changed the held master correction");
    near(state().trimDb, -4, .001f, "Master chased FX match");
}

void benchmark() {
    using Clock = std::chrono::steady_clock;
    constexpr int samples = 480000;
    for (bool enabled : {false, true}) {
        RoutingExecutor r;
        r.prepare(48000);
        check(bool(r.requestGraph(effectGraph(NodeType::gate))), "Benchmark graph rejected");
        RoutingControls c;
        c.fxAutomation = true;
        c.fxSettings[1].mix = 1;
        c.volumeMatchEnabled[1] = enabled;
        // Weak output never passes admission, so the On run measures learning, not holding.
        c.fxSettings[1].utility.values[size_t(UtilityParameter::gateThreshold)] = -5.f;
        float checksum = 0;
        r.beginSpan();
        const auto start = Clock::now();
        for (int i = 0; i < samples; ++i) checksum += r.process(source, c, false).left;
        const auto ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
        std::cout << (enabled ? "Learning " : "Off ") << ns / samples << " ns/stereo frame; checksum " << checksum << '\n';
    }
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark") { benchmark(); return 0; }
        gainAndGate();
        delayEligibility();
        master(44100, 1, 0);
        master(48000, 2, 4096);
        master(96000, 2, 0);
        std::cout << "Volume Match backend tests passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
