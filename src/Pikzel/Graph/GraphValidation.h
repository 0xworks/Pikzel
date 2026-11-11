#pragma once

#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"

#include <optional>
#include <string>
#include <vector>

// Checks that a graph makes sense, given the types registered.
//
// The graph model only keeps a graph structurally sound (see Graph.h). Validation checks
// everything that depends on the registry, in the root graph and every graph nested in it:
//
//  - node types that are not registered, or are not allowed in the graph's kind
//  - graph kinds and graph input types that are not registered
//  - links to pins that do not exist, or that run from an input or to an output
//  - links between pins of different types
//  - more than one link into an input that accepts one
//  - required inputs that are not linked
//  - cycles, in graph kinds that do not allow them
//  - graph input nodes that read a graph input that is not declared
//  - child graphs that do not match their node's slots: missing, unexpected, of the wrong kind,
//    or with interface nodes that do not match the slot's interface
//
// Domain compilers validate first, then add diagnostics of their own in the same form.
namespace Pikzel {

class NodeRegistry;
struct ChildGraphSlot;

std::vector<Diagnostic> ValidateGraph(const Graph& graph, const NodeRegistry& registry);

// Whether a link from the output from to the input to may be added to graph, by the rules
// validation applies: the check the editor makes while a link is being dragged, so that it
// refuses links validation would report. Returns why not, or nothing if it may.
//
// graph is root itself or a graph nested in it (graph input nodes' types are looked up in root),
// and slot is the slot graph fills, or null for the root. Linking an input that accepts one link
// and already has one is allowed: the editor replaces the old link.
std::optional<std::string> CheckNewLink(const Graph& root, const Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry, const PinRef& from, const PinRef& to);

}
