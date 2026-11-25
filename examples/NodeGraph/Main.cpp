// NodeGraph: the node graph framework from end to end, in one small program.
//
// It registers node types, edits a graph of them with PikzelImGui's graph editor, saves and
// opens graph files, and compiles and evaluates the graph, showing the result as it is edited.
// It links only the engine and PikzelImGui, not the editor, which shows that the graph editor is
// a widget any tool can host (see src/PikzelImGui/GraphEditor.h).
//
// Two sets of node types are registered:
//  - The math nodes (MathNodes.h): constants and graph inputs flowing through add and multiply
//    nodes into an output. Math graphs are compiled (MathCompiler.h) and evaluated every frame.
//  - The test nodes (TestNodes.h): a state machine whose states own blend graphs, and a loop
//    with a body graph, for editing nested graphs and link properties. They have no compiler, so
//    graphs of them are validated and edited, but not evaluated.
//
// The program is the graph editor's host. It owns the document (the graph, its file and its
// undo history) and does what the widget reports:
//  - an edit that finished becomes an undo step (GraphHistory);
//  - a change of structure recompiles the graph;
//  - a change to one value of one node is written straight into the compiled graph, with no
//    recompile (CompiledMathGraph::SetConstant), as a domain's editor previews value edits.
//
// Usage: NodeGraph [file.pkgraph] [--d3d12]. Without a file it starts with a small math graph,
// to be saved as NodeGraph.pkgraph in the working directory.

#include "MathCompiler.h"
#include "MathNodes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "PikzelImGui/GraphEditor.h"
#include "PikzelImGui/GraphHistory.h"
#include "PikzelImGui/ImGuiLayer.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "TestNodes.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <any>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pk = Pikzel;
using pk::operator""_lp;

namespace {

// (speed x 2) + 3, with speed a graph input: what the program starts with when given no file.
pk::Graph
CreateMathGraph(const pk::NodeRegistry& registry) {
   pk::Graph graph{std::string(MathGraph::Kind)};
   pk::GraphInput speed = pk::CreateGraphInput(registry, "speed", "Float");
   speed.defaultValue = 1.5f;
   speed.max = 10.0f;
   graph.AddInput(std::move(speed));

   const pk::NodeId input = pk::CreateNode(graph, registry, pk::GraphInputNodeType);
   std::any_cast<pk::GraphInputNode&>(graph.FindNode(input)->properties).Input = "speed";
   const pk::NodeId multiply = pk::CreateNode(graph, registry, "math.multiply");
   std::any_cast<MathGraph::MultiplyNode&>(graph.FindNode(multiply)->properties).B = 2.0f;
   const pk::NodeId add = pk::CreateNode(graph, registry, "math.add");
   std::any_cast<MathGraph::AddNode&>(graph.FindNode(add)->properties).B = 3.0f;
   const pk::NodeId output = pk::CreateNode(graph, registry, "math.output");

   pk::CreateLink(graph, registry, {input, std::string(pk::GraphInputNodePin)}, {multiply, "a"});
   pk::CreateLink(graph, registry, {multiply, "result"}, {add, "a"});
   pk::CreateLink(graph, registry, {add, "result"}, {output, "value"});

   auto& positions = graph.GetLayout().positions;
   positions[input] = {0.0f, 0.0f};
   positions[multiply] = {140.0f, 0.0f};
   positions[add] = {380.0f, 0.0f};
   positions[output] = {620.0f, 0.0f};
   return graph;
}


// A state machine of two states that move to each other, each with a blend graph that passes a
// value back, and a loop: to explore nested graphs. Double-click a node to open its graph.
pk::Graph
CreateNestedGraph(const pk::NodeRegistry& registry) {
   pk::Graph graph{std::string(GraphTest::OuterKind)};
   const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
   const pk::NodeId loop = pk::CreateNode(graph, registry, "test.loop");
   graph.GetLayout().positions[machine] = {0.0f, 0.0f};
   graph.GetLayout().positions[loop] = {0.0f, 150.0f};

   pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
   const pk::NodeId idle = pk::CreateNode(states, registry, "test.state");
   const pk::NodeId walk = pk::CreateNode(states, registry, "test.state");
   pk::CreateLink(states, registry, {idle, "out"}, {walk, "in"});
   pk::CreateLink(states, registry, {walk, "out"}, {idle, "in"});
   states.GetLayout().positions[idle] = {0.0f, 0.0f};
   states.GetLayout().positions[walk] = {300.0f, 0.0f};

   for (const pk::NodeId state : {idle, walk}) {
      pk::Graph& blend = *states.FindNode(state)->FindChild("blend");
      const pk::NodeId value = pk::CreateNode(blend, registry, "test.value");
      for (const pk::Node& node : blend.GetNodes()) {
         if (node.type == pk::InterfaceOutputNodeType) {
            pk::CreateLink(blend, registry, {value, "result"}, {node.id, "result"});
            blend.GetLayout().positions[node.id] = {250.0f, 0.0f};
         }
      }
      blend.GetLayout().positions[value] = {0.0f, 0.0f};
   }
   return graph;
}


// One open graph and everything the program keeps for it.
struct Document {
   std::filesystem::path path;
   pk::Graph graph;
   pk::GraphHistory history;
   // Each document has its own editor, which keeps its own view of the graph and its children.
   pk::GraphEditor editor;
   // Warnings from loading the file, kept for as long as the document is open.
   std::vector<pk::Diagnostic> loadDiagnostics;
   // Those, then validation's and the compiler's from the last compile.
   std::vector<pk::Diagnostic> diagnostics;
   // For math graphs that compiled. The instance points at the compiled graph, so it is reset
   // first whenever the compiled graph is replaced.
   std::optional<MathGraph::CompiledMathGraph> compiled;
   std::optional<MathGraph::MathGraphInstance> instance;

