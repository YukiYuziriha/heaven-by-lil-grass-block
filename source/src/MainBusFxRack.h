#pragma once

#include "Routing.h"
#include <algorithm>
#include <array>
#include <utility>

namespace vocalstack::mainBusFx {

inline bool bandEligible(NodeType type) noexcept {
    return type == NodeType::chorale || type == NodeType::waveshaper
        || type == NodeType::equalizer || type == NodeType::spatialEq || type == NodeType::harmonics || isCreativeEffect(type) || isUtilityEffect(type) || type == NodeType::spectralMorph;
}
inline bool eligible(NodeType type) noexcept { return bandEligible(type) || type == NodeType::crossover; }
inline const RoutingNode* find(const Graph& graph, uint32_t id) {
    for (const auto& node : graph.nodes) if (node.id == id) return &node;
    return nullptr;
}
struct Segment {
    uint32_t mix = 0, output = 0;
    std::vector<uint32_t> effects;
    std::string unavailable;
    bool editable() const noexcept { return unavailable.empty(); }
};

namespace detail {
inline bool isMainLink(const Graph& graph, const RoutingLink& link) {
    return !routingInput(find(graph, link.destination)->type, link.inputPin).auxiliary;
}
inline size_t mainInputs(const Graph& graph, uint32_t id) {
    return std::count_if(graph.links.begin(), graph.links.end(), [&](const auto& link) {
        return link.destination == id && isMainLink(graph, link);
    });
}
inline const RoutingLink* singleOutput(const Graph& graph, uint32_t id) {
    const RoutingLink* result = nullptr;
    for (const auto& link : graph.links) if (link.source == id) {
        if (result || link.sourcePin != 0 || link.inputPin != 0) return nullptr;
        result = &link;
    }
    return result;
}
struct BandBlock {
    uint32_t output = 0;
    std::array<std::vector<const RoutingLink*>, 3> paths; // Indexed by physical Routing pin.
};

// A block owns only exclusive, single-input FX paths. Every configured band
// must return to the same ordinary input, with no other audible contributors.
// The only optional path is the silent pin in two-band mode.
inline BandBlock inspectBands(const Graph& graph, const RoutingNode& crossover) {
    BandBlock block;
    if (crossover.type != NodeType::crossover || crossover.wetOwner) return {};
    for (const auto& link : graph.links) if (link.source == crossover.id) {
        auto& path = block.paths[size_t(link.sourcePin)];
        if (!path.empty() || link.inputPin != 0) return {};
        path.push_back(&link);
        while (mainInputs(graph, path.back()->destination) == 1) {
            const auto* node = find(graph, path.back()->destination);
            if (!bandEligible(node->type)) return {}; // No nested crossover or structural detour.
            const auto* next = singleOutput(graph, node->id);
            if (!next) return {};
            path.push_back(next);
        }
        const auto output = path.back()->destination;
        if (block.output && block.output != output) return {};
        block.output = output;
    }
    size_t branches = 0;
    for (size_t pin = 0; pin < block.paths.size(); ++pin) {
        if (!block.paths[pin].empty()) ++branches;
        else if (pin < 2 || crossover.bandCount != 2) return {};
    }
    if (mainInputs(graph, block.output) != branches) return {};
    return block;
}

inline int bandPin(const RoutingNode& crossover, int band) {
    // Routing uses 0/1/2 for Low/Mid/High in three-band mode. In two-band
    // mode pin 1 is High; pin 2 holds the dormant Mid path, if present.
    return crossover.bandCount == 2 && band != 0 ? 3 - band : band;
}
inline bool sameLink(const RoutingLink& a, const RoutingLink& b) {
    return a.source == b.source && a.destination == b.destination
        && a.inputPin == b.inputPin && a.sourcePin == b.sourcePin;
}
inline void eraseLinks(Graph& graph, const std::vector<const RoutingLink*>& links) {
    graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(), [&](const auto& link) {
        return std::any_of(links.begin(), links.end(), [&](const auto* old) { return sameLink(link, *old); });
    }), graph.links.end());
}
} // namespace detail

