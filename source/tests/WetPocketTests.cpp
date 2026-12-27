#include "Routing.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <stdexcept>
namespace { thread_local bool audio = false; unsigned allocations = 0, destructions = 0;
void check(bool x, const char* message) { if (!x) throw std::runtime_error(message); }
}
void* operator new(std::size_t n) { if (audio) ++allocations; if (auto* p = std::malloc(n ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { if (audio && p) ++destructions; std::free(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }
using namespace vocalstack;
RoutingNode effect(std::uint32_t id, NodeType type, float mix) {
    using P = CreativeParameter;
    RoutingNode node{id, type};
    node.mix = node.waveshaper.mix = mix;
    switch (type) {
    case NodeType::granular:
        node.creative[P::granularSize] = 40;
        node.creative[P::granularPosition] = 25;
        node.creative[P::granularDensity] = 35;
        break;
    case NodeType::delay:
        node.creative[P::delayTime] = 31;
        node.creative[P::delaySync] = 0;
        node.creative[P::delayFeedback] = 35;
        break;
    case NodeType::reverb:
        node.creative[P::reverbPredelay] = 11;
        node.creative[P::reverbDecay] = .48f;
        break;
    case NodeType::waveshaper: node.waveshaper.driveDb = 9; break;
    case NodeType::gain: node.utility[UtilityParameter::gainDb] = -6; break;
    case NodeType::equalizer: node.eq.bands[0] = {true, 350, -9, .707f, 0}; break;
    case NodeType::spectralMorph: node.spectralMorph.morph = .65f; break;
    default: break;
    }
    return node;
}
Graph pocket(float mix, NodeType owner = NodeType::granular, NodeType insert = NodeType::delay) {
    auto child = effect(101, insert, 1);
    child.wetOwner = 100;
    return {{{1, NodeType::lead}, effect(100, owner, mix), child, {13, NodeType::output}},
            {{1, 100, 0}, {100, 13, 0}}};
}
StereoSample signal(int position, double rate, bool mono = false) {
    if (position < 0 || position >= int(rate * .3)) return {};
    constexpr double tau = 6.283185307179586;
    const float left = .2f * std::sin(float(position * 123. * tau / rate));
    return {left, mono ? left : .13f * std::cos(float(position * 467. * tau / rate))};
}
void near(StereoSample actual, StereoSample expected, const char* message) {
    check(std::abs(actual.left - expected.left) < 2.e-6f &&
          std::abs(actual.right - expected.right) < 2.e-6f, message);
}
void contracts() {
    const auto graph = pocket(1);
    check(bool(RoutingExecutor::validate(graph)), "Granular wet Delay rejected");
    auto bad = graph; bad.nodes[2].wetOwner = 999;
    check(!RoutingExecutor::validate(bad), "orphan wet insert accepted");
    check(bool(RoutingExecutor::validate(pocket(1, NodeType::reverb, NodeType::delay))), "Reverb owner rejected");
    check(bool(RoutingExecutor::validate(pocket(1, NodeType::delay, NodeType::reverb))), "Reverb insert rejected");
    bad = graph; bad.nodes[1].type = NodeType::crossover;
    check(!RoutingExecutor::validate(bad), "Crossover owner accepted");
    bad = graph; bad.nodes[2].type = NodeType::crossover;
    check(!RoutingExecutor::validate(bad), "Crossover insert accepted");
    bad = pocket(1, NodeType::gain, NodeType::spectralMorph);
    check(bool(RoutingExecutor::validate(bad)), "Morph wet insert rejected");
    bad.nodes.push_back({sidechainNodeId, NodeType::sidechain});
    bad.links.push_back({sidechainNodeId, 101, 1});
    check(!RoutingExecutor::validate(bad), "donor cable into Morph wet insert accepted");
    bad = pocket(1, NodeType::spectralMorph, NodeType::spectralMorph);
    check(!RoutingExecutor::validate(bad), "nested Morphs exceeded fixed latency budget");
    bad = graph; bad.links.push_back({1, 101, 0});
    check(!RoutingExecutor::validate(bad), "canvas input into owned insert accepted");
    bad = graph; bad.links.push_back({101, 13, 0});
    check(!RoutingExecutor::validate(bad), "wet insert can leak into main output");
    bad = graph; auto child = bad.nodes[2]; child.id = 102; bad.nodes.push_back(child);
    check(!RoutingExecutor::validate(bad), "two children in one wet pocket accepted");
    bad.nodes.back().wetOwner = 101;
    check(!RoutingExecutor::validate(bad), "wet insert owning another insert accepted");
}
void render(double rate, bool mono, NodeType owner, NodeType insert) {
    const auto wetGraph = pocket(1, owner, insert);
    const int latency = routingDeclaredLatency(owner) + routingDeclaredLatency(insert);
    check(RoutingExecutor::graphLatency(wetGraph) == latency, "incorrect pocket latency");
    auto nested = std::make_unique<RoutingExecutor>();
    auto serial = std::make_unique<RoutingExecutor>();
    auto dry = std::make_unique<RoutingExecutor>();
    auto partial = std::make_unique<RoutingExecutor>();
    auto bypass = std::make_unique<RoutingExecutor>();
    auto noInsert = std::make_unique<RoutingExecutor>();
    auto silent = std::make_unique<RoutingExecutor>();
    auto ownerBypass = std::make_unique<RoutingExecutor>();
    for (auto* processor : {nested.get(), serial.get(), dry.get(), partial.get(), bypass.get(), noInsert.get(), silent.get(), ownerBypass.get()})
        processor->prepare(rate, latency);
    check(bool(nested->requestGraph(wetGraph)), "nested compile");
    auto serialGraph = wetGraph;
    serialGraph.nodes[2].wetOwner = 0;
    serialGraph.links = {{1, 100, 0}, {100, 101, 0}, {101, 13, 0}};
    check(bool(serial->requestGraph(serialGraph)), "serial reference compile");
    const auto dryGraph = pocket(0, owner, insert);
    check(RoutingExecutor::graphLatency(dryGraph) == latency, "zero Mix discarded prepared latency");
    check(bool(dry->requestGraph(dryGraph)), "dry compile");
    check(bool(partial->requestGraph(pocket(.3f, owner, insert))), "partial compile");
    auto bypassGraph = wetGraph; bypassGraph.nodes[2].enabled = false;
    check(RoutingExecutor::graphLatency(bypassGraph) == routingDeclaredLatency(owner), "disabled insert still contributes prepared latency");
    check(bool(bypass->requestGraph(bypassGraph)), "bypassed insert compile");
    auto plain = wetGraph; plain.nodes.erase(plain.nodes.begin() + 2);
    check(bool(noInsert->requestGraph(plain)), "unowned reference compile");
    check(bool(silent->requestGraph(wetGraph)), "silence compile");
    auto ownerOff = wetGraph; ownerOff.nodes[1].enabled = false;
    check(RoutingExecutor::graphLatency(ownerOff) == routingDeclaredLatency(insert), "owner bypass discarded insert latency");
    check(bool(ownerBypass->requestGraph(ownerOff)), "bypassed owner compile");
    RoutingSources sources; RoutingControls controls;
    double wetEnergy = 0, leftDifference = 0, rightDifference = 0;
    // The sample API is block-independent; these chunks model irregular host boundaries.
    constexpr int blocks[]{1, 137, 3, 511, 17, 63, 257};
    int position = 0, block = 0;
    while (position < int(rate * .7)) {
        const int count = blocks[block++ % 7];
        audio = true;
        for (int j = 0; j < count; ++j, ++position) {
            sources.lead = signal(position, rate, mono);
            const auto aligned = signal(position - latency, rate, mono);
            const auto a = nested->process(sources, controls), b = serial->process(sources, controls);
            const auto d = dry->process(sources, controls), p = partial->process(sources, controls);
            const auto x = bypass->process(sources, controls), y = noInsert->process(sources, controls);
            const auto z = silent->process(RoutingSources{}, controls);
            const auto off = ownerBypass->process(sources, controls);
            check(std::isfinite(a.left) && std::isfinite(a.right), "nonfinite pocket output");
            near(a, b, "wet pocket differs from serial fully-wet reference");
            check(d.left == aligned.left && d.right == aligned.right, "wet insert leaked into or misaligned the dry path");
            near(p, {aligned.left + .3f * (a.left - aligned.left), aligned.right + .3f * (a.right - aligned.right)},
                 "owner Mix did not control entire wet pocket");
            near(x, y, "insert bypass changed the owner output or latency");
            check(off.left == aligned.left && off.right == aligned.right, "owner bypass did not preserve aligned dry");
            check(z.left == 0 && z.right == 0, "silence generated output");
            wetEnergy += double(a.left) * a.left + double(a.right) * a.right;
            leftDifference += std::abs(a.left - y.left);
            rightDifference += std::abs(a.right - y.right);
        }
        audio = false;
    }
    check(wetEnergy > 1.e-5 && leftDifference > .01 && rightDifference > .01, "wet reference was vacuous");
    for (auto* processor : {nested.get(), serial.get(), dry.get(), partial.get()}) processor->reset();
    check(!allocations && !destructions, "audio-thread allocation or reclamation");
}
void donorlessMorph() {
    constexpr double rate = 48000;
    constexpr int latency = SpectralMorph::latencySamples;
    auto graph = pocket(1, NodeType::gain, NodeType::spectralMorph);
    graph.nodes[1].utility[UtilityParameter::gainDb] = 0;
    graph.nodes[2].spectralMorph.morph = 1;
    graph.nodes[2].spectralMorph.freeze = true;
    graph.nodes.push_back({sidechainNodeId, NodeType::sidechain});
    auto processor = std::make_unique<RoutingExecutor>();
    processor->prepare(rate);
    check(!processor->requestGraph(graph), "Morph insert accepted without a latency reserve");
    processor->prepare(rate, latency);
    check(bool(processor->requestGraph(graph)), "donorless Morph pocket compile");

    RoutingSources sources;
    sources.sidechainAvailable = true;
    sources.sidechain = {.7f, -.8f};
    RoutingControls controls;
    controls.fxAutomation = true;
    auto& owner = controls.fxSettings[routingFxSlot(100)];
    owner.mix = 1;
    auto& child = controls.fxSettings[routingFxSlot(101)];
    child.mix = 1;
    child.spectralMorph = graph.nodes[2].spectralMorph;
    constexpr int liveBypassAt = latency * 3;
    audio = true;
    for (int i = 0; i < liveBypassAt + 1024; ++i) {
        sources.lead = signal(i, rate);
        child.enabled = i < liveBypassAt;
        const auto actual = processor->process(sources, controls);
        const auto expected = child.enabled ? StereoSample{} : signal(i - latency, rate);
        near(actual, expected, "Morph acquired a donor or live bypass lost stereo alignment");
    }
    audio = false;
    const auto frame = processor->spectralSnapshots()[routingFxSlot(101)];
    check(frame.nodeId == 101 && frame.spectrum.revision > 0, "owned Morph did not publish analysis");
    check(!frame.spectrum.donorConnected && frame.spectrum.capturePending && !frame.spectrum.frozen,
          "owned Morph fulfilled Freeze without a donor cable");
    check(processor->additionalLatencySamples() == latency, "live bypass changed prepared reserve");
}

namespace {
constexpr std::uint32_t wetOwnerId = 100, firstInsert = 101, secondInsert = 102;
constexpr std::uint32_t wetIn = 200, wetOut = 201;
constexpr double explicitRate = 48000;

Graph explicitPocket(float mix = 1, NodeType last = NodeType::waveshaper, float lastMix = 1) {
    auto first = effect(firstInsert, NodeType::gain, 1);
    auto second = effect(secondInsert, last, lastMix);
    RoutingNode in{wetIn, NodeType::wetInput}, out{wetOut, NodeType::wetOutput};
    first.wetOwner = second.wetOwner = in.wetOwner = out.wetOwner = wetOwnerId;
    return {{{1, NodeType::lead}, effect(wetOwnerId, NodeType::gain, mix),
             {13, NodeType::output}, second, first, in, out},
            {{1, wetOwnerId, 0}, {wetOwnerId, 13, 0},
             {wetIn, firstInsert, 0}, {firstInsert, secondInsert, 0}, {secondInsert, wetOut, 0}}};
}

void explicitContracts() {
    const auto graph = explicitPocket();
    check(bool(RoutingExecutor::validate(graph)), "manual wet chain rejected");
    auto bad = graph;
    bad.links.push_back({1, firstInsert, 0});
    check(!RoutingExecutor::validate(bad), "canvas cable into explicit pocket accepted");
    bad = graph;
    bad.links.push_back({secondInsert, 13, 0});
    check(!RoutingExecutor::validate(bad), "explicit pocket cable to canvas accepted");
    bad = graph;
    bad.links.push_back({secondInsert, firstInsert, 0});
    check(!RoutingExecutor::validate(bad), "cycle inside explicit pocket accepted");
    bad = graph;
    bad.links.push_back({wetOut, firstInsert, 0});
    check(!RoutingExecutor::validate(bad), "Wet Out used as a cable source");
    bad = graph;
    auto duplicate = bad.nodes.back(); duplicate.id = 202;
    bad.nodes.push_back(duplicate);
    check(!RoutingExecutor::validate(bad), "duplicate Wet Out accepted");
    bad = graph;
    bad.links.pop_back();
    bad.nodes.pop_back();
    check(!RoutingExecutor::validate(bad), "explicit pocket missing Wet Out accepted");

    auto twoPockets = graph;
    auto otherIn = RoutingNode{202, NodeType::wetInput};
    auto otherOut = RoutingNode{203, NodeType::wetOutput};
    otherIn.wetOwner = otherOut.wetOwner = 103;
    twoPockets.nodes.push_back(effect(103, NodeType::gain, 1));
    twoPockets.nodes.push_back(otherIn);
    twoPockets.nodes.push_back(otherOut);
    twoPockets.links.push_back({202, 203, 0});
    check(bool(RoutingExecutor::validate(twoPockets)), "separate explicit pockets rejected");
    twoPockets.links.push_back({secondInsert, 203, 0});
    check(!RoutingExecutor::validate(twoPockets), "cable between different wet pockets accepted");
}

void explicitRender() {
    const auto graph = explicitPocket();
    auto nested = std::make_unique<RoutingExecutor>();
    auto serial = std::make_unique<RoutingExecutor>();
    nested->prepare(explicitRate);
    serial->prepare(explicitRate);
    check(bool(nested->requestGraph(graph)), "manual wet chain compile");

    auto flat = graph;
    flat.nodes.resize(flat.nodes.size() - 2);
    for (auto& node : flat.nodes) node.wetOwner = 0;
    flat.links = {{1, wetOwnerId, 0}, {wetOwnerId, firstInsert, 0},
                  {firstInsert, secondInsert, 0}, {secondInsert, 13, 0}};
    check(bool(serial->requestGraph(flat)), "flat reference compile");
    const float gain = std::pow(10.f, -6.f / 20.f);
    RoutingSources sources;
    RoutingControls controls;
    double energy = 0, difference = 0;
    audio = true;
    for (int i = 0; i < 2048; ++i) {
        sources.lead = signal(i, explicitRate);
        const auto actual = nested->process(sources, controls);
        near(actual, serial->process(sources, controls), "explicit wet chain differs from serial cable order");
        energy += std::abs(actual.left) + std::abs(actual.right);
        difference += std::abs(actual.left - gain * sources.lead.left)
                    + std::abs(actual.right - gain * sources.lead.right);
    }
    audio = false;
    check(energy > .01 && difference > .01, "manual wet chain reference was vacuous");

    const auto checkAfterEdit = [&](bool connected) {
        audio = true;
        for (int i = 0; i < 2048; ++i) {
            sources.lead = signal(i, explicitRate);
            const auto actual = nested->process(sources, controls);
            if (i < 1024) continue; // Allow the live graph de-click to settle.
            const auto expected = connected ? StereoSample{gain * sources.lead.left, gain * sources.lead.right}
                                            : StereoSample{};
            near(actual, expected, connected ? "unconnected FX changed the direct wet path"
                                            : "disconnecting Wet Out kept the wet path audible");
        }
        audio = false;
    };
    auto disconnected = graph;
    disconnected.links.pop_back(); // Keep the fed FX chain, unplug only Wet Out.
    check(bool(nested->requestGraph(disconnected)), "disconnecting Wet Out rejected");
    checkAfterEdit(false);

    auto direct = graph;
    direct.links = {{1, wetOwnerId, 0}, {wetOwnerId, 13, 0}, {wetIn, wetOut, 0}};
    check(bool(nested->requestGraph(direct)), "direct wet cable with unconnected FX rejected");
    checkAfterEdit(true);
}

void explicitLatency() {
    constexpr int latency = SpectralMorph::latencySamples;
    constexpr float mix = .25f;
    // At zero local Mix, Morph is a transparent delay and must still reserve
    // latency. The two gains make the owner's wet and dry signals distinct.
    const auto graph = explicitPocket(mix, NodeType::spectralMorph, 0);
    check(RoutingExecutor::graphLatency(graph) == latency, "explicit Wet Out path lost Morph latency");
    const auto dryGraph = explicitPocket(0, NodeType::spectralMorph, 0);
    check(RoutingExecutor::graphLatency(dryGraph) == latency, "zero owner Mix discarded explicit path latency");
    auto deadEnd = graph;
    deadEnd.links.back() = {firstInsert, wetOut, 0}; // Morph receives input but cannot reach Wet Out.
    check(RoutingExecutor::graphLatency(deadEnd) == 0, "dead-end wet Morph reserved output latency");

    auto partial = std::make_unique<RoutingExecutor>();
    auto dry = std::make_unique<RoutingExecutor>();
    auto unreserved = std::make_unique<RoutingExecutor>();
    unreserved->prepare(explicitRate);
    check(!unreserved->requestGraph(graph), "connected wet Morph compiled without a latency reserve");
    check(bool(unreserved->requestGraph(deadEnd)), "dead-end wet Morph required a latency reserve");
    partial->prepare(explicitRate, latency);
    dry->prepare(explicitRate, latency);
    check(bool(partial->requestGraph(graph)), "explicit partial Mix compile");
    check(bool(dry->requestGraph(dryGraph)), "explicit dry compile");

    const float gain = std::pow(10.f, -6.f / 20.f);
    const float mixed = (1 - mix) + mix * gain * gain;
    RoutingSources sources;
    RoutingControls controls;
    audio = true;
    for (int i = 0; i < latency + 2048; ++i) {
        sources.lead = signal(i, explicitRate);
        const auto aligned = signal(i - latency, explicitRate);
        near(dry->process(sources, controls), aligned, "explicit pocket dry path not aligned to Wet Out");
        near(partial->process(sources, controls), {mixed * aligned.left, mixed * aligned.right},
             "explicit owner Mix did not combine latency-aligned stereo wet and dry");
        near(unreserved->process(sources, controls), {mixed * sources.lead.left, mixed * sources.lead.right},
             "dead-end wet Morph delayed or changed the audible path");
    }
    audio = false;
}
}

void spatialEqWetPocket() {
    auto graph = explicitPocket();
    auto& eq = graph.nodes[1];
    eq.type = NodeType::spatialEq;
    auto& band = eq.spatialEq.bands[0];
    band.active = band.enabled = true;
    band.frequency = 350;
    band.gainDb = -9;

    auto flat = graph;
    flat.nodes.resize(flat.nodes.size() - 2);
    for (auto& node : flat.nodes) node.wetOwner = 0;
    flat.links = {{1, wetOwnerId, 0}, {wetOwnerId, firstInsert, 0},
                  {firstInsert, secondInsert, 0}, {secondInsert, 13, 0}};
    auto nested = std::make_unique<RoutingExecutor>();
    auto serial = std::make_unique<RoutingExecutor>();
    nested->prepare(explicitRate);
    serial->prepare(explicitRate);
    check(bool(nested->requestGraph(graph)), "3D EQ wet pocket rejected");
    check(bool(serial->requestGraph(flat)), "3D EQ serial reference rejected");

    RoutingSources sources;
    RoutingControls controls;
    for (int i = 0; i < 2048; ++i) {
        sources.lead = signal(i, explicitRate);
        near(nested->process(sources, controls), serial->process(sources, controls),
             "3D EQ wet pocket differs from serial reference");
    }
    eq.enabled = false;
    check(bool(nested->requestGraph(graph)), "3D EQ bypass graph rejected");
    for (int i = 0; i < 26000; ++i) {
        sources.lead = signal(i % 4096, explicitRate);
        const auto actual = nested->process(sources, controls);
        // The existing 25 ms smoothing time constant needs time to settle.
        if (i >= 24000) near(actual, sources.lead, "3D EQ bypass leaked wet pocket output");
    }
}

void legacyChorale() {
    constexpr double rate = 48000;
    auto processor = std::make_unique<RoutingExecutor>();
    processor->prepare(rate);
    Chorale reference;
    reference.prepare(rate);
    RoutingControls controls;
    controls.mix = 0;
    controls.choraleMix = .42f;
    controls.choraleMotion = .72f;
    RoutingSources sources;
    double difference = 0;
    audio = true;
    for (int i = 0; i < 17000; ++i) {
        controls.choraleOn = i < 8000;
        controls.fxAutomation = i >= 4000;
        controls.fxSettings[0].enabled = !controls.choraleOn;
        controls.fxSettings[0].mix = 1;
        sources.lead = signal(i, rate);
        auto expected = sources.lead;
        reference.process(expected.left, expected.right, controls.choraleOn, controls.choraleMix, controls.choraleMotion);
        near(processor->process(sources, controls), expected, "legacy Chorale controls or bypass changed routed audio");
        difference += std::abs(expected.left - sources.lead.left);
    }
    audio = false;
    check(difference > .01, "legacy Chorale reference was vacuous");
}

int main() {
    const char* test = "graph contracts";
    try {
        contracts();
        test = "explicit wet graph contracts";
        explicitContracts();
        test = "explicit wet graph rendering and disconnects";
        explicitRender();
        test = "explicit wet graph latency";
        explicitLatency();
        test = "3D EQ wet pocket";
        spatialEqWetPocket();
        test = "Granular -> Delay";
        for (double rate : {44100., 48000., 96000.})
            for (bool mono : {false, true}) render(rate, mono, NodeType::granular, NodeType::delay);
        struct Pair { const char* name; NodeType owner, insert; };
        constexpr Pair pairs[] = {
            {"Delay -> Reverb", NodeType::delay, NodeType::reverb},
            {"Reverb -> Chorale", NodeType::reverb, NodeType::chorale},
            {"Waveshaper -> Gain", NodeType::waveshaper, NodeType::gain},
            {"Gain -> EQ", NodeType::gain, NodeType::equalizer},
            {"Gain -> Morph", NodeType::gain, NodeType::spectralMorph},
            {"Morph -> Gain", NodeType::spectralMorph, NodeType::gain},
        };
        for (const auto& pair : pairs) {
            test = pair.name;
            render(48000, false, pair.owner, pair.insert);
        }
        test = "donorless Morph";
        donorlessMorph();
        test = "legacy Chorale";
        legacyChorale();
        check(!allocations && !destructions, "audio-thread allocation or reclamation");
        std::cout << "Wet-pocket graph, stereo rendering, Morph latency/donor and legacy Chorale checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        audio = false;
        std::cerr << test << ": " << e.what() << '\n';
        return 1;
    }
}