   Document(std::filesystem::path filePath, pk::Graph documentGraph, std::vector<pk::Diagnostic> warnings)
   : path(std::move(filePath))
   , graph(std::move(documentGraph))
   , history(graph)
   , loadDiagnostics(std::move(warnings)) {}
};


class NodeGraphApp {
public:
   NodeGraphApp(const pk::GraphicsApi api, std::filesystem::path path)
   : m_Window({.title = "Node Graph", .width = 1500, .height = 850})
   , m_Device({.api = api})
   , m_SwapChain(m_Device, m_Window)
   , m_ImGui(m_Window, m_Device, m_SwapChain, {}) {
      // Registration is explicit: the program decides which domains it knows about.
      MathGraph::RegisterMathNodes(m_Registry);
      GraphTest::RegisterTestNodes(m_Registry);

      if (!path.empty() && std::filesystem::exists(path)) {
         Open(path);
      }
      if (!m_Document) {
         SetDocument(std::make_unique<Document>(path.empty() ? std::filesystem::path("NodeGraph.pkgraph") : path, CreateMathGraph(m_Registry), std::vector<pk::Diagnostic>{}));
      }
   }

   ~NodeGraphApp() {
      m_Device.WaitIdle();
   }

   NodeGraphApp(const NodeGraphApp&) = delete;
   NodeGraphApp& operator=(const NodeGraphApp&) = delete;

   void Run() {
      while (!m_Window.ShouldClose()) {
         PKZL_PROFILE_FRAME();
         pk::Window::PollEvents();
         if (m_Window.IsMinimized()) {
            pk::Window::WaitEvents();
            continue;
         }
         m_ImGui.BeginFrame();
         DrawUi();
         auto frame = m_SwapChain.BeginFrame();
         if (!frame) {
            m_ImGui.EndFrame();
            continue;
         }
         m_ImGui.Render(*frame);
         m_SwapChain.EndFrame();
      }
   }

private:
   void SetDocument(std::unique_ptr<Document> document) {
      m_Document = std::move(document);
      m_PathText = pk::Filesystem::ToUtf8(m_Document->path);
      Compile();
      UpdateTitle();
   }

   void Open(const std::filesystem::path& path) {
      try {
         std::vector<pk::Diagnostic> warnings;
         pk::Graph graph = pk::LoadGraph(path, m_Registry, warnings);
         SetDocument(std::make_unique<Document>(path, std::move(graph), std::move(warnings)));
         PKZL_LOG_INFO("Opened '{}'", pk::Filesystem::ToUtf8(path));
      } catch (const std::exception& e) {
         PKZL_LOG_ERROR("{}", e.what());
      }
   }

   void Save(const std::filesystem::path& path) {
      try {
         pk::SaveGraph(m_Document->graph, m_Registry, path);
         m_Document->path = path;
         m_Document->history.MarkSaved();
         UpdateTitle();
         PKZL_LOG_INFO("Saved '{}'", pk::Filesystem::ToUtf8(path));
      } catch (const std::exception& e) {
         PKZL_LOG_ERROR("{}", e.what());
      }
   }

