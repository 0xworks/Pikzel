#pragma once

#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Saving graphs to, and loading them from, graph files.
//
// A graph file is JSON, so that graphs diff and merge well under version control:
//
//    {
//       "format": "Pikzel Graph",
//       "version": 1,
//       "kind": "animation",
//       "parameters": [
//          {"name": "speed", "type": "Float", "default": 0, "max": 10, "unit": "m/s"}
//       ],
//       "nodes": [
//          {"id": 3, "type": "anim.blend2", "version": 1, "properties": {"weight": 0.5, "syncMode": "None"}},
//          {"id": 4, "type": "anim.stateMachine", "version": 1,
//           "children": {"states": {"kind": "animation.statemachine", "nodes": [], "links": []}}}
//       ],
//       "links": [
//          {"from": [3, "pose"], "to": [7, "a"]}
//       ],
//       "layout": {"3": [120, 40], "4": [320, 40]}
//    }
//
// The file is the authored graph, and loading changes nothing about its structure: it does not
// flatten child graphs, generate nodes for parameters or insert adapter nodes. What the editor
// shows is always what is in the file. Anything like that happens in a compiler's own copy.
//
// Everything is saved by name: node types, pins, properties, enum values and graph kinds. Node
// ids, which are per-graph counters, are saved as numbers. Nothing that depends on the order
// node types were registered in is saved, nor anything belonging to the editor's session
// (selection, imgui-node-editor ids). Layout is in a section of its own, which compilers never
// read. See docs/NodeGraph.md for the design.
namespace Pikzel {

class GraphMigrations;
class NodeRegistry;

// The extension graph files are saved with. Loading does not require it.
inline constexpr std::string_view GraphFileExtension = ".pkgraph";

// Writes graph as the text of a graph file. Path properties are written relative to
// baseDirectory, as in scene files.
std::string SerializeGraph(const Graph& graph, const NodeRegistry& registry, const std::filesystem::path& baseDirectory = {});

// Creates a graph from the text of a graph file.
//
// Problems the graph can be loaded despite are added to diagnostics, as warnings:
//  - Nodes of types that are not registered, or saved by a newer version of their type, are
//    kept as they were saved (Node::unknownData) and written back unchanged, with the links to
//    them, so that opening and saving a graph never loses what this program does not know.
//  - Properties a node's type does not have are skipped.
//  - Nodes saved by an older version of their type, for which migrations has no migration, are
//    read as they are.
// Files that are not graph files, or are malformed (a node without an id, two nodes with the
// same id, a link to a node that is not there), throw std::runtime_error saying where.
Graph DeserializeGraph(std::string_view text, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics, const std::filesystem::path& baseDirectory = {}, const GraphMigrations* migrations = nullptr);

// Writes the graph to a file, with paths relative to the file's directory.
void SaveGraph(const Graph& graph, const NodeRegistry& registry, const std::filesystem::path& path);

// Reads a graph from a file. Throws std::runtime_error, naming the file, if it cannot.
Graph LoadGraph(const std::filesystem::path& path, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics, const GraphMigrations* migrations = nullptr);

}