// Discovery never treats an arbitrary topological sort as a serial signal path.
// In a custom graph the reachable intersection is display-only, not a rewrite rule.
inline Segment discover(const Graph& graph) {
    Segment result;
    if (const auto validation = RoutingExecutor::validate(graph); !validation) {
        result.unavailable = "Invalid routing: " + validation.message; return result;
    }
    int mixes = 0;
    for (const auto& node : graph.nodes) {
        if (node.type == NodeType::mix && node.mainControls) { result.mix = node.id; ++mixes; }
        if (node.type == NodeType::output && routingOutputBus(node.id) == 0) result.output = node.id;
    }
    if (mixes != 1 || !result.output) {
        result.unavailable = "Rack needs a main Mix and Main Out. Edit routing to choose a serial path.";
        return result;
    }
    std::vector<uint32_t> downstream{result.mix}, upstream{result.output};
    const auto reachable = [&](std::vector<uint32_t>& ids, bool forward) {
        for (size_t i = 0; i < ids.size(); ++i)
            for (const auto& link : graph.links) {
                if (!detail::isMainLink(graph, link)) continue;
                if ((forward ? link.source : link.destination) != ids[i]) continue;
                const auto id = forward ? link.destination : link.source;
                if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
            }
    };
    reachable(downstream, true); reachable(upstream, false);
    std::vector<uint32_t> bandEffects;
    for (const auto id : downstream) {
        const auto* node = find(graph, id);
        if (node->type != NodeType::crossover) continue;
        const auto block = detail::inspectBands(graph, *node);
        if (!block.output) continue;
        for (const auto& path : block.paths)
            for (size_t i = 1; i < path.size(); ++i) bandEffects.push_back(path[i]->source);
    }
    for (const auto id : downstream) {
        const auto* node = find(graph, id);
        if (eligible(node->type)
            && std::find(bandEffects.begin(), bandEffects.end(), id) == bandEffects.end()
            && std::find(upstream.begin(), upstream.end(), id) != upstream.end())
            result.effects.push_back(id);
    }
    const auto fail = [&]() {
        result.unavailable = "Custom/branched main bus: add, remove and reorder unavailable. Edit FX normally or make a serial path in Routing.";
        return result;
    };
    std::vector<uint32_t> ordered;
    auto current = result.mix;
    while (current != result.output) {
        const auto* node = find(graph, current);
        if (node->type == NodeType::crossover) {
            current = detail::inspectBands(graph, *node).output;
            if (!current) return fail();
        } else {
            const auto* next = detail::singleOutput(graph, current);
            if (!next || detail::mainInputs(graph, next->destination) != 1) return fail();
            current = next->destination;
        }
        if (current != result.output) {
            const auto* next = find(graph, current);
            if (!eligible(next->type)) return fail();
            ordered.push_back(current);
        }
    }
    result.effects = std::move(ordered);
    return result;
}

// Logical bands are always 0=Low, 1=Mid, 2=High, independent of Routing pins.
inline Segment discover(const Graph& graph, uint32_t crossover, int band) {
    const auto outer = discover(graph);
    const auto* node = find(graph, crossover);
    Segment result;
    if (band < 0 || band > 2 || !node || node->type != NodeType::crossover
        || std::find(outer.effects.begin(), outer.effects.end(), crossover) == outer.effects.end()) {
        result.unavailable = "Multiband band is no longer available."; return result;
    }
    const auto block = detail::inspectBands(graph, *node);
    if (!block.output) {
        result.unavailable = "Custom Multiband routing: bands must be exclusive serial paths to one shared input.";
        return result;
    }
    result.mix = crossover;
    result.output = block.output;
    const auto& path = block.paths[size_t(detail::bandPin(*node, band))];
    for (size_t i = 1; i < path.size(); ++i) result.effects.push_back(path[i]->source);
    if (!outer.editable()) result.unavailable = outer.unavailable;
    else if (band == 1 && node->bandCount == 2) result.unavailable = "Mid is dormant in two-band mode.";
    return result;
}
inline std::string capacityProblem(const Graph& graph, unsigned spent = 0) {
    if (graph.nodes.size() >= size_t(RoutingExecutor::maxNodes)) return "Routing node capacity reached (48).";
    int effects = 0;
    for (const auto& node : graph.nodes) if (eligible(node.type)) ++effects;
    if (effects >= RoutingExecutor::maxEffects) return "Shared routing FX capacity reached (16).";
    for (uint32_t id = 100; id <= 114; ++id) if (!(spent & (1u << (id - 99))) && !find(graph, id)) return {};
    return "All 15 FX automation slots have been used. Undo can restore deleted FX.";
}