   // Validates the graph, and compiles it if it is a math graph. Called whenever its structure
   // changes. Value edits to a compiled graph skip this (see ApplyEdit).
   void Compile() {
      Document& document = *m_Document;
      document.instance.reset();
      document.compiled.reset();
      document.diagnostics = document.loadDiagnostics;
      if (document.graph.GetKind() == MathGraph::Kind) {
         document.compiled = MathGraph::CompileMathGraph(document.graph, m_Registry, document.diagnostics);
         if (document.compiled) {
            document.instance.emplace(*document.compiled);
         }
      } else {
         const std::vector<pk::Diagnostic> problems = pk::ValidateGraph(document.graph, m_Registry);
         document.diagnostics.insert(document.diagnostics.end(), problems.begin(), problems.end());
      }
   }

   void ApplyEdit(const pk::GraphEditResult& result) {
      Document& document = *m_Document;
      if (!result.finishedEdit.empty()) {
         document.history.Record(result.finishedEdit, document.graph);
         UpdateTitle();
      }
      if (result.change == pk::GraphChange::Values && result.node.size() == 1 && document.compiled && TrySetConstant(result.node.front(), result.field)) {
         return;
      }
      if (result.change >= pk::GraphChange::Values) {
         Compile();
      }
   }

   // Writes a node's changed value into the compiled graph: section 7.2 of the brief, value edits
   // without recompiling. Returns false if the value is not one of the compiled graph's
   // constants, for the caller to recompile instead.
   bool TrySetConstant(const pk::NodeId nodeId, const std::string& fieldName) {
      const pk::Node* node = m_Document->graph.FindNode(nodeId);
      const pk::NodeDescription* description = node != nullptr ? m_Registry.FindNode(node->type) : nullptr;
      const pk::FieldDescription* field = description != nullptr ? description->FindField(fieldName) : nullptr;
      if (field == nullptr || field->type != pk::FieldType::Float) {
         return false;
      }
      const float value = field->Get<float>(description->GetProperties(node->properties));
      return m_Document->compiled->SetConstant(nodeId, fieldName, value);
   }

   void Undo() {
      if (m_Document->history.CanUndo() && !pk::GraphEditor::IsEditing()) {
         m_Document->graph = m_Document->history.Undo();
         Compile();
         UpdateTitle();
      }
   }

   void Redo() {
      if (m_Document->history.CanRedo() && !pk::GraphEditor::IsEditing()) {
         m_Document->graph = m_Document->history.Redo();
         Compile();
         UpdateTitle();
      }
   }

   void UpdateTitle() {
      const std::string name = pk::Filesystem::ToUtf8(m_Document->path.filename());
      m_Window.SetTitle(std::format("Node Graph - {}{}", name, m_Document->history.IsSaved() ? "" : "*"));
   }

