#pragma once

#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/JointPicker.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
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
//
// A host that runs the graph can also show what it is doing, by giving Draw a NodeDebugState for
// each node it knows about: a weight that fades nodes not in use and draws links thicker the
// more they carry, a progress bar and a line of live values. The editor gives these no meaning
// of its own; the host decides what they say (the editor's graph panel shows a character's
// animation graph as it plays).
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

// What a host shows of one node of a running graph (see Draw). Read-only: it is drawn over the
// node, and changes nothing.
struct NodeDebugState {
   // The node, by its path, as diagnostics name nodes: the ids of the nodes owning its graph,
   // then its own.
   std::vector<NodeId> node;
   // How much the node contributes to the graph's result, from 0 to 1, where the domain has such
   // a thing. A node at 0 is drawn faded, as not in use, and the links from its outputs are
   // drawn thicker and brighter the more it contributes. Nothing draws the node and its links
   // as usual, unless every node it links to has a weight: then the node, passing values on to
   // them, takes the largest, and each of its links the weight of the node it goes to.
   std::optional<float> weight;
   // For a node whose links are choices it may take rather than what it passes on, such as a
   // state's transitions: the weights of the links from it, by the node each leads to (in the
   // same graph). When set, these weigh its links instead of weight, and a link to a node not
   // listed is drawn as not in use, so that only a choice being taken stands out.
   std::optional<std::vector<std::pair<NodeId, float>>> linkWeights;
   // How far, from 0 to 1, to tint the node's title bar, as the one the host is at, such as a
   // state machine's current state, or, part way, one being left or entered. The title bar
   // rather than the border, as the border also shows selection, which would hide it.
   float highlight = 0.0f;
   // The pin type whose color the title bar is tinted in and the links lit by linkWeights are
   // drawn in, so that they match the links carrying what the host is following, such as a state
   // machine's pose. Empty uses the accent for the title bar and each link's own color.
   std::string highlightPinType;
   // Progress through something, from 0 to 1, drawn as a bar below the title, such as a clip's
   // time.
   std::optional<float> progress;
   // Live values, drawn below the title. May hold several lines.
   std::string text;
};

// Something a host adds below a selected node's properties (see DrawProperties): buttons that
// act on the node with knowledge the editor does not have, such as placing a blend space's
// samples from its clips, which needs the assets. Given the root graph, the graph the node is
// in, and the node; it edits the node in place and reports the edit as any edit is reported.
using NodeActions = std::function<GraphEditResult(Graph& root, Graph& graph, Node& node)>;

class GraphEditor {
public:
   GraphEditor();
   ~GraphEditor();

   GraphEditor(const GraphEditor&) = delete;
   GraphEditor& operator=(const GraphEditor&) = delete;

   // Draws the graph, filling the space available, and edits it in place. root is the graph of
   // the document; the editor shows root, or a graph nested in it that the user opened.
   // diagnostics, from validation and the domain's compiler, are shown on the nodes they
   // concern. debug, if given, is what the graph is doing as it runs, shown on the nodes and
   // links it concerns.
   GraphEditResult Draw(const char* id, Graph& root, const NodeRegistry& registry, std::span<const Diagnostic> diagnostics, std::span<const NodeDebugState> debug = {});

   // Draws the list of root's graph inputs, colored by type, which inputs can be added to,
   // removed from, selected in, and dragged from onto the canvas to make a graph input node
   // reading them.
   GraphEditResult DrawInputs(Graph& root, const NodeRegistry& registry);

   // Draws the details of what is selected: a graph input chosen in DrawInputs' list, or, in
   // the last graph drawn, a node's properties or a link's. One thing is selected at a time:
   // selecting a graph input clears the canvas's selection, and selecting on the canvas clears
   // the graph input's. Call after Draw, in the same frame. assets, if given, names the assets that properties refer to, and lets
   // them be chosen by dragging an asset onto them (see DrawField). nodeActions, if given, is
   // drawn below a selected node's properties.
   GraphEditResult DrawProperties(Graph& root, const NodeRegistry& registry, const AssetDatabase* assets = nullptr, const NodeActions& nodeActions = {});

   // Whether an edit is under way (a value or nodes being dragged), during which the host should
   // not replace the graph (undo, say), as the edit is not in the history yet.
   static bool IsEditing();

   // The joints that String fields naming joints (FieldHint::Joint) are chosen from, parents
   // first: those of the skeleton the graph is for, if the host knows it. With none, such fields
   // are typed in, as any String is.
   void SetJoints(std::vector<JointListEntry> joints);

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
   void PlaceArrows(Canvas& canvas, const Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry);
   GraphEditResult DrawNode(Graph& root, Graph& graph, Node& node, const ChildGraphSlot* slot, const NodeRegistry& registry, std::span<const Diagnostic> diagnostics, const NodeDebugState* debug);
   GraphEditResult HandleCreate(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry);
   GraphEditResult HandleDelete(Graph& graph);
   GraphEditResult HandleEdits(Graph& graph);
   GraphEditResult DrawPopups(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry);
   GraphEditResult DrawPalette(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry);
   GraphEditResult HandleInputDrop(Graph& root, Graph& graph, const NodeRegistry& registry, const ImVec2& canvasMin, const ImVec2& canvasMax);
   void DrawHoveredTooltip(const Graph& graph, const NodeRegistry& registry, std::span<const Diagnostic> diagnostics);

   GraphEditResult DrawNodeProperties(Graph& root, Graph& graph, Node& node, const NodeRegistry& registry, const AssetDatabase* assets);
   GraphEditResult DrawLinkProperties(const Graph& root, Graph& graph, Link& link, const NodeRegistry& registry);
   GraphEditResult DrawInputProperties(Graph& root, GraphInput& input, const NodeRegistry& registry, const AssetDatabase* assets);
   GraphEditResult DrawGraphProperties(Graph& root, const NodeRegistry& registry, const AssetDatabase* assets);
   // A row choosing a joint for a String field naming one, from a dropdown list of m_Joints.
   EditResult DrawJointRow(const FieldDescription& field, void* object);
   // The joint picker opened from a node's joint field (see DrawNode), drawn while the node
   // editor is suspended, as imgui-node-editor cannot show popups inside nodes.
   GraphEditResult DrawJointPicker(Graph& graph, const NodeRegistry& registry);
   bool IsKnownJoint(std::string_view name) const;
   void SelectInput(std::string name);
   void StartTitleEdit(NodeId node, std::string text);

   // The diagnostics about the node with the given id in the current graph.
   std::vector<const Diagnostic*> FindNodeDiagnostics(std::span<const Diagnostic> diagnostics, NodeId node) const;
   // The debug state of the node with the given id in the current graph, or null.
   const NodeDebugState* FindNodeDebug(std::span<const NodeDebugState> debug, NodeId node) const;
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

   std::vector<JointListEntry> m_Joints;
   // What is typed into the joint list's search box, while one is open.
   std::string m_JointSearch;
   // The node field a joint is being chosen for from the node, and whether its picker is still
   // to be opened.
   struct JointPick {
      NodeId node = NodeId::Invalid;
      std::string field;
   };
   std::optional<JointPick> m_JointPick;
   bool m_IsJointPickerOpening = false;

   // The node whose title is being edited in place (see DrawNode), with the text typed so far,
   // which is set on the node's title field once the edit finishes.
   struct TitleEdit {
      NodeId node = NodeId::Invalid;
      std::string text;
      bool isFocusPending = true;
   };
   std::optional<TitleEdit> m_TitleEdit;
   // A child graph to open at the end of Draw, once the current graph has been drawn.
   std::optional<PathStep> m_OpenRequest;
};

}