namespace detail {
// Rewire only proven boundary cables. A crossover's outgoing boundary is
// the set of band tails, not necessarily the crossover's own output pins.
inline void wireOuter(Graph& graph, const Graph& original, const Segment& segment,
                      const std::vector<uint32_t>& ordered) {
    std::vector<const RoutingLink*> boundaries{singleOutput(original, segment.mix)};
    for (const auto id : segment.effects) {
        const auto& node = *find(original, id);
        if (node.type == NodeType::crossover) {
            for (const auto& path : inspectBands(original, node).paths)
                if (!path.empty()) boundaries.push_back(path.back());
        } else boundaries.push_back(singleOutput(original, id));
    }
    eraseLinks(graph, boundaries);
    auto previous = segment.mix;
    const auto connect = [&](uint32_t destination) {
        const auto* node = find(graph, previous);
        if (node->type != NodeType::crossover) graph.links.push_back({previous, destination, 0, 0});
        else if (const auto* old = find(original, previous)) {
            for (const auto& path : inspectBands(original, *old).paths)
                if (!path.empty()) graph.links.push_back({path.back()->source, destination, 0, path.back()->sourcePin});
        } else { // New Multiband starts with three empty paths.
            for (int pin = 0; pin < 3; ++pin) graph.links.push_back({previous, destination, 0, pin});
        }
        previous = destination;
    };
    for (const auto id : ordered) connect(id);
    connect(segment.output);
}
inline void wireBand(Graph& graph, const Graph& original, const Segment& segment, int band,
                     const std::vector<uint32_t>& ordered) {
    const auto& node = *find(original, segment.mix);
    auto block = inspectBands(original, node);
    const int pin = bandPin(node, band);
    eraseLinks(graph, block.paths[size_t(pin)]);
    auto previous = segment.mix;
    auto sourcePin = pin;
    for (const auto id : ordered) {
        graph.links.push_back({previous, id, 0, sourcePin});
        previous = id; sourcePin = 0;
    }
    graph.links.push_back({previous, segment.output, 0, sourcePin});
}
inline void wire(Graph& graph, const Graph& original, const Segment& segment, int band,
                 const std::vector<uint32_t>& ordered) {
    if (band < 0) wireOuter(graph, original, segment, ordered);
    else wireBand(graph, original, segment, band, ordered);
}
} // namespace detail
struct Edit {
    Graph graph;
    std::string error;
    bool changed = false;
};
namespace detail {
inline Edit finish(Edit edit, const Graph& original) {
    if (const auto valid = RoutingExecutor::validate(edit.graph); !valid) return {original, valid.message};
    edit.changed = true;
    return edit;
}
inline Edit add(const Graph& original, NodeType type, unsigned spent, const Segment& segment, int band) {
    Edit edit{original};
    if (!segment.editable()) { edit.error = segment.unavailable; return edit; }
    if (!eligible(type)) { edit.error = "Structural nodes are only available in Routing."; return edit; }
    if (band >= 0 && !bandEligible(type)) { edit.error = "Multiband cannot be nested inside a band."; return edit; }
    if (auto problem = capacityProblem(original, spent); !problem.empty()) { edit.error = problem; return edit; }
    uint32_t donor = 0;
    bool createSidechain = false;
    if (type == NodeType::spectralMorph) {
        for (const auto& existing : original.nodes)
            if (existing.type == NodeType::sidechain) donor = existing.id;
        if (!donor) {
            if (find(original, sidechainNodeId)) { edit.error = "SIDECHAIN node ID 14 is already in use. Edit Routing first."; return edit; }
            donor = sidechainNodeId; createSidechain = true;
        }
        // Share the dedicated Blend input without stealing its cable. Other
        // destinations remain explicit Routing decisions.
        const auto* blend = find(original, sidechainBlendNodeId);
        const bool hasBlend = blend && blend->type == NodeType::sidechainBlend;
        for (const auto& link : original.links) if (link.source == donor
            && !(hasBlend && link.destination == sidechainBlendNodeId && link.inputPin == 1)) {
            edit.error = "SIDECHAIN output is already connected. Edit Routing to choose the Morph donor."; return edit;
        }
    }
    if (original.nodes.size() + 1 + size_t(createSidechain) > size_t(RoutingExecutor::maxNodes)) {
        edit.error = "Routing node capacity reached (48); Morph also needs a SIDECHAIN source."; return edit;
    }
    if (original.links.size() + (type == NodeType::crossover ? 3 : 1) + size_t(donor != 0) > size_t(RoutingExecutor::maxLinks)) {
        edit.error = "Routing link capacity reached (128)."; return edit;
    }
    RoutingNode node;
    node.type = type; node.mix = type == NodeType::chorale || type == NodeType::convolution ? .25f : 1.0f;
    for (uint32_t id = 100; id <= 114; ++id) if (!(spent & (1u << (id - 99))) && !find(original, id)) { node.id = id; break; }
    edit.graph.nodes.push_back(node);
    auto ordered = segment.effects; ordered.push_back(node.id); wire(edit.graph, original, segment, band, ordered);
    if (createSidechain) edit.graph.nodes.push_back({donor, NodeType::sidechain});
    if (donor) edit.graph.links.push_back({donor, node.id, 1, 0});
    return finish(std::move(edit), original);
}
inline Edit remove(const Graph& original, uint32_t id, const Segment& segment, int band) {
    Edit edit{original};
    if (!segment.editable()) { edit.error = segment.unavailable; return edit; }
    auto ordered = segment.effects;
    const auto it = std::find(ordered.begin(), ordered.end(), id);
    if (it == ordered.end()) { edit.error = "FX is no longer in this rack segment."; return edit; }
    ordered.erase(it); wire(edit.graph, original, segment, band, ordered);
    std::vector<uint32_t> removedIds{id};
    if (const auto* node = find(original, id); node->type == NodeType::crossover)
        for (const auto& path : inspectBands(original, *node).paths)
            for (size_t i = 1; i < path.size(); ++i) removedIds.push_back(path[i]->source);
    const auto removed = [&](const auto& node) {
        return std::find(removedIds.begin(), removedIds.end(), node.id) != removedIds.end()
            || std::find(removedIds.begin(), removedIds.end(), node.wetOwner) != removedIds.end();
    };
    edit.graph.links.erase(std::remove_if(edit.graph.links.begin(), edit.graph.links.end(), [&](const auto& link) {
        return std::any_of(edit.graph.nodes.begin(), edit.graph.nodes.end(), [&](const auto& node) {
            return removed(node) && (node.id == link.source || node.id == link.destination);
        });
    }), edit.graph.links.end());
    edit.graph.nodes.erase(std::remove_if(edit.graph.nodes.begin(), edit.graph.nodes.end(), removed), edit.graph.nodes.end());
    return finish(std::move(edit), original);
}
inline Edit move(const Graph& original, uint32_t id, size_t index, const Segment& segment, int band) {
    Edit edit{original};
    if (!segment.editable()) { edit.error = segment.unavailable; return edit; }
    auto ordered = segment.effects;
    const auto it = std::find(ordered.begin(), ordered.end(), id);
    if (it == ordered.end() || index >= ordered.size()) { edit.error = "FX destination is no longer available."; return edit; }
    if (size_t(it - ordered.begin()) == index) return edit;
    ordered.erase(it); ordered.insert(ordered.begin() + std::ptrdiff_t(index), id);
    wire(edit.graph, original, segment, band, ordered);
    return finish(std::move(edit), original);
}
} // namespace detail