   void DrawUi() {
      DrawMenuBar();
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_RouteGlobal)) {
         Undo();
      }
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_RouteGlobal) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_RouteGlobal)) {
         Redo();
      }
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal)) {
         Save(m_Document->path);
      }

      // The graph first: DrawProperties shows what Draw left selected this frame.
      pk::GraphEditResult result;
      const float menuHeight = ImGui::GetFrameHeight();
      ImGui::SetNextWindowPos(ImVec2(0.0f, menuHeight), ImGuiCond_FirstUseEver);
      ImGui::SetNextWindowSize(ImVec2(1050_lp, 780_lp), ImGuiCond_FirstUseEver);
      if (ImGui::Begin("Graph")) {
         result |= m_Document->editor.Draw("Editor", m_Document->graph, m_Registry, m_Document->diagnostics);
      }
      ImGui::End();

      // The graph's inputs, and below them the properties of what is selected.
      ImGui::SetNextWindowPos(ImVec2(1060_lp, menuHeight), ImGuiCond_FirstUseEver);
      ImGui::SetNextWindowSize(ImVec2(420_lp, 610_lp), ImGuiCond_FirstUseEver);
      if (ImGui::Begin("Properties")) {
         result |= m_Document->editor.DrawInputs(m_Document->graph, m_Registry);
         ImGui::Spacing();
         result |= m_Document->editor.DrawProperties(m_Document->graph, m_Registry);
      }
      ImGui::End();
      ApplyEdit(result);

      DrawResult(menuHeight);
   }

   void DrawMenuBar() {
      if (!ImGui::BeginMainMenuBar()) {
         return;
      }
      if (ImGui::BeginMenu("File")) {
         if (ImGui::MenuItem("New Math Graph")) {
            SetDocument(std::make_unique<Document>("Math.pkgraph", CreateMathGraph(m_Registry), std::vector<pk::Diagnostic>{}));
         }
         if (ImGui::MenuItem("New Nested Graph")) {
            SetDocument(std::make_unique<Document>("Nested.pkgraph", CreateNestedGraph(m_Registry), std::vector<pk::Diagnostic>{}));
         }
         ImGui::Separator();
         if (ImGui::MenuItem("Save", "Ctrl+S")) {
            Save(m_Document->path);
         }
         ImGui::EndMenu();
      }
      if (ImGui::BeginMenu("Edit")) {
         const pk::GraphHistory& history = m_Document->history;
         if (ImGui::MenuItem(std::format("Undo {}", history.GetUndoDescription()).c_str(), "Ctrl+Z", false, history.CanUndo())) {
            Undo();
         }
         if (ImGui::MenuItem(std::format("Redo {}", history.GetRedoDescription()).c_str(), "Ctrl+Y", false, history.CanRedo())) {
            Redo();
         }
         ImGui::EndMenu();
      }
      ImGui::EndMainMenuBar();
   }

   // The file, the value the graph evaluates to, and its problems.
   void DrawResult(const float menuHeight) {
      ImGui::SetNextWindowPos(ImVec2(1060_lp, menuHeight + 620_lp), ImGuiCond_FirstUseEver);
      ImGui::SetNextWindowSize(ImVec2(420_lp, 290_lp), ImGuiCond_FirstUseEver);
      if (ImGui::Begin("Result")) {
         // The example has no file dialogs: files are named here, relative to the working
         // directory.
         ImGui::SetNextItemWidth(-140_lp);
         ImGui::InputText("##Path", &m_PathText);
         ImGui::SameLine();
         if (ImGui::Button("Open")) {
            Open(pk::Filesystem::FromUtf8(m_PathText));
         }
         ImGui::SameLine();
         if (ImGui::Button("Save As")) {
            Save(pk::Filesystem::FromUtf8(m_PathText));
         }
         ImGui::Separator();

         Document& document = *m_Document;
         if (document.instance) {
            // Evaluated every frame. The compiled graph is only rebuilt when the structure
            // changes, so this is a loop over a handful of function pointers.
            const pk::ScopedFont font(nullptr, pk::Theme::HeadingFontSize);
            ImGui::Text("Result: %g", document.instance->Evaluate());
         } else if (document.graph.GetKind() == MathGraph::Kind) {
            const pk::ScopedColor color(ImGuiCol_Text, pk::Theme::Error);
            ImGui::TextUnformatted("The graph does not compile.");
         } else {
            ImGui::TextDisabled("'%s' graphs have no compiler: they can be edited and saved, but not evaluated.", document.graph.GetKind().c_str());
         }

         for (const pk::Diagnostic& diagnostic : document.diagnostics) {
            const pk::ScopedColor color(ImGuiCol_Text, diagnostic.severity == pk::DiagnosticSeverity::Error ? pk::Theme::Error : pk::Theme::Warning);
            ImGui::TextWrapped("%s", pk::FormatDiagnostic(diagnostic, document.graph, m_Registry).c_str());
         }
      }
      ImGui::End();
   }

   pk::Window m_Window;
   pk::GraphicsDevice m_Device;
   pk::SwapChain m_SwapChain;
   pk::ImGuiLayer m_ImGui;

   pk::NodeRegistry m_Registry;
   std::unique_ptr<Document> m_Document;
   std::string m_PathText;
};


}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   pk::GraphicsApi api = pk::GraphicsApi::Vulkan;
   std::filesystem::path path;
   for (const std::string_view argument : std::span(argv, static_cast<std::size_t>(argc)).subspan(1)) {
      if (argument == "--d3d12") {
         api = pk::GraphicsApi::D3D12;
      } else {
         path = pk::Filesystem::FromUtf8(argument);
      }
   }

   int exitCode = 0;
   try {
      NodeGraphApp app(api, path);
      app.Run();
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
