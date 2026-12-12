#include "../src/Routing.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

int main() {
    try {
        using namespace vocalstack;
        Graph graph;
        graph.nodes = {{1,NodeType::lead}, {2,NodeType::voice,0}, {3,NodeType::voice,1},
                       {13,NodeType::output}, {16,NodeType::output}, {17,NodeType::output}};
        graph.links = {{1,13,0}, {2,16,0}, {3,17,0}};
        RoutingExecutor routing;
        routing.prepare(48000, 0);
        if (!routing.requestGraph(graph)) throw std::runtime_error("three-output graph rejected");
        RoutingSources input;
        input.lead = {.1f,.2f}; input.voices[0] = {.3f,.4f}; input.voices[1] = {.5f,.6f};
        input.activity[0] = input.activity[1] = 1.f;
        StereoSample main{};
        for (int i=0; i<2000; ++i) main = routing.process(input, {});
        const auto auxiliary = routing.auxiliaryOutputs();
        const auto near = [](float x,float y) { return std::abs(x-y) < 1e-5f; };
        if (!near(main.left,.1f) || !near(main.right,.2f) ||
            !near(auxiliary[0].left,.3f) || !near(auxiliary[0].right,.4f) ||
            !near(auxiliary[1].left,.5f) || !near(auxiliary[1].right,.6f))
            throw std::runtime_error("output buses did not preserve distinct stereo sources");
        Graph latencyGraph;
        latencyGraph.nodes = {{1,NodeType::lead}, {13,NodeType::output}, {16,NodeType::output},
                              {100,NodeType::tune}};
        latencyGraph.links = {{1,13,0}, {1,100,0}, {100,16,0}};
        RoutingExecutor delayed;
        const int expectedLatency = routingDeclaredLatency(NodeType::tune, 48000);
        delayed.prepare(48000, expectedLatency);
        if (!delayed.requestGraph(latencyGraph) || RoutingExecutor::graphLatency(latencyGraph, 48000) != expectedLatency)
            throw std::runtime_error("auxiliary path latency was not included");
        RoutingSources pulse; pulse.lead = {1,1};
        for (int i = 0; i < 2000; ++i) delayed.process(pulse, {});
        pulse.lead = {};
        for (int i = 0; i < expectedLatency + 100; ++i) delayed.process(pulse, {});
        pulse.lead = {1,1};
        for (int i = 0; i <= expectedLatency; ++i) {
            const auto v = delayed.process(pulse, {});
            if ((i < expectedLatency && std::abs(v.left) > 1e-6f)
                || (i == expectedLatency && std::abs(v.left - 1.f) > 1e-5f))
                throw std::runtime_error("main output was not aligned with auxiliary latency");
            pulse.lead = {};
        }
        std::cout << "Routing outputs test passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
