#pragma once

// Where nodes added from the command line go on the graph editor's canvas.
namespace Pikzel {

class Graph;
class NodeRegistry;
struct ChildGraphSlot;

// Gives a position to every node that has none, in graph and in the graphs nested in it, and leaves
// the rest where they are. slot is the slot that graph fills, or null for a root graph.
//
// A node goes one column to the left of what it feeds, as graphs are read from left to right
// towards their output, or if it feeds nothing, one column to the right of what feeds it. It then
// goes down the column until it is clear of the nodes already there. The states of a state machine
// have no output to work back from, so they go to the right of those that lead to them.
//
// The result can be read without being tidied first, but is no match for a layout made by hand. A
// layout algorithm that keeps links from crossing would do better, for a good deal more code.
void PlaceNewNodes(Graph& graph, const NodeRegistry& nodes, const ChildGraphSlot* slot = nullptr);

}
