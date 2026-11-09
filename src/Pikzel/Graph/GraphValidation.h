#pragma once

#include "Pikzel/Graph/Diagnostic.h"

#include <vector>

// Checks that a graph makes sense, given the types registered.
//
// The graph model only keeps a graph structurally sound (see Graph.h). Validation checks
// everything that depends on the registry, in the root graph and every graph nested in it:
//
//  - node types that are not registered, or are not allowed in the graph's kind
//  - graph kinds and parameter types that are not registered
//  - links to pins that do not exist, or that run from an input or to an output
//  - links between pins of different types
//  - more than one link into an input that accepts one
//  - required inputs that are not linked
//  - cycles, in graph kinds that do not allow them
//  - parameter nodes that read a parameter that is not declared
//  - child graphs that do not match their node's slots: missing, unexpected, of the wrong kind,
//    or with interface nodes that do not match the slot's interface
//
// Domain compilers validate first, then add diagnostics of their own in the same form.
namespace Pikzel {

class Graph;
class NodeRegistry;

std::vector<Diagnostic> ValidateGraph(const Graph& graph, const NodeRegistry& registry);

}
