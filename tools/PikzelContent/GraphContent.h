#pragma once

#include "PikzelContent/FieldPath.h"

#include <filesystem>
#include <string>
#include <string_view>

// Looking at and changing node graph files.
//
// Four things in a graph have fields, and each is named as a target's owner:
//
//    Locomotion/Walk:speed              a node, by its title or its id, below those it is nested in
//    Locomotion/Idle->Walk:duration     a link between two nodes, in kinds of graph whose links have
//                                       fields, such as a state machine's transitions
//    inputs:Speed                       the default value of one of the graph's inputs
//    graph:skeleton                     the graph's own properties
//
// Only values can be changed. Adding nodes and links means laying them out as well, which is what
// the graph editor is for.
namespace Pikzel {

class Graph;
class NodeRegistry;

// The whole graph: its properties and inputs, then the nodes and links of each graph in it, indented
// below the node it is nested in. Of a node's or a link's fields, those that are not at their
// defaults are shown.
std::string OutlineGraph(const Graph& graph, const NodeRegistry& nodes, const std::filesystem::path& baseDirectory);

// What the target names, as a line of JSON. Without a field, all the fields of the owner. Throws
// std::runtime_error if it names nothing.
std::string QueryGraph(const Graph& graph, const NodeRegistry& nodes, const ContentTarget& target, const std::filesystem::path& baseDirectory);

// Sets the field the target names (see SetFieldAt). Throws std::runtime_error if there is no such
// field, or text is not a value for it.
void SetGraphField(Graph& graph, const NodeRegistry& nodes, const ContentTarget& target, std::string_view text, const ValueContext& context);

}
