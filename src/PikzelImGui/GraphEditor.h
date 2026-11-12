#pragma once

#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"
#include "PikzelImGui/FieldWidgets.h"

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The graph editor: a widget that shows one Graph as nodes and links, and edits it.
//
// It is the only code in the engine that uses imgui-node-editor, which draws the nodes, pins
// and links and handles panning, zooming, selection and dragging. Everything else is a
// translation between that library and the graph model (Pikzel/Graph): imgui-node-editor knows
// nodes, pins and links only by number, and the editor maps those numbers to node ids, pin
// names and links, decides whether a link may be made (with CheckNewLink, the rule validation
// applies), and makes each change through the model. Its ids, its selection and the open child
// graphs are editor state, never saved: the graph keeps only what a file needs, including the
// nodes' positions (GraphLayout), which the editor reads and writes.
//
// The widget edits a graph it does not own. The host (the NodeGraph example, or the editor's
// graph panel) owns the document, meaning the graph, its file and its undo history, and the
// registry of node types, and decides where the widget appears. Each frame the host calls
// Draw, DrawInputs wherever it lists the graph's inputs, and DrawProperties wherever it shows
// the details of what is selected, and looks at what they report:
//
//    GraphEditResult result = editor.Draw("Graph", graph, registry, diagnostics);
//    result |= editor.DrawInputs(graph, registry);
//    result |= editor.DrawProperties(graph, registry);
//    if (!result.finishedEdit.empty()) {
//       history.Record(result.finishedEdit, graph);
//    }
//
// The graph can also be replaced between frames, by undo for example. The editor holds nothing
// that depends on the graph staying the same: each frame it puts nodes where the graph's layout
// says, and leaves a child graph that is no longer there. A host opening a different document
// uses a new GraphEditor, as each document keeps its own view of its graphs.
namespace Pikzel {

class AssetDatabase;
class NodeRegistry;
struct ChildGraphSlot;
struct NodeDescription;

// How much an edit changed, from least to most: hosts with a compiled graph recompile only for
// a change of structure (see docs/NodeGraph.md).
enum class GraphChange : uint8_t {
   None,
   // Node positions: nothing a compiler reads.
   Layout,
   // Values: node properties, link properties or graph inputs.
   Values,
   // Nodes, links or graph inputs added or removed, or anything else.
   Structure,
};

// What the user did to the graph this frame.
struct GraphEditResult {
   GraphChange change = GraphChange::None;
   // For a change to one value of one node, the node (by its path: the ids of the nodes owning
   // its graph, then its own) and the field changed. A host with a compiled graph can write the
   // new value straight into it rather than recompiling, as the math compiler's SetConstant
   // does. Empty when the change was to anything else, or to more than one value.
   std::vector<NodeId> node;
   std::string field;
   // Set on the frame an edit finished, to what the undo history should call it ("Add
   // Multiply"). An edit can last several frames, such as dragging a value; the graph changes
   // in every one of them, and the edit finishes when the mouse is released.
   std::string finishedEdit;

   GraphEditResult& operator|=(const GraphEditResult& other);
};

class GraphEditor {
public:
   GraphEditor();
   ~GraphEditor();

   GraphEditor(const GraphEditor&) = delete;
   GraphEditor& operator=(const GraphEditor&) = delete;

   // Draws the graph, filling the space available, and edits it in place. root is the graph of
   // the document; the editor shows root, or a graph nested in it that the user opened.
   // diagnostics, from validation and the domain's compiler, are shown on the nodes they
   // concern.
   GraphEditResult Draw(const char* id, Graph& root, const NodeRegistry& registry, std::span<const Diagnostic> diagnostics);

   // Draws the list of root's graph inputs, colored by type, which inputs can be added to,
   // removed from, selected in, and dragged from onto the canvas to make a graph input node
   // reading them.
   GraphEditResult DrawInputs(Graph& root, const NodeRegistry& registry);

