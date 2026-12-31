#pragma once

#include "Pikzel/Graph/Graph.h"
#include "PikzelContent/ContentEdit.h"
#include "PikzelContent/FieldPath.h"

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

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
// A link may say which pins it joins, as "Walk.pose->Blend.samples.0" does. It has to where the
// nodes alone could mean several.
namespace Pikzel {

class NodeRegistry;

// Names that nodes go by only while a file is being edited. Most types of node have no name of their
// own (every Play Clip node is titled "Play Clip"), yet a script has to say which of those it has
// added it means. A name is known by the ids of the nodes it is nested in, from the root graph down.
using GraphNodeNames = std::map<std::pair<std::vector<NodeId>, std::string>, NodeId>;

// The whole graph: its properties and inputs, then the nodes and links of each graph in it, indented
// below the node it is nested in. Of a node's or a link's fields, those that are not at their
// defaults are shown.
std::string OutlineGraph(const Graph& graph, const NodeRegistry& nodes, const std::filesystem::path& baseDirectory);

// What the target names, as a line of JSON. Without a field, all the fields of the owner. Throws
// std::runtime_error if it names nothing. names are those given to nodes while editing, if any.
std::string QueryGraph(const Graph& graph, const NodeRegistry& nodes, const ContentTarget& target, const std::filesystem::path& baseDirectory, const GraphNodeNames& names = {});

// Makes changes to a graph as the graph editor would:
//
//    set <target field> <value>      change a field of a node or link, an input's default, or one of
//                                    the graph's properties
//    add <node> <type>               add a node, named or, if its type has no name, known by this name
//                                    to the edits that follow
//    add <node>-><node>              link two nodes. Pins that are not given are chosen if there is
//                                    just one of the right type. The pin after a list's last adds an
//                                    element for it, as setting one does
//    add inputs:<name> <type>        add an input to the graph
//    remove <node>                   remove a node, and its links
//    remove <node>-><node>           remove a link
//    remove inputs:<name>            remove an input that nothing reads
//    remove <target field>           put a field back to its default, or remove part of it
class GraphContentEditor {
public:
   // All of these must outlive the editor.
   GraphContentEditor(Graph& graph, const NodeRegistry& nodes, const ValueContext& context);

   // Makes the change, and returns what was changed or added, as a line of JSON: for a node, with the
   // id to name it by from now on. Throws std::runtime_error if it cannot be made, when the graph may
   // be left part changed: the caller should not save it.
   std::string Apply(const ContentEdit& edit);

   // Call after the last change, before saving. Gives the nodes added their places on the canvas,
   // which waits until now to be guided by their links.
   void Finish();

private:
   std::string Add(const ContentTarget& target, const std::string& type);
   std::string AddInput(const ContentTarget& target, const std::string& type);
   std::string Remove(const ContentTarget& target);
   void RemoveInput(const ContentTarget& target);
   void ResetField(const ContentTarget& target);
   void Set(const ContentTarget& target, const std::string& value);

   Graph& m_Graph;
   const NodeRegistry& m_Nodes;
   const ValueContext& m_Context;
   GraphNodeNames m_Names;
   bool m_HasNewNodes = false;
};

}
