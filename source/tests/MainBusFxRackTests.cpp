#include "MainBusFxRack.h"
#include <iostream>
#include <stdexcept>

using namespace vocalstack;
namespace rack = vocalstack::mainBusFx;
namespace {
void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool sameLinks(const Graph& a, const Graph& b) {
    if (a.links.size() != b.links.size()) return false;
    for (size_t i = 0; i < a.links.size(); ++i) {
        const auto& x = a.links[i]; const auto& y = b.links[i];
        if (x.source != y.source || x.destination != y.destination || x.sourcePin != y.sourcePin || x.inputPin != y.inputPin) return false;
    }
    return true;
}
bool hasLink(const Graph& graph, uint32_t source, uint32_t destination, int inputPin = 0, int sourcePin = 0) {
    return std::any_of(graph.links.begin(), graph.links.end(), [&](const auto& link) {
        return link.source == source && link.destination == destination
            && link.inputPin == inputPin && link.sourcePin == sourcePin;
    });
}
void expectUnchanged(const rack::Edit& edit, const Graph& original, const char* message) {
    expect(!edit.changed && !edit.error.empty() && sameLinks(edit.graph, original)
        && edit.graph.nodes.size() == original.nodes.size(), message);
}
void testTuneLatency() {
    auto graphWithAux = defaultGraph(false, true);
    graphWithAux.links.push_back({2, 16, 0, 0});
    graphWithAux.links.push_back({3, 17, 0, 0});
    const auto tuneRack = rack::add(graphWithAux, NodeType::tune);
    expect(tuneRack.changed && rack::discover(tuneRack.graph).editable(),
           "Tune rack stays editable with independent auxiliary outputs");
    expect(rack::discover(tuneRack.graph).output == 13 && hasLink(tuneRack.graph, 2, 16)
           && hasLink(tuneRack.graph, 3, 17), "Main rack edits preserve independent auxiliary routes");
    expect(tuneMask(2, 2, 0) == 0x6b5, "D minor includes Bb");
    for (int rate : {44100, 48000, 88200, 96000, 176400, 192000}) {
        for (bool parallel : {true, false}) {
            Graph graph;
            graph.nodes = {{1, NodeType::lead}, {13, NodeType::output}};
            for (uint32_t id = 100; id < 105; ++id) {
                graph.nodes.push_back({id, NodeType::tune});
                graph.links.push_back({parallel || id == 100 ? 1u : id-1, id, 0, 0});
                if (parallel || id == 104) graph.links.push_back({id,13,0,0});
            }
            const int delay = rate/100 * (parallel ? 1 : 5);
            expect(RoutingExecutor::graphLatency(graph, rate) == delay, "Tune latency follows longest path");
            RoutingExecutor executor;
            executor.prepare(rate, delay);
            expect(bool(executor.requestGraph(graph)), "five Tune instances compile");
            RoutingControls controls; controls.fxAutomation = true;
            // Repeating impulses can be detected as a note. Keep the wet pitch at unity for timing.
            for (auto& fx : controls.fxSettings) {
                fx.mix = 1.f;
                fx.creative[CreativeParameter::tuneAmount] = 0.f;
            }
            for (int i = 0; i <= 3*delay+10; ++i) {
                RoutingSources src;
                if (i % (delay+3) == 0) src.lead = {.5f, -.25f};
                if (i == delay+3) for (auto& fx : controls.fxSettings) fx.mix = 0.f;
                if (i == 2*(delay+3)) for (auto& fx : controls.fxSettings) fx.enabled = false;
                const auto out = executor.process(src, controls);
                const float expected = i%(delay+3) == delay ? .5f : 0.f;
                if (std::abs(out.left-expected) >= 1e-5f) std::cerr << rate << " parallel=" << parallel << " sample=" << i << " got=" << out.left << " expected=" << expected << "\n";
                expect(std::abs(out.left-expected) < 1e-5f && std::abs(out.right+.5f*expected) < 1e-5f,
                       "Tune aligns wet, dry and live bypass in stereo");
            }
        }
    }
}
void testTuneWetPitch() {
    constexpr int rate = 48000;
    Graph graph{{{1, NodeType::lead}, {100, NodeType::tune}, {13, NodeType::output}},
                {{1, 100, 0}, {100, 13, 0}}};
    RoutingExecutor executor;
    executor.prepare(rate, rate / 100);
    expect(bool(executor.requestGraph(graph)), "Tune wet graph compiles");
    RoutingControls controls;
    controls.fxAutomation = true;
    for (int transpose : {0, 2}) {
        for (auto& fx : controls.fxSettings) {
            fx.mix = 1.f;
            fx.creative[CreativeParameter::tuneTranspose] = float(transpose);
        }
        // 225 Hz is sharp of A3. Measure the settled audio itself, not the detector.
        int crossings = 0;
        float previous = 0.f;
        for (int i = 0; i < rate; ++i) {
            const float sample = .2f * std::sin(6.283185307179586 * 225 * i / rate);
            RoutingSources src;
            constexpr float balance = .5f; // Keep the delayed history at the same balance across automation.
            src.lead = {sample, balance * sample};
            const auto out = executor.process(src, controls);
            expect(std::abs(out.right - balance * out.left) < 1e-5f, "Tune preserves stereo balance");
            if (i >= rate / 2 && previous <= 0.f && out.left > 0.f) ++crossings;
            previous = out.left;
        }
        expect(std::abs(2 * crossings - (transpose ? 247 : 220)) <= 3,
               "Tune corrects a sustained note and follows automated transpose");
    }
}
void testSerialEdits() {
    auto graph = defaultGraph();
    expect(rack::discover(graph).effects == std::vector<uint32_t>{12}, "default main Chorale");
    auto first = rack::add(graph, NodeType::granular);
    expect(first.changed && first.error.empty(), "add Granular");
    auto second = rack::add(first.graph, NodeType::granular);
    expect(second.changed, "duplicate Granular"); graph = second.graph;
    expect(rack::discover(graph).effects == std::vector<uint32_t>({12, 100, 101}), "shared stable slot IDs");
    graph.nodes.back().creative[CreativeParameter::granularPitch] = 7;
    const auto moved = rack::move(graph, 101, 0);
    expect(moved.changed && bool(RoutingExecutor::validate(moved.graph)), "valid reorder");
    expect(rack::discover(moved.graph).effects == std::vector<uint32_t>({101, 12, 100}), "signal order follows drag");
    expect(rack::find(moved.graph, 101)->creative[CreativeParameter::granularPitch] == 7, "reorder retains node settings");
    expect(rack::find(moved.graph, 100)->id == 100, "surviving automation identity unchanged");
    expect(!rack::move(moved.graph, 101, 0).changed, "no-op reorder does not publish");
    const auto removed = rack::remove(moved.graph, 12);
    expect(removed.changed && !rack::find(removed.graph, 12), "remove legacy card");
    expect(rack::discover(removed.graph).effects == std::vector<uint32_t>({101, 100}), "remove bridges only serial neighbours");
    const auto empty = rack::remove(rack::remove(removed.graph, 101).graph, 100);
    expect(rack::discover(empty.graph).editable() && rack::discover(empty.graph).effects.empty(), "empty main bus remains editable");
    expect(rack::add(empty.graph, NodeType::reverb).changed, "insert into direct Mix Output");
    expect(!rack::add(graph, NodeType::splitter).changed, "ordinary structural nodes are not rack FX");
}
void testCustomGraphSafety() {
    auto graph = rack::add(defaultGraph(), NodeType::delay).graph;
    graph.links.push_back({11, 13, 0, 0}); // deliberate dry parallel branch
    expect(bool(RoutingExecutor::validate(graph)), "parallel graph is legal Routing");
    const auto segment = rack::discover(graph);
    expect(!segment.editable() && !segment.unavailable.empty(), "parallel path explained");
    expect(segment.effects == std::vector<uint32_t>({12, 100}), "identifiable branch FX remain visible");
    for (const auto& edit : {rack::add(graph, NodeType::reverb), rack::remove(graph, 12), rack::move(graph, 100, 0)})
        expect(!edit.changed && sameLinks(edit.graph, graph) && edit.graph.nodes.size() == graph.nodes.size(), "custom graph never flattened");
    auto perVoice = defaultGraph();
    perVoice.nodes.push_back({100, NodeType::delay});
    perVoice.links.erase(perVoice.links.begin());
    perVoice.links.push_back({2, 100, 0, 0}); perVoice.links.push_back({100, 11, 1, 0});
    expect(rack::discover(perVoice).effects == std::vector<uint32_t>{12}, "per-voice FX are not rack FX");
    auto sideTap = defaultGraph(); sideTap.nodes.push_back({100, NodeType::reverb}); sideTap.links.push_back({12, 100, 0, 0});
    expect(!rack::discover(sideTap).editable(), "even a dead-end side tap blocks destructive rewrite");
    auto merged = defaultGraph(); merged.links.push_back({1, 12, 0, 0});
    expect(!rack::discover(merged).editable(), "side input into rack blocks rewriting");
    auto structural = defaultGraph(); structural.nodes[10].type = NodeType::splitter; structural.nodes[10].mainControls = false;
    expect(!rack::discover(structural).editable(), "splitter interrupts serial segment");
    auto ambiguous = defaultGraph(); RoutingNode mix{200, NodeType::mix}; mix.mainControls = true; ambiguous.nodes.push_back(mix);
    expect(!rack::discover(ambiguous).editable(), "multiple main Mix anchors rejected");
    auto missing = defaultGraph(); missing.nodes[9].mainControls = false;
    expect(!rack::discover(missing).editable(), "missing main Mix rejected");
}
void testMorphDonorEdits() {
    const auto added = rack::add(defaultGraph(), NodeType::spectralMorph);
    expect(added.changed && bool(RoutingExecutor::validate(added.graph)), "add valid Morph with default donor");
    auto graph = added.graph;
    expect(rack::find(graph, 14) && rack::find(graph, 14)->type == NodeType::sidechain
        && hasLink(graph, 14, 100, 1), "new Morph creates SIDECHAIN 14 feeding DONOR 1");
    expect(rack::discover(graph).editable()
        && rack::discover(graph).effects == std::vector<uint32_t>({12, 100}), "external donor does not disable rack");
    graph = rack::add(graph, NodeType::delay).graph;
    expect(hasLink(graph, 14, 100, 1) && hasLink(graph, 100, 101), "insert after donor-fed Morph preserves donor");
    const auto moved = rack::move(graph, 100, 0);
    expect(moved.changed && bool(RoutingExecutor::validate(moved.graph))
        && rack::discover(moved.graph).effects == std::vector<uint32_t>({100, 12, 101})
        && hasLink(moved.graph, 14, 100, 1), "reorder preserves incoming donor");
    const auto removed = rack::remove(graph, 100);
    expect(removed.changed && bool(RoutingExecutor::validate(removed.graph))
        && !rack::find(removed.graph, 100) && rack::find(removed.graph, 14)
        && !hasLink(removed.graph, 14, 100, 1) && hasLink(removed.graph, 12, 101), "remove Morph deletes donor cable and bridges main neighbours");
    const auto readded = rack::add(removed.graph, NodeType::spectralMorph);
    expect(readded.changed && readded.graph.nodes.size() == graph.nodes.size()
        && hasLink(readded.graph, 14, 100, 1), "reuse retained unconnected SIDECHAIN");

    // Existing explicit donors and saved source fanout are not defaulted or flattened.
    graph.nodes.push_back({200, NodeType::gain});
    graph.nodes.push_back({201, NodeType::sum});
    for (auto& link : graph.links)
        if (link.source == 14 && link.destination == 100) link.source = 200;
    graph.links.push_back({14, 200, 0, 0});
    graph.links.push_back({14, 201, 0, 0});
    graph.links.push_back({1, 100, 1, 0});
    expect(bool(RoutingExecutor::validate(graph)) && rack::discover(graph).editable(), "external processed and merged donors are safe");
    const auto customMoved = rack::move(graph, 100, 0);
    expect(customMoved.changed && bool(RoutingExecutor::validate(customMoved.graph))
        && hasLink(customMoved.graph, 200, 100, 1) && hasLink(customMoved.graph, 1, 100, 1)
        && hasLink(customMoved.graph, 14, 201), "reorder retains explicit donors and unrelated wiring");
    const auto customRemoved = rack::remove(graph, 100);
    expect(customRemoved.changed && bool(RoutingExecutor::validate(customRemoved.graph))
        && rack::find(customRemoved.graph, 200) && rack::find(customRemoved.graph, 14)
        && hasLink(customRemoved.graph, 14, 200) && hasLink(customRemoved.graph, 14, 201)
        && hasLink(customRemoved.graph, 12, 101), "remove preserves donor processing source and unrelated fanout");
    const auto neighbourRemoved = rack::remove(graph, 12);
    expect(neighbourRemoved.changed && hasLink(neighbourRemoved.graph, 200, 100, 1)
        && hasLink(neighbourRemoved.graph, 11, 100), "remove neighbour retains explicit donor");

    auto unwired = added.graph;
    unwired.links.erase(std::remove_if(unwired.links.begin(), unwired.links.end(),
        [](const auto& link) { return link.inputPin == 1 && link.destination == 100; }), unwired.links.end());
    const auto unchangedDonor = rack::add(unwired, NodeType::gain);
    expect(unchangedDonor.changed && !hasLink(unchangedDonor.graph, 14, 100, 1), "edits never default existing unwired Morph");
    auto tapped = added.graph; tapped.links.push_back({12, 100, 1, 0});
    expect(bool(RoutingExecutor::validate(tapped)) && !rack::discover(tapped).editable(), "rack output tapped as donor remains ambiguous");
    expectUnchanged(rack::remove(tapped, 100), tapped, "rack donor tap cannot be silently removed");
}
void testMorphDefaultDonorSafety() {
    auto graph = defaultGraph(); graph.nodes.push_back({14, NodeType::sidechain});
    const auto reused = rack::add(graph, NodeType::spectralMorph);
    expect(reused.changed && reused.graph.nodes.size() == graph.nodes.size() + 1
        && hasLink(reused.graph, 14, 100, 1), "reuse existing SIDECHAIN without duplication");
    graph.nodes.back().id = 42;
    const auto customId = rack::add(graph, NodeType::spectralMorph);
    expect(customId.changed && hasLink(customId.graph, 42, 100, 1)
        && !rack::find(customId.graph, 14), "reuse existing source identity");
    graph.nodes.push_back({200, NodeType::sum}); graph.links.push_back({42, 200, 0, 0});
    expectUnchanged(rack::add(graph, NodeType::spectralMorph), graph, "occupied SIDECHAIN refuses implicit fanout or cable theft");
    auto collision = defaultGraph(); collision.nodes.push_back({14, NodeType::sum});
    expectUnchanged(rack::add(collision, NodeType::spectralMorph), collision, "reserved source ID collision is non-destructive");

    auto nodes = defaultGraph();
    while (nodes.nodes.size() < size_t(RoutingExecutor::maxNodes - 2))
        nodes.nodes.push_back({uint32_t(200 + nodes.nodes.size()), NodeType::sum});
    const auto full = rack::add(nodes, NodeType::spectralMorph);
    expect(full.changed && full.graph.nodes.size() == size_t(RoutingExecutor::maxNodes), "Morph and new source fit exact node capacity");
    nodes.nodes.push_back({300, NodeType::sum});
    expectUnchanged(rack::add(nodes, NodeType::spectralMorph), nodes, "reserve capacity for source as well as Morph");
    nodes.nodes.back() = {14, NodeType::sidechain};
    expect(rack::add(nodes, NodeType::spectralMorph).changed, "one remaining node is enough with existing source");

    auto links = defaultGraph();
    for (uint32_t id = 200; links.links.size() < size_t(RoutingExecutor::maxLinks - 2); ++id) {
        links.nodes.push_back({id, NodeType::sum});
        for (int pin = 0; pin < 16 && links.links.size() < size_t(RoutingExecutor::maxLinks - 2); ++pin)
            links.links.push_back({1, id, pin, 0});
    }
    expect(bool(RoutingExecutor::validate(links)), "link capacity fixture valid");
    const auto atLimit = rack::add(links, NodeType::spectralMorph);
    expect(atLimit.changed && atLimit.graph.links.size() == size_t(RoutingExecutor::maxLinks), "reserve main and donor links at exact capacity");
    links.nodes.push_back({300, NodeType::sum}); links.links.push_back({1, 300, 0, 0});
    expectUnchanged(rack::add(links, NodeType::spectralMorph), links, "insufficient donor link capacity leaves graph untouched");
    expect(rack::add(links, NodeType::gain).changed, "ordinary effect only needs one extra link");
    expectUnchanged(rack::add(reused.graph, NodeType::spectralMorph), reused.graph, "second serial Morph rejected without altering first donor");
    auto serial = reused.graph;
    serial.links.erase(std::remove_if(serial.links.begin(), serial.links.end(),
        [](const auto& link) { return link.destination == 100 && link.inputPin == 1; }), serial.links.end());
    const auto overBudget = rack::add(serial, NodeType::spectralMorph);
    expectUnchanged(overBudget, serial, "latency rejection rolls back new Morph and default donor cable");
    expect(overBudget.error.find("4096") != std::string::npos, "serial Morph retains executor latency restriction");
}
void testMultibandEdits() {
    const auto added = rack::add(defaultGraph(), NodeType::crossover);
    expect(added.changed && rack::discover(added.graph).effects == std::vector<uint32_t>({12, 100}), "add one outer Multiband card");
    const auto& split = added.graph;
    for (int band = 0; band < 3; ++band) {
        expect(hasLink(split, 100, 13, 0, band), "empty bands recombine on the Output input");
        const auto segment = rack::discover(split, 100, band);
        expect(segment.editable() && segment.effects.empty(), "empty band is editable");
    }
    expect(split.nodes.size() == defaultGraph().nodes.size() + 1, "no legacy Sum helper required");
    expectUnchanged(rack::add(split, NodeType::crossover, 0, 100, 0), split, "nested Multiband refused");
    expectUnchanged(rack::add(split, NodeType::gain, 0, 100, -1), split, "invalid logical band refused");
    expectUnchanged(rack::add(split, NodeType::gain, 0, 12, 0), split, "non-crossover parent refused");

    const auto first = rack::add(split, NodeType::spectralMorph, 1u << 2, 100, 0);
    expect(first.changed && hasLink(first.graph, 14, 102, 1), "band Morph uses shared slots and keeps its donor");
    const auto second = rack::add(first.graph, NodeType::gain, 1u << 2, 100, 0);
    expect(second.changed && rack::discover(second.graph, 100, 0).effects == std::vector<uint32_t>({102, 103}), "Low follows serial order");
    const auto moved = rack::move(second.graph, 103, 0, 100, 0);
    expect(moved.changed && hasLink(moved.graph, 100, 103) && hasLink(moved.graph, 103, 102)
        && hasLink(moved.graph, 14, 102, 1) && hasLink(moved.graph, 100, 13, 0, 2), "nested reorder retains donor and other bands");
    expectUnchanged(rack::remove(moved.graph, 102), moved.graph, "a band child is not an outer peer");
    expectUnchanged(rack::remove(moved.graph, 102, 100, 2), moved.graph, "a band child is not editable from another band");

    const auto after = rack::add(moved.graph, NodeType::delay);
    expect(after.changed && hasLink(after.graph, 102, 101) && hasLink(after.graph, 100, 101, 0, 1)
        && hasLink(after.graph, 100, 101, 0, 2), "append moves all band tails to the following FX input");
    const auto outerMoved = rack::move(after.graph, 100, 0);
    expect(outerMoved.changed && rack::discover(outerMoved.graph).effects == std::vector<uint32_t>({100, 12, 101})
        && hasLink(outerMoved.graph, 11, 100) && hasLink(outerMoved.graph, 102, 12)
        && hasLink(outerMoved.graph, 103, 102), "moving Multiband carries its nested paths intact");
    const auto nextSplit = rack::add(after.graph, NodeType::crossover);
    const auto adjacent = rack::move(nextSplit.graph, 104, 1);
    expect(nextSplit.changed && adjacent.changed && rack::discover(adjacent.graph).effects == std::vector<uint32_t>({12, 104, 100, 101})
        && hasLink(adjacent.graph, 104, 100, 0, 2), "two successive outer splits can move independently");
    const auto lowRemoved = rack::remove(outerMoved.graph, 103, 100, 0);
    expect(lowRemoved.changed && hasLink(lowRemoved.graph, 100, 102)
        && hasLink(lowRemoved.graph, 14, 102, 1), "removing band head bridges only its own band");
    const auto removed = rack::remove(lowRemoved.graph, 100);
    expect(removed.changed && !rack::find(removed.graph, 100) && !rack::find(removed.graph, 102)
        && rack::find(removed.graph, 14) && hasLink(removed.graph, 11, 12)
        && rack::discover(removed.graph).effects == std::vector<uint32_t>({12, 101}), "removing the split removes owned FX, not donor source");
}
void testRoutingWiredMultiband() {
    auto graph = defaultGraph();
    graph.nodes.push_back({100, NodeType::crossover});
    graph.nodes.push_back({101, NodeType::gain});
    graph.nodes.push_back({102, NodeType::delay});
    graph.links.back() = {12, 100, 0, 0};
    graph.links.insert(graph.links.end(), {{100, 101, 0, 1}, {100, 13, 0, 0},
        {101, 102, 0, 0}, {100, 13, 0, 2}, {102, 13, 0, 0}});
    std::reverse(graph.links.begin(), graph.links.end());
    expect(rack::discover(graph).effects == std::vector<uint32_t>({12, 100})
        && rack::discover(graph, 100, 1).effects == std::vector<uint32_t>({101, 102}), "infer band membership from Routing cable order, not creation history");
    const auto clean = graph;
    graph.links.push_back({11, 13, 0, 0});
    expectUnchanged(rack::add(graph, NodeType::gain), graph, "extra main contribution to recombination is custom");
    expectUnchanged(rack::remove(graph, 101, 100, 1), graph, "nested mutation blocked for custom recombination");
    graph = clean; graph.links.push_back({1, 12, 0, 0});
    expect(!rack::discover(graph).editable() && rack::discover(graph).effects == std::vector<uint32_t>({12, 100})
        && rack::discover(graph, 100, 1).effects == std::vector<uint32_t>({101, 102}), "provable band FX stay nested in outer custom fallback");
    graph = clean; graph.nodes.push_back({103, NodeType::gain}); graph.links.push_back({101, 103, 0, 0});
    expect(bool(RoutingExecutor::validate(graph)), "shared-band fixture is legal Routing");
    expectUnchanged(rack::remove(graph, 100), graph, "outer removal cannot delete a tapped band FX");
    expectUnchanged(rack::move(graph, 102, 0, 100, 1), graph, "nested reorder cannot move a shared band FX");
    graph = clean; graph.links.push_back({100, 101, 0, 2});
    expectUnchanged(rack::remove(graph, 100), graph, "shared band stage cannot be flattened");
    graph = clean;
    graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(), [](const auto& link) {
        return link.source == 100 && link.sourcePin == 2;
    }), graph.links.end());
    expectUnchanged(rack::add(graph, NodeType::gain), graph, "incomplete three-band Routing is custom");
    for (auto& node : graph.nodes) if (node.id == 100) node.bandCount = 2;
    expect(rack::discover(graph, 100, 2).editable() && rack::discover(graph, 100, 2).effects == std::vector<uint32_t>({101, 102}),
        "two-band Routing with no stored port maps physical pin 1 to High");
    const auto expanded = rack::setBandCount(graph, 100, 3);
    expect(expanded.changed && hasLink(expanded.graph, 100, 101, 0, 2) && hasLink(expanded.graph, 100, 13, 0, 1),
        "expanding a two-path Routing split inserts an empty Mid");
}
void testDormantMid() {
    auto graph = rack::add(defaultGraph(), NodeType::crossover).graph;
    graph = rack::add(graph, NodeType::delay, 0, 100, 1).graph;
    graph = rack::add(graph, NodeType::gain, 0, 100, 2).graph;
    const auto reduced = rack::setBandCount(graph, 100, 2);
    expect(reduced.changed && rack::find(reduced.graph, 100)->bandCount == 2 && hasLink(reduced.graph, 100, 101, 0, 2)
        && hasLink(reduced.graph, 100, 102, 0, 1), "Mid goes silent and High keeps its chain");
    const auto mid = rack::discover(reduced.graph, 100, 1);
    expect(!mid.editable() && mid.effects == std::vector<uint32_t>{101}, "dormant Mid remains discoverable and read-only");
    expectUnchanged(rack::remove(reduced.graph, 101, 100, 1), reduced.graph, "dormant Mid cannot be inadvertently erased");
    const auto high = rack::add(reduced.graph, NodeType::gain, 0, 100, 2);
    expect(high.changed && hasLink(high.graph, 100, 101, 0, 2) && hasLink(high.graph, 101, 13), "two-band High edit preserves Mid cables");
    const auto restored = rack::setBandCount(high.graph, 100, 3);
    expect(restored.changed && hasLink(restored.graph, 100, 101, 0, 1) && hasLink(restored.graph, 100, 102, 0, 2)
        && rack::discover(restored.graph, 100, 1).editable()
        && rack::discover(restored.graph, 100, 2).effects == std::vector<uint32_t>({102, 103}), "restoring Mid does not affect High edits or slot identities");
    const auto removed = rack::remove(high.graph, 100);
    expect(removed.changed && !rack::find(removed.graph, 101) && !rack::find(removed.graph, 102), "removing block also removes dormant children");
}
void testMultibandUnity() {
    const auto added = rack::add(defaultGraph(false), NodeType::crossover);
    expect(added.changed, "unity fixture split added");
    auto graph = added.graph;
    for (auto& node : graph.nodes) if (node.id == 100) node.crossoverLinearPhase = true;
    for (const int count : {3, 2}) {
        if (count == 2) {
            const auto reduced = rack::setBandCount(graph, 100, 2);
            expect(reduced.changed, "unity fixture mode change accepted");
            graph = reduced.graph;
        }
        RoutingExecutor executor;
        executor.prepare(48000, Multiband::latencySamples);
        expect(bool(executor.requestGraph(graph)), "unity fixture compiles");
        RoutingControls controls; controls.mix = 0.f;
        for (int i = 0; i <= 2 * Multiband::latencySamples; ++i) {
            RoutingSources sources;
            if (i == 0) sources.lead = {.5f, -.25f};
            const auto output = executor.process(sources, controls);
            const auto expected = i == Multiband::latencySamples ? StereoSample{.5f, -.25f} : StereoSample{};
            expect(std::abs(output.left - expected.left) < 2e-6f && std::abs(output.right - expected.right) < 2e-6f,
                "complementary cables sum at unity without residual in either mode");
        }
    }
}
void testMultibandLinkCapacity() {
    auto graph = defaultGraph();
    for (uint32_t id = 200; graph.links.size() < size_t(RoutingExecutor::maxLinks - 3); ++id) {
        graph.nodes.push_back({id, NodeType::sum});
        for (int pin = 0; pin < 16 && graph.links.size() < size_t(RoutingExecutor::maxLinks - 3); ++pin)
            graph.links.push_back({1, id, pin, 0});
    }
    const auto full = rack::add(graph, NodeType::crossover);
    expect(full.changed && full.graph.links.size() == size_t(RoutingExecutor::maxLinks), "Multiband accounts for three net cables");
    expectUnchanged(rack::add(full.graph, NodeType::gain, 0, 100, 2), full.graph, "band FX share link capacity");
    graph.nodes.push_back({300, NodeType::sum}); graph.links.push_back({1, 300, 0, 0});
    expectUnchanged(rack::add(graph, NodeType::crossover), graph, "short link budget cannot partly insert Multiband");
}
void testCapacityAndReuse() {
    auto graph = defaultGraph();
    for (int i = 0; i < 15; ++i) {
        const auto edit = rack::add(graph, NodeType::gain); expect(edit.changed, "shared pool has free slot"); graph = edit.graph;
    }
    expect(!rack::capacityProblem(graph).empty(), "shared capacity explained");
    expect(!rack::add(graph, NodeType::granular).changed, "rack cannot exceed FX allowance");
    graph = rack::remove(graph, 105).graph;
    const auto reused = rack::add(graph, NodeType::granular);
    expect(reused.changed && rack::find(reused.graph, 105)->type == NodeType::granular, "reuse vacant shared slot only");
    expect(rack::find(reused.graph, 105)->creative[CreativeParameter::granularPitch] == -7, "new slot settings start at defaults");
}
}
int main() {
    try {
        testTuneLatency(); testTuneWetPitch(); testSerialEdits(); testCustomGraphSafety(); testMorphDonorEdits(); testMorphDefaultDonorSafety();
        testMultibandEdits(); testRoutingWiredMultiband(); testDormantMid(); testMultibandUnity();
                testMultibandLinkCapacity(); testCapacityAndReuse();
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "Main Bus FX rack topology tests passed\n";
}