   // Draws the details of what is selected: a graph input chosen in DrawInputs' list, or, in
   // the last graph drawn, a node's properties or a link's. One thing is selected at a time:
   // selecting a graph input clears the canvas's selection, and selecting on the canvas clears
   // the graph input's. Call after Draw, in the same frame. assets, if given, names the assets that properties refer to, and lets
   // them be chosen by dragging an asset onto them (see DrawField).
   GraphEditResult DrawProperties(Graph& root, const NodeRegistry& registry, const AssetDatabase* assets = nullptr);

   // Whether an edit is under way (a value or nodes being dragged), during which the host should
   // not replace the graph (undo, say), as the edit is not in the history yet.
   static bool IsEditing();

private:
   // One step into a child graph: the node that owns it, and which of its slots.
   struct PathStep {
      NodeId node = NodeId::Invalid;
      std::string slot;
   };

   // One graph of the hierarchy as it is being edited: its own imgui-node-editor context, and
   // what the editor remembers about it between frames.
   struct Canvas;

   // The node palette's state while it is open.
   struct Palette;

   Graph& FindCurrentGraph(Graph& root, const NodeRegistry& registry, const ChildGraphSlot*& slot);
   Canvas& GetCanvas();

   void DrawBreadcrumbs(Graph& root, const NodeRegistry& registry);
   void DrawGraphDiagnostics(std::span<const Diagnostic> diagnostics) const;
   void PlaceNodes(Canvas& canvas, Graph& graph);
   GraphEditResult DrawNode(Graph& root, Graph& graph, Node& node, const ChildGraphSlot* slot, const NodeRegistry& registry, std::span<const Diagnostic> diagnostics);
   GraphEditResult HandleCreate(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry);
   GraphEditResult HandleDelete(Graph& graph);
   GraphEditResult HandleEdits(Graph& graph);
   GraphEditResult DrawPopups(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry);
   GraphEditResult DrawPalette(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry);
   GraphEditResult HandleInputDrop(Graph& root, Graph& graph, const NodeRegistry& registry, const ImVec2& canvasMin, const ImVec2& canvasMax);
   void DrawHoveredTooltip(const Graph& graph, const NodeRegistry& registry, std::span<const Diagnostic> diagnostics);

   GraphEditResult DrawNodeProperties(Graph& root, Graph& graph, Node& node, const NodeRegistry& registry, const AssetDatabase* assets);
   GraphEditResult DrawLinkProperties(Graph& graph, Link& link, const NodeRegistry& registry);
   GraphEditResult DrawInputProperties(Graph& root, GraphInput& input, const NodeRegistry& registry, const AssetDatabase* assets);
   void SelectInput(std::string name);

   // The diagnostics about the node with the given id in the current graph.
   std::vector<const Diagnostic*> FindNodeDiagnostics(std::span<const Diagnostic> diagnostics, NodeId node) const;
   // The path to a node of the current graph, as GraphEditResult::node and diagnostics give it.
   std::vector<NodeId> MakeNodePath(NodeId node) const;
   std::string GetCanvasKey() const;

   // The graph shown: the root, or a child graph reached by these steps.
   std::vector<PathStep> m_Path;
   std::map<std::string, std::unique_ptr<Canvas>> m_Canvases;
   std::unique_ptr<Palette> m_Palette;

   // The selection of the graph last drawn, read at the end of Draw for DrawProperties.
   std::vector<NodeId> m_SelectedNodes;
   std::vector<std::pair<PinRef, PinRef>> m_SelectedLinks;

   // The graph input selected in DrawInputs' list, by name, or empty. Only the name is kept, so
   // that an input that is gone (undone, say) is simply no longer selected.
   std::string m_SelectedInput;
   // Set when a graph input is selected, for Draw to clear the canvas's selection, which can be
   // done only while imgui-node-editor's context is current.
   bool m_IsCanvasSelectionCleared = false;
   // The graph input being dragged from the list, while a drag is under way. The drag's payload
   // names this editor rather than the input, so that dropping it on another document's
   // canvas, whose graph has inputs of its own, does nothing.
   std::string m_DraggedInput;

   RotationEditor m_RotationEditor;
};

}