inline Edit add(const Graph& original, NodeType type, unsigned spent = 0) {
    return detail::add(original, type, spent, discover(original), -1);
}
inline Edit remove(const Graph& original, uint32_t id) {
    return detail::remove(original, id, discover(original), -1);
}
inline Edit move(const Graph& original, uint32_t id, size_t index) {
    return detail::move(original, id, index, discover(original), -1);
}
inline Edit add(const Graph& original, NodeType type, unsigned spent, uint32_t crossover, int band) {
    return detail::add(original, type, spent, discover(original, crossover, band), band);
}
inline Edit remove(const Graph& original, uint32_t id, uint32_t crossover, int band) {
    return detail::remove(original, id, discover(original, crossover, band), band);
}
inline Edit move(const Graph& original, uint32_t id, size_t index, uint32_t crossover, int band) {
    return detail::move(original, id, index, discover(original, crossover, band), band);
}

// A rack mode change is a topology edit, not just a BandCount parameter write.
// Swap only the first cables so Mid is stored on the silent physical port
// while two-band High keeps its own FX and automation slots.
inline Edit setBandCount(const Graph& original, uint32_t crossover, int count) {
    const auto high = discover(original, crossover, 2);
    if (!high.editable()) return {original, high.unavailable};
    if (count != 2 && count != 3) return {original, "Multiband needs two or three bands."};
    const auto& node = *find(original, crossover);
    if (node.bandCount == count) return {original};
    Edit edit{original};
    for (auto& candidate : edit.graph.nodes) if (candidate.id == crossover) candidate.bandCount = count;
    bool hasStoredMid = false;
    for (auto& link : edit.graph.links) if (link.source == crossover && link.sourcePin != 0) {
        hasStoredMid |= link.sourcePin == detail::bandPin(node, 1);
        link.sourcePin = 3 - link.sourcePin;
    }
    // A hand-wired two-band graph may not have a stored Mid cable yet.
    if (!hasStoredMid) edit.graph.links.push_back({crossover, high.output, 0, 1});
    return detail::finish(std::move(edit), original);
}
} // namespace vocalstack::mainBusFx
