#include "PikzelEd/Panels/GraphPanel.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Animation/RootMotion.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/Autosave.h"
#include "PikzelEd/DocumentFile.h"
#include "PikzelEd/FileChangeControls.h"
#include "PikzelEd/FileDialogs.h"
#include "PikzelEd/Toasts.h"
#include "PikzelImGui/GraphEditor.h"
#include "PikzelImGui/GraphHistory.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <any>
#include <array>
#include <cmath>
#include <exception>
#include <format>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

struct GraphPanel::Document {
   uint32_t id = 0;
   // Empty for a graph never saved.
   std::filesystem::path path;
   // That file's id as a source, by which it is found if it is moved, and its recovery file named.
   // Null for a graph never saved.
   AssetId sourceId;
   DocumentFile file;
   Graph graph;
   GraphHistory history;
   GraphEditor editor;
   AutosaveCopy autosave;
   // Warnings from loading the file, shown for as long as it is open.
   std::vector<Diagnostic> loadDiagnostics;
   // Those, and validation's, from the last time the graph changed.
   std::vector<Diagnostic> diagnostics;

   // Whose graph instance is shown on the nodes: the selected character, if it plays the graph,
   // or else the first that does (Follow); nobody's (Off); or one character, chosen from the
   // list (Character), by its Id, which survives play mode copying the scene.
   enum class DebugMode : uint8_t {
      Follow,
      Off,
      Character,
   };
   DebugMode debugMode = DebugMode::Follow;
   Id debugCharacter;

   // The joints of the skeleton an animation graph is authored against (its
   // AnimationGraphProperties), read when the skeleton changes, for the editor to offer and
   // validation to check names against. skeletonProblem says why there are none, if the graph
   // names a skeleton.
   AssetId jointsSkeleton;
   std::vector<JointListEntry> joints;
   std::string skeletonName;
   std::string skeletonProblem;

   Document(const uint32_t documentId, std::filesystem::path filePath, Graph documentGraph, std::vector<Diagnostic> warnings, const Autosave& autosaves)
   : id(documentId)
   , path(std::move(filePath))
   , graph(std::move(documentGraph))
   , history(graph)
   , autosave(autosaves, GraphFileExtension)
   , loadDiagnostics(std::move(warnings)) {}

   // A graph whose file is gone is unsaved even with no edits: this is the only copy left.
   bool HasUnsavedChanges() const {
      return !history.IsSaved() || file.GetChange() == FileChange::Missing;
   }

   std::string GetName() const {
      return path.empty() ? std::string("Untitled") : Filesystem::ToUtf8(path.filename());
   }
};


namespace {

constexpr std::array s_GraphFilters = {FileFilter{.name = "Pikzel graph", .extensions = "pkgraph"}};


struct LoadedGraph {
   std::optional<Graph> graph;
   std::vector<Diagnostic> warnings;
};


// Reads the graph file at path into loaded, for a DocumentFile. Both must outlive what it returns.
DocumentFile::Parse
MakeParser(const std::filesystem::path& path, const NodeRegistry& registry, LoadedGraph& loaded) {
   return [&](const std::string& text) {
      loaded.graph = DeserializeGraph(text, registry, loaded.warnings, path.parent_path());
   };
}

}


GraphPanel::GraphPanel(const NodeRegistry& registry, const std::span<const NewGraphKind> newKinds, const AssetDatabase& database, AnimationSystem& animation, const FileDialogs& fileDialogs, const Autosave& autosave, Toasts& toasts, std::function<void()> onSaved)
: Panel("Graph", PKZL_ICON_GRAPH)
, m_Registry(registry)
, m_NewKinds(newKinds)
, m_Database(database)
, m_Animation(animation)
, m_FileDialogs(fileDialogs)
, m_Autosave(autosave)
, m_Toasts(toasts)
, m_OnSaved(std::move(onSaved)) {
   // Opened by double-clicking a graph in the asset browser (see Open), or from the View menu.
   SetOpenByDefault(false);
}


GraphPanel::~GraphPanel() = default;


void
GraphPanel::Open(const std::filesystem::path& path) {
   SetOpen(true);
   for (const std::unique_ptr<Document>& document : m_Documents) {
      FollowMovedFile(m_Database, document->sourceId, document->path);
      // Fails if either file is gone, such as one deleted outside the editor while it is open here:
      // not the same file, then. If it is path that is gone, loading it below says so.
      std::error_code error;
      if (!document->path.empty() && std::filesystem::equivalent(document->path, path, error)) {
         m_SelectRequest = document.get();
         return;
      }
   }
   try {
      DocumentFile file;
      LoadedGraph loaded;
      file.Load(path, MakeParser(path, m_Registry, loaded));
      auto document = std::make_unique<Document>(m_NextDocumentId++, path, std::move(*loaded.graph), std::move(loaded.warnings), m_Autosave);
      document->file = std::move(file);
      Validate(*document);
      m_SelectRequest = document.get();
      m_Documents.push_back(std::move(document));
      PKZL_LOG_INFO("Opened graph '{}'", Filesystem::ToUtf8(path));
      UpdateSourceId(*m_Documents.back());
      RecoverAutosave(*m_Documents.back());
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}


// The file has already moved, so paths are compared as they are written rather than by what they
// name on disk, which std::filesystem::equivalent would need the old file for.
void
GraphPanel::RenameFile(const std::filesystem::path& from, const std::filesystem::path& to) {
   const std::filesystem::path normalFrom = from.lexically_normal();
   for (const std::unique_ptr<Document>& document : m_Documents) {
      if (document->path.empty()) {
         continue;
      }
      const std::filesystem::path relative = document->path.lexically_normal().lexically_relative(normalFrom);
      if (relative.empty() || *relative.begin() == "..") {
         continue;
      }
      document->path = relative == "." ? to : to / relative;
   }
}


void
GraphPanel::OnImGui(EditorContext& context) {
   DrawToolbar();

   if (m_Documents.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("No graphs are open. Double-click a graph (.pkgraph) in the asset browser to open it, or create one with New.");
      return;
   }

   m_Active = nullptr;
   if (ImGui::BeginTabBar("Documents", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_AutoSelectNewTabs)) {
      for (const std::unique_ptr<Document>& document : m_Documents) {
         bool isOpen = true;
         ImGuiTabItemFlags flags = document->HasUnsavedChanges() ? ImGuiTabItemFlags_UnsavedDocument : ImGuiTabItemFlags_None;
         if (m_SelectRequest == document.get()) {
            flags |= ImGuiTabItemFlags_SetSelected;
         }
         const std::string label = std::format("{}{}###Document{}", document->file.GetChange() == FileChange::None ? "" : PKZL_ICON_WARNING " ", document->GetName(), document->id);
         if (ImGui::BeginTabItem(label.c_str(), &isOpen, flags)) {
            m_Active = document.get();
            DrawDocument(*document, context);
            ImGui::EndTabItem();
         }
         if (!isOpen) {
            m_CloseRequest = document.get();
         }
      }
      ImGui::EndTabBar();
   }
   m_SelectRequest = nullptr;

   // A document with nothing unsaved closes at once; otherwise the user is asked. If saving it then
   // raises the question of its file, closing waits for that answer.
   DrawFileQuestion();
   if (m_CloseRequest != nullptr && !m_CloseRequest->HasUnsavedChanges()) {
      Close(*m_CloseRequest);
   } else if (m_CloseRequest != nullptr && m_FileQuestion == nullptr && !ImGui::IsPopupOpen("Close Graph")) {
      ImGui::OpenPopup("Close Graph");
   }
   DrawCloseConfirmation();

   // These take precedence over the editor's own shortcuts for the scene while the panel has
   // the focus, as focused routes win over global ones.
   if (m_Active != nullptr) {
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S)) {
         Save(*m_Active);
      }
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_Repeat)) {
         Undo(*m_Active);
      }
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_Repeat) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_Repeat)) {
         Redo(*m_Active);
      }
   }
}


void
GraphPanel::DrawToolbar() {
   if (ImGui::Button(PKZL_ICON_FILE_PLUS " New")) {
      ImGui::OpenPopup("NewGraph");
   }
   if (ImGui::BeginPopup("NewGraph")) {
      for (const NewGraphKind& kind : m_NewKinds) {
         if (ImGui::MenuItem(kind.label)) {
            auto document = std::make_unique<Document>(m_NextDocumentId++, std::filesystem::path(), Graph(std::string(kind.kind)), std::vector<Diagnostic>{}, m_Autosave);
            Validate(*document);
            m_SelectRequest = document.get();
            m_Documents.push_back(std::move(document));
         }
      }
      ImGui::EndPopup();
   }

   const ScopedDisabled disabled(m_Active == nullptr);
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_FLOPPY_DISK " Save") && m_Active != nullptr) {
      Save(*m_Active);
   }
   ImGui::SetItemTooltip("Ctrl+S");
   ImGui::SameLine();
   if (ImGui::Button(PKZL_ICON_FLOPPY_DISK_BACK " Save As...") && m_Active != nullptr) {
      SaveAs(*m_Active);
   }
   ImGui::SameLine();
   {
      const ScopedDisabled noUndo(m_Active == nullptr || !m_Active->history.CanUndo());
      if (ImGui::Button(PKZL_ICON_ARROW_U_UP_LEFT " Undo") && m_Active != nullptr) {
         Undo(*m_Active);
      }
      if (m_Active != nullptr && m_Active->history.CanUndo()) {
         ImGui::SetItemTooltip("Undo %s (Ctrl+Z)", std::string(m_Active->history.GetUndoDescription()).c_str());
      }
   }
   ImGui::SameLine();
   {
      const ScopedDisabled noRedo(m_Active == nullptr || !m_Active->history.CanRedo());
      if (ImGui::Button(PKZL_ICON_ARROW_U_UP_RIGHT " Redo") && m_Active != nullptr) {
         Redo(*m_Active);
      }
      if (m_Active != nullptr && m_Active->history.CanRedo()) {
         ImGui::SetItemTooltip("Redo %s (Ctrl+Y)", std::string(m_Active->history.GetRedoDescription()).c_str());
      }
   }
}


// On the left, the graph's inputs, then the selection's properties and the graph's problems
// below them; the graph on the right.
void
GraphPanel::DrawDocument(Document& document, EditorContext& context) {
   DrawFileChangeNotice(document.file);
   GraphEditResult result;
   const ImGuiTableFlags tableFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
   if (ImGui::BeginTable("Document", 2, tableFlags, ImGui::GetContentRegionAvail())) {
      ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 0.25f);
      ImGui::TableSetupColumn("Graph", ImGuiTableColumnFlags_WidthStretch, 0.75f);
      ImGui::TableNextRow();

      // The graph is drawn first, though it is on the right: DrawProperties shows what Draw
      // left selected this frame.
      ImGui::TableSetColumnIndex(1);
      if (ImGui::BeginChild("Graph")) {
         std::vector<NodeDebugState> debug;
         if (document.graph.GetKind() == AnimationGraphKind) {
            if (const AnimationGraphInstance* instance = DrawDebugTarget(document, context)) {
               debug = MakeDebugStates(document, *instance);
            }
         }
         result |= document.editor.Draw("Editor", document.graph, m_Registry, document.diagnostics, debug);
      }
      ImGui::EndChild();

      ImGui::TableSetColumnIndex(0);
      if (ImGui::BeginChild("Details")) {
         result |= document.editor.DrawInputs(document.graph, m_Registry);
         ImGui::Spacing();
         result |= document.editor.DrawProperties(document.graph, m_Registry, &m_Database, [this](Graph& root, Graph& graph, Node& node) {
            return DrawNodeActions(root, graph, node);
         });
         if (!document.diagnostics.empty()) {
            ImGui::SeparatorText("Problems");
            for (const Diagnostic& diagnostic : document.diagnostics) {
               const ScopedColor color(ImGuiCol_Text, diagnostic.severity == DiagnosticSeverity::Error ? Theme::Error : Theme::Warning);
               ImGui::TextWrapped("%s", FormatDiagnostic(diagnostic, document.graph, m_Registry).c_str());
            }
         }
      }
      ImGui::EndChild();
      ImGui::EndTable();
   }

   if (!result.finishedEdit.empty()) {
      document.history.Record(result.finishedEdit, document.graph);
   }
   // Every change that is not just layout is checked afresh. Compiling a hand-made graph takes
   // microseconds, so there is nothing to gain from updating the result in place.
   if (result.change >= GraphChange::Values) {
      Validate(document);
   }
}


// The characters that can be watched are those whose Animator plays the document's graph: the
// compiled asset of the document's file, which has the source's id. They are listed by Id, so
// that the list, and which is first, stays put from frame to frame.
//
// What plays is the graph as last compiled, which is the saved file, or, if that failed to
// compile, the last version that did. Shown over a document with changes not saved, or with
// errors, its state would be laid over nodes it was not compiled from (a node added since showing
// nothing, a relinked one showing its old share), which misleads more than it helps. So watching
// pauses until the document matches what plays: saved, and compiling.
const AnimationGraphInstance*
GraphPanel::DrawDebugTarget(Document& document, const EditorContext& context) {
   const AssetSource* source = FindSource(document);
   const AssetId graphId = source != nullptr ? source->id : AssetId{};
   std::vector<Entity> characters;
   if (!graphId.IsNull()) {
      context.scene.Each<const Animator>([&](const Entity entity, const Animator& animator) {
         if (animator.Graph == graphId) {
            characters.push_back(entity);
         }
      });
      std::ranges::sort(characters, {}, [&](const Entity entity) {
         return context.scene.Get<const Id>(entity).Value;
      });
   }

   Entity watched;
   if (document.debugMode == Document::DebugMode::Character) {
      const Entity chosen = context.scene.FindEntity(document.debugCharacter);
      if (std::ranges::contains(characters, chosen)) {
         watched = chosen;
      }
   }
   if (document.debugMode != Document::DebugMode::Off && watched.IsNull() && !characters.empty()) {
      watched = std::ranges::contains(characters, context.selection.GetActive()) ? context.selection.GetActive() : characters.front();
   }

   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted("Watch");
   ImGui::SameLine();
   std::string preview;
   if (document.debugMode == Document::DebugMode::Off) {
      preview = "Off";
   } else if (!watched.IsNull()) {
      preview = GetEntityLabel(context.scene, watched);
   } else {
      preview = graphId.IsNull() ? "Nothing (save the graph to play it)" : "Nothing (no Animator plays this graph)";
   }
   ImGui::SetNextItemWidth(240_lp);
   if (ImGui::BeginCombo("##Watch", preview.c_str())) {
      if (ImGui::Selectable("Follow Selection", document.debugMode == Document::DebugMode::Follow)) {
         document.debugMode = Document::DebugMode::Follow;
      }
      ImGui::SetItemTooltip("The selected character, if it plays this graph, or else the first that does.");
      if (ImGui::Selectable("Off", document.debugMode == Document::DebugMode::Off)) {
         document.debugMode = Document::DebugMode::Off;
      }
      if (!characters.empty()) {
         ImGui::Separator();
      }
      for (const Entity character : characters) {
         const Id id = context.scene.Get<const Id>(character);
         const ScopedId scopedId(static_cast<int>(id.Value));
         const bool isChosen = document.debugMode == Document::DebugMode::Character && document.debugCharacter == id;
         if (ImGui::Selectable(GetEntityLabel(context.scene, character).c_str(), isChosen)) {
            document.debugMode = Document::DebugMode::Character;
            document.debugCharacter = id;
         }
      }
      ImGui::EndCombo();
   }
   ImGui::SetItemTooltip("Whose graph to show as it plays.");

   if (watched.IsNull()) {
      return nullptr;
   }
   const bool hasErrors = std::ranges::any_of(document.diagnostics, [](const Diagnostic& diagnostic) {
      return diagnostic.severity == DiagnosticSeverity::Error;
   });
   if (!document.history.IsSaved() || hasErrors) {
      ImGui::SameLine();
      ImGui::TextDisabled(hasErrors ? "(paused: fix the graph's errors to watch it)" : "(paused: save the graph to watch it)");
      ImGui::SetItemTooltip("The character plays the graph as last compiled, which does not match the nodes shown.");
      return nullptr;
   }
   const AnimationGraphInstance* instance = m_Animation.FindGraphInstance(context.scene, watched);
   if (instance == nullptr) {
      ImGui::SameLine();
      ImGui::TextDisabled("(not playing yet)");
   }
   return instance;
}


// Each compiled node is shown on the authored node it came from: how much of the pose it makes,
// as the weight, its time as a bar, and for a node that takes poses, its own weight. A clip
// chosen through a clip input is named, as the node shows only the link. A State Machine names
// the state it is in, and each of its states says whether it is the one playing, or being left
// or entered, with its share of the pose. Graph input nodes, in any graph, show their input's
// value. The Output Pose node has no compiled node of its own, and nodes the compiler left out
// (those not leading to the output) are shown as they are.
std::vector<NodeDebugState>
GraphPanel::MakeDebugStates(const Document& document, const AnimationGraphInstance& instance) const {
   const CompiledAnimationGraph& graph = instance.GetGraph();
   const auto getAssetName = [&](const AssetId id) {
      if (id.IsNull()) {
         return std::string("None");
      }
      const AssetInfo* asset = m_Database.FindAsset(id);
      return asset != nullptr ? asset->name : std::string("Missing");
   };

   std::vector<NodeDebugState> states;
   // The state for the authored node at a path, made the first time it is asked for: a Clip
   // State is both a compiled Play Clip and a state of its machine, and shows both.
   const auto findState = [&](const std::vector<NodeId>& path) -> NodeDebugState& {
      const auto found = std::ranges::find(states, path, &NodeDebugState::node);
      return found != states.end() ? *found : states.emplace_back(NodeDebugState{.node = path});
   };
   const auto appendText = [](NodeDebugState& debug, const std::string_view text) {
      debug.text += debug.text.empty() ? std::string(text) : std::format("\n{}", text);
   };

   // Any State nodes have nothing compiled of their own to name them, so they are found in the
   // authored graph, by the path of the State Machine that owns them.
   std::vector<std::vector<NodeId>> anyStates;
   ForEachGraph(document.graph, m_Registry, [&](const GraphVisit& visit) {
      for (const Node& node : visit.graph.GetNodes()) {
         if (node.type == AnyStateNodeType) {
            std::vector<NodeId>& path = anyStates.emplace_back(visit.path.begin(), visit.path.end());
            path.push_back(node.id);
         }
      }
   });

   const std::vector<AnimationNodeState> nodes = instance.InspectNodes();
   for (std::size_t i = 0; i < nodes.size(); ++i) {
      const AnimationGraphNode& node = graph.GetNodes()[i];
      const AnimationNodeState& state = nodes[i];
      if (node.source.empty()) {
         continue;
      }
      NodeDebugState& debug = findState(node.source);
      debug.weight = state.weight;
      // A clip not sampled has no time worth showing: a Sample Clip's time is set whether or not
      // it is used.
      if (state.weight > NegligibleBlendWeight) {
         debug.progress = state.time;
      }
      if (state.currentState) {
         // A state machine's states are shown in its child graph, each with its share of the
         // pose, the one being played named as current and the one being entered with how far
         // through the transition it is.
         const AnimationStateMachine& machine = graph.GetStateMachines()[node.stateMachine];
         const std::string& current = machine.states[*state.currentState].name;
         debug.text = state.nextState ? std::format("{} to {}, {:.0f}%", current, machine.states[*state.nextState].name, state.transitionProgress * 100.0f) : state.isFinished ? std::format("{} (finished)", current)
                                                                                                                                                                               : current;
         // An inertialized transition has already switched: what is left is the offset decaying.
         const std::string inertializing = state.inertialization ? std::format("inertializing, {:.0f}%", state.inertializationProgress * 100.0f) : std::string();
         if (!inertializing.empty()) {
            debug.text += std::format(" ({})", inertializing);
         }
         // The current state's title bar is tinted, and a transition is lit only while it runs: the link
         // it was authored as, from its state, or from Any State, to the state being entered.
         // Every other transition is drawn as not in use, as it is only a way the machine could go.
         const auto isOwnAnyState = [&](const std::vector<NodeId>& path) {
            return path.size() == node.source.size() + 1 && std::ranges::equal(node.source, std::span(path).first(node.source.size()));
         };
         for (const std::vector<NodeId>& anyState : anyStates) {
            if (isOwnAnyState(anyState)) {
               NodeDebugState& anyStateDebug = findState(anyState);
               anyStateDebug.linkWeights.emplace();
               anyStateDebug.highlightPinType = PosePinType;
            }
         }
         // Both are drawn in the pose's color, as a state and a transition carry the machine's
         // pose as the pose links of a graph do.
         for (uint32_t s = 0; s < machine.states.size(); ++s) {
            NodeDebugState& stateDebug = findState(machine.states[s].source);
            stateDebug.linkWeights.emplace();
            // In a transition, the tint moves from the state being left to the one being entered
            // with their shares of the machine's pose. A machine not in use, such as one finished
            // and left by the machine above it, keeps its current state, but plays nothing, so it
            // is drawn faded with nothing lit.
            if (state.weight > 0.0f) {
               if (s == *state.currentState) {
                  stateDebug.highlight = 1.0f - state.transitionProgress;
               } else if (state.nextState && s == *state.nextState) {
                  stateDebug.highlight = state.transitionProgress;
               }
            }
            stateDebug.highlightPinType = PosePinType;
         }
         if (state.transition && state.nextState) {
            const uint32_t transition = *state.transition;
            const NodeId target = machine.states[*state.nextState].source.back();
            const float linkWeight = state.weight;
            if (transition >= machine.firstAnyStateTransition && transition < machine.firstAnyStateTransition + machine.anyStateTransitionCount) {
               // The compiled transition does not say which Any State it came from, when a
               // machine has several: each one's link to the state entered is lit.
               for (const std::vector<NodeId>& anyState : anyStates) {
                  if (isOwnAnyState(anyState)) {
                     findState(anyState).linkWeights->emplace_back(target, linkWeight);
                  }
               }
            } else {
               for (const AnimationMachineState& from : machine.states) {
                  if (transition >= from.firstTransition && transition < from.firstTransition + from.transitionCount) {
                     findState(from.source).linkWeights->emplace_back(target, linkWeight);
                  }
               }
            }
         }
         for (uint32_t s = 0; s < machine.states.size(); ++s) {
            NodeDebugState& stateDebug = findState(machine.states[s].source);
            if (s == *state.currentState) {
               stateDebug.weight = state.weight * (1.0f - state.transitionProgress);
               // After an interruption, what is left is the pose the machine showed then, held.
               appendText(stateDebug, state.nextState ? (state.isFromHeldPose ? "Leaving, held after an interruption" : "Leaving") : state.isFinished ? "Current, finished"
                                                                                                                                                      : "Current");
               if (!inertializing.empty()) {
                  appendText(stateDebug, inertializing);
               }
            } else if (state.nextState && s == *state.nextState) {
               stateDebug.weight = state.weight * state.transitionProgress;
               appendText(stateDebug, std::format("Entering, {:.0f}%", state.transitionProgress * 100.0f));
            } else {
               stateDebug.weight = 0.0f;
            }
         }
         continue;
      }
      if (state.blendWeight || state.point) {
         if (state.blendWeight) {
            debug.text = std::format("Weight {:.2f}", *state.blendWeight);
         } else if (graph.GetBlendSpaces()[node.blendSpace].IsTwoDimensional()) {
            debug.text = std::format("X {:.2f}, Y {:.2f}", (*state.point)[0], (*state.point)[1]);
         } else {
            debug.text = std::format("X {:.2f}", (*state.point)[0]);
         }
         if (state.isSynchronised) {
            debug.text += ", synchronised";
         }
      } else if (node.clip < graph.GetClipInputs().size()) {
         appendText(debug, getAssetName(instance.GetClips()[node.clip]));
      }
      // How far short of its target a chain fell is measured in the skeleton's model space, the
      // units of the model.
      if (state.ik) {
         switch (state.ik->status) {
            case IKNodeStatus::NotEvaluated:
               appendText(debug, "Not evaluated");
               break;
            case IKNodeStatus::Skipped:
               appendText(debug, "Skipped");
               break;
            case IKNodeStatus::NoChain:
               appendText(debug, "No chain on this skeleton");
               break;
            case IKNodeStatus::NoTargetValue:
               appendText(debug, "No target");
               break;
            case IKNodeStatus::Solved:
               appendText(debug, state.ik->isReached ? std::string("Reached") : std::format("Missed by {:.3g}", state.ik->error));
               break;
         }
      }
   }

   // Graph input and Curve nodes, in every graph of the document: a state's graph can read them too.
   ForEachGraph(document.graph, m_Registry, [&](const GraphVisit& visit) {
      for (const Node& node : visit.graph.GetNodes()) {
         if (node.type == CurveNodeType) {
            // The curve in the graph's whole pose. A weight reads it from the pose its node builds on
            // instead, and that node shows what it got.
            const float value = FindCurveValue(instance.GetCurves(), std::any_cast<const CurveNode&>(node.properties).Name).value_or(0.0f);
            std::vector<NodeId> path(visit.path.begin(), visit.path.end());
            path.push_back(node.id);
            states.push_back({.node = std::move(path), .text = std::format("{:.2f}", value)});
            continue;
         }
         if (node.type != GraphInputNodeType) {
            continue;
         }
         const std::string& name = std::any_cast<const GraphInputNode&>(node.properties).Input;
         std::string text;
         if (const std::optional<uint32_t> input = graph.FindInput(name)) {
            const float value = instance.GetInputValues()[*input];
            text = graph.GetInputs()[*input].type == AnimationValueType::Float ? std::format("{:.2f}", value) : std::string(value != 0.0f ? "On" : "Off");
         } else if (const std::optional<uint32_t> vectorInput = graph.FindVectorInput(name)) {
            const std::array<float, 4> value = instance.GetVectorInput(*vectorInput);
            if (graph.GetVectorInputs()[*vectorInput].type == AnimationVectorType::Vector3) {
               text = std::format("{:.2f}, {:.2f}, {:.2f}", value[0], value[1], value[2]);
            } else {
               text = std::format("{:.2f}, {:.2f}, {:.2f}, {:.2f}", value[0], value[1], value[2], value[3]);
            }
         } else if (const std::optional<uint32_t> clipInput = graph.FindClipInput(name)) {
            text = getAssetName(instance.GetClipInputValues()[*clipInput]);
         } else {
            continue;
         }
         std::vector<NodeId> path(visit.path.begin(), visit.path.end());
         path.push_back(node.id);
         states.push_back({.node = std::move(path), .text = std::move(text)});
      }
   });
   return states;
}


// An animation graph is checked by compiling it, which validates it and then finds what only
// its compiler knows to be wrong (a node with no clip, nodes that do nothing), so that the
// problems shown are the ones compiling the saved file would report.
namespace {

// Warns about each joint named by a node (in a String field hinted as naming a joint) that the
// skeleton does not have, in graph and the graphs nested in it.
void
CheckJointNames(const Graph& graph, const NodeRegistry& registry, const std::span<const JointListEntry> joints, const std::string_view skeletonName, std::vector<NodeId>& path, std::vector<Diagnostic>& diagnostics) {
   for (const Node& node : graph.GetNodes()) {
      path.push_back(node.id);
      const NodeDescription* description = registry.FindNode(node.type);
      const void* properties = description != nullptr ? description->GetProperties(node.properties) : nullptr;
      if (properties != nullptr) {
         for (const FieldDescription& field : description->fields) {
            if (field.type != FieldType::String || field.settings.hint != FieldHint::Joint) {
               continue;
            }
            const std::string& joint = field.Get<std::string>(properties);
            if (!joint.empty() && !std::ranges::contains(joints, joint, &JointListEntry::name)) {
               diagnostics.push_back({.severity = DiagnosticSeverity::Warning, .path = path, .message = std::format("The skeleton '{}' has no joint named '{}' ({})", skeletonName, joint, field.label)});
            }
         }
      }
      for (const ChildGraph& child : node.children) {
         CheckJointNames(child.graph, registry, joints, skeletonName, path, diagnostics);
      }
      path.pop_back();
   }
}

}


GraphEditResult
GraphPanel::DrawNodeActions(Graph& root, Graph& graph, Node& node) const {
   const bool isOneDimensional = node.type == BlendSpace1DNodeType;
   if (!isOneDimensional && node.type != BlendSpace2DNodeType) {
      return {};
   }

   GraphEditResult result;
   ImGui::Spacing();
   if (ImGui::Button("Place Samples at Clip Speeds")) {
      result = PlaceBlendSpaceSamples(root, graph, node);
   }
   ImGui::SetItemTooltip("%s", isOneDimensional ? "Moves each sample to how fast its clip's root motion moves the character, in m/s, so that the speed gameplay sets plays the clip that covers the ground at that speed." : "Moves each sample to its clip's root motion velocity, in m/s: X to the character's right, Y forwards.");

   // A blend space driven by a graph input whose range stops short of some samples can never play
   // them on their own, as the input is clamped to its range.
   const auto checkAxis = [&](const std::string_view pin, const char* axis, const float lowest, const float highest) {
      const std::vector<const Link*> links = FindLinksTo(graph, {.node = node.id, .pin = std::string(pin)});
      const Node* from = links.empty() ? nullptr : graph.FindNode(links.front()->from.node);
      if (from == nullptr || from->type != GraphInputNodeType) {
         return;
      }
      const GraphInput* input = root.FindInput(std::any_cast<const GraphInputNode&>(from->properties).Input);
      if (input == nullptr || input->min >= input->max || (lowest >= input->min && highest <= input->max)) {
         return;
      }
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("Samples' %s runs from %.2f to %.2f, beyond the range of the graph input '%s' (%.2f to %.2f), which is clamped to it.", axis, lowest, highest, input->name.c_str(), input->min, input->max);
   };
   if (isOneDimensional) {
      const auto& samples = std::any_cast<const BlendSpace1DNode&>(node.properties).Samples;
      if (!samples.empty()) {
         const auto [lowest, highest] = std::ranges::minmax(samples, {}, &BlendSpace1DSample::X);
         checkAxis("x", "X", lowest.X, highest.X);
      }
   } else {
      const auto& samples = std::any_cast<const BlendSpace2DNode&>(node.properties).Samples;
      if (!samples.empty()) {
         const auto [lowestX, highestX] = std::ranges::minmax(samples, {}, &BlendSpace2DSample::X);
         const auto [lowestY, highestY] = std::ranges::minmax(samples, {}, &BlendSpace2DSample::Y);
         checkAxis("x", "X", lowestX.X, highestX.X);
         checkAxis("y", "Y", lowestY.Y, highestY.Y);
      }
   }
   return result;
}


// A clip's speed is that of its root track (GetRootMotionVelocity), but the root track is in its
// own skeleton's model space and size, and the graph may play it on another skeleton, through a
// Retarget, as the AnimationSystem does. A clip made for a Z-up rig moves along -Y in its own
// space and along +Z once retargeted, and one made for a taller character covers more ground
// than it will on a shorter one. So the velocity is retargeted to the graph's skeleton first,
// as the root motion itself will be when the graph plays (RetargetRootMotion), and then scaled
// by the Play Clip node's own speed.
//
// A 1D blend space is placed by speed across the ground, whichever way the clip goes, as it is
// usually driven by how fast the character moves. A 2D one is placed by velocity: X along the
// character's right (-X, facing +Z), Y forwards, the usual layout for strafing.
GraphEditResult
GraphPanel::PlaceBlendSpaceSamples(const Graph& root, const Graph& graph, Node& node) const {
   AssetId graphSkeletonId;
   if (const auto* properties = std::any_cast<AnimationGraphProperties>(&root.GetProperties())) {
      graphSkeletonId = properties->Skeleton;
   }

   std::map<AssetId, Skeleton> skeletons;
   const auto findSkeleton = [&](const AssetId id) -> const Skeleton& {
      auto found = skeletons.find(id);
      if (found == skeletons.end()) {
         found = skeletons.emplace(id, ReadAssetFile<SkeletonAsset>(m_Database.GetCompiledDirectory(), id).skeleton).first;
      }
      return found->second;
   };

   // The velocity each sample's clip moves the character at, or nothing for a sample that cannot
   // be placed.
   const auto findVelocity = [&](const std::size_t sample) -> std::optional<rtm::vector4f> {
      const std::vector<const Link*> links = FindLinksTo(graph, {.node = node.id, .pin = std::format("samples.{}", sample)});
      const Node* from = links.empty() ? nullptr : graph.FindNode(links.front()->from.node);
      if (from == nullptr) {
         PKZL_LOG_WARN("Blend space sample {} is not linked, so it was left where it is", sample);
         return std::nullopt;
      }
      if (from->type != PlayClipNodeType) {
         PKZL_LOG_WARN("Blend space sample {} is not fed by a Play Clip node, so it was left where it is", sample);
         return std::nullopt;
      }
      const auto& playClip = std::any_cast<const PlayClipNode&>(from->properties);
      const AssetInfo* asset = playClip.Clip.IsNull() ? nullptr : m_Database.FindAsset(playClip.Clip);
      if (asset == nullptr || asset->type != AssetType::Clip) {
         PKZL_LOG_WARN("Blend space sample {} plays no clip, so it was left where it is", sample);
         return std::nullopt;
      }
      try {
         const ClipAsset clip = ReadAssetFile<ClipAsset>(m_Database.GetCompiledDirectory(), playClip.Clip);
         if (!clip.clip.HasRootMotion()) {
            PKZL_LOG_WARN("Blend space sample {} plays '{}', which has no root motion, so it was left where it is", sample, asset->name);
            return std::nullopt;
         }
         rtm::vector4f velocity = GetRootMotionVelocity(clip.clip);
         if (!graphSkeletonId.IsNull() && clip.skeleton != graphSkeletonId) {
            const Retarget retarget(findSkeleton(clip.skeleton), findSkeleton(graphSkeletonId));
            velocity = RetargetRootMotion(retarget, rtm::vqv_set(rtm::quat_identity(), velocity, rtm::vector_set(1.0f))).translation;
         }
         return rtm::vector_mul(velocity, playClip.Speed);
      } catch (const std::exception& e) {
         PKZL_LOG_WARN("Blend space sample {} was left where it is: {}", sample, e.what());
         return std::nullopt;
      }
   };

   // To the nearest millimetre per second, which is far finer than anyone can see, and reads
   // better in the properties than seven decimal places.
   const auto round = [](const float value) {
      return std::round(value * 1000.0f) / 1000.0f;
   };

   uint32_t placedCount = 0;
   if (node.type == BlendSpace1DNodeType) {
      auto& samples = std::any_cast<BlendSpace1DNode&>(node.properties).Samples;
      for (std::size_t i = 0; i < samples.size(); ++i) {
         if (const std::optional<rtm::vector4f> velocity = findVelocity(i)) {
            const float x = rtm::vector_get_x(*velocity);
            const float z = rtm::vector_get_z(*velocity);
            samples[i].X = round(std::sqrt(x * x + z * z));
            ++placedCount;
         }
      }
   } else {
      auto& samples = std::any_cast<BlendSpace2DNode&>(node.properties).Samples;
      for (std::size_t i = 0; i < samples.size(); ++i) {
         if (const std::optional<rtm::vector4f> velocity = findVelocity(i)) {
            samples[i].X = round(-rtm::vector_get_x(*velocity));
            samples[i].Y = round(rtm::vector_get_z(*velocity));
            ++placedCount;
         }
      }
   }

   if (placedCount == 0) {
      return {};
   }
   PKZL_LOG_INFO("Placed {} blend space samples at their clips' speeds", placedCount);
   return {.change = GraphChange::Values, .finishedEdit = "Place Samples at Clip Speeds"};
}


void
GraphPanel::Validate(Document& document) const {
   document.diagnostics = document.loadDiagnostics;
   if (document.graph.GetKind() == AnimationGraphKind) {
      CompileAnimationGraph(document.graph, m_Registry, document.diagnostics);
      // The compiler cannot check joint names, as a graph plays on any skeleton; the skeleton the
      // graph is authored against says which are probably misspelt.
      UpdateJoints(document);
      if (!document.skeletonProblem.empty()) {
         document.diagnostics.push_back({.severity = DiagnosticSeverity::Warning, .message = document.skeletonProblem});
      } else if (!document.joints.empty()) {
         std::vector<NodeId> path;
         CheckJointNames(document.graph, m_Registry, document.joints, document.skeletonName, path, document.diagnostics);
      }
      return;
   }
   const std::vector<Diagnostic> problems = ValidateGraph(document.graph, m_Registry);
   document.diagnostics.insert(document.diagnostics.end(), problems.begin(), problems.end());
}


void
GraphPanel::UpdateJoints(Document& document) const {
   AssetId skeleton;
   if (const auto* properties = std::any_cast<AnimationGraphProperties>(&document.graph.GetProperties())) {
      skeleton = properties->Skeleton;
   }
   if (skeleton == document.jointsSkeleton) {
      return;
   }
   document.jointsSkeleton = skeleton;
   document.joints.clear();
   document.skeletonName.clear();
   document.skeletonProblem.clear();
   if (!skeleton.IsNull()) {
      const AssetInfo* asset = m_Database.FindAsset(skeleton);
      if (asset == nullptr) {
         document.skeletonProblem = std::format("The graph's skeleton {} is missing", skeleton);
      } else if (asset->type != AssetType::Skeleton) {
         document.skeletonProblem = std::format("The graph's skeleton, '{}', is a {}, not a skeleton", asset->name, GetAssetTypeName(asset->type));
      } else {
         document.skeletonName = asset->name;
         try {
            const SkeletonAsset skeletonAsset = ReadAssetFile<SkeletonAsset>(m_Database.GetCompiledDirectory(), skeleton);
            document.joints = MakeJointList(skeletonAsset.skeleton);
         } catch (const std::exception& e) {
            document.skeletonProblem = std::format("Cannot read the graph's skeleton, '{}': {}", asset->name, e.what());
         }
      }
   }
   document.editor.SetJoints(document.joints);
}


const AssetSource*
GraphPanel::FindSource(const Document& document) const {
   if (const std::optional<std::filesystem::path> relative = document.path.empty() ? std::nullopt : m_Database.GetAssetsRelativePath(document.path)) {
      const auto source = std::ranges::find(m_Database.GetSources(), *relative, &AssetSource::path);
      if (source != m_Database.GetSources().end()) {
         return &*source;
      }
   }
   return nullptr;
}


// The graph is open or saved by now, so a .meta that cannot be read only leaves it without an id.
void
GraphPanel::UpdateSourceId(Document& document) const {
   document.sourceId = {};
   try {
      document.sourceId = m_Database.ReadOrCreateSourceId(document.path);
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}


std::vector<std::string>
GraphPanel::GetUnsavedNames() const {
   std::vector<std::string> names;
   for (const std::unique_ptr<Document>& document : m_Documents) {
      if (document->HasUnsavedChanges()) {
         names.push_back(document->GetName());
      }
   }
   return names;
}


// Every document is tried, even after one fails, so that one failure does not leave the rest
// unsaved too.
bool
GraphPanel::SaveAll() {
   bool isAllSaved = true;
   for (const std::unique_ptr<Document>& document : m_Documents) {
      if (document->HasUnsavedChanges() && !Save(*document)) {
         isAllSaved = false;
      }
   }
   return isAllSaved;
}


// Only what is new is told: a change left for the user to deal with is still there the next time
// the editor regains the focus.
void
GraphPanel::CheckFiles() {
   std::map<FileChange, std::vector<std::string>> changes;
   for (const std::unique_ptr<Document>& document : m_Documents) {
      if (document->path.empty()) {
         continue;
      }
      const FileChange previous = document->file.GetChange();
      const FileChange change = CheckFile(*document);
      if (change != previous) {
         changes[change].push_back(document->GetName());
      }
      // A recovery file older than the graph's file is taken to be out of date (see Autosave::Read),
      // which this one, holding edits that are nowhere else, now would be. So it is written again,
      // now rather than when auto-save is next due. Each time, as the file may have changed again.
      if (change == FileChange::Conflict || change == FileChange::Unreadable) {
         UpdateAutosave(*document);
      }
   }
   for (const auto& [change, names] : changes) {
      ShowFileChangeToast(m_Toasts, change, "graph", names);
   }
}


FileChange
GraphPanel::CheckFile(Document& document) {
   FollowMovedFile(m_Database, document.sourceId, document.path);
   LoadedGraph loaded;
   // An edit still under way is not in the history yet.
   const bool hasUnsavedEdits = !document.history.IsSaved() || GraphEditor::IsEditing();
   const FileChange change = document.file.Check(document.path, hasUnsavedEdits, MakeParser(document.path, m_Registry, loaded));
   if (change == FileChange::Reload) {
      ReplaceGraph(document, std::move(*loaded.graph), std::move(loaded.warnings));
   }
   return change;
}


// An undo step, rather than a new history, so that nothing done before is lost: undoing it goes back
// to the graph as it was, edits and all, as unsaved changes to the new file. The document keeps its
// GraphEditor, which finds nodes by id and leaves a child graph that is gone, so what is open and
// selected stays so wherever it still exists.
void
GraphPanel::ReplaceGraph(Document& document, Graph graph, std::vector<Diagnostic> warnings) const {
   document.history.Record("Reload File", graph);
   document.history.MarkSaved();
   document.graph = std::move(graph);
   document.loadDiagnostics = std::move(warnings);
   Validate(document);
}


void
GraphPanel::AskAboutFile(Document& document) {
   if (m_FileQuestion != nullptr) {
      return;
   }
   m_FileQuestion = &document;
   m_IsFileQuestionRequested = true;
   m_SelectRequest = &document;
   // The popup is part of the panel's window, so that must be in view.
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


void
GraphPanel::DrawFileQuestion() {
   if (m_FileQuestion == nullptr) {
      return;
   }
   Document& document = *m_FileQuestion;
   const FileChangeAnswer answer = DrawFileChangePopup(m_IsFileQuestionRequested, document.GetName(), document.file);
   if (answer == FileChangeAnswer::None) {
      return;
   }
   m_FileQuestion = nullptr;
   if (answer == FileChangeAnswer::Overwrite) {
      WriteFile(document);
      return;
   }
   // If its tab was being closed it stays open, to show what was loaded, and so that loading it can
   // be undone.
   m_CloseRequest = nullptr;
   if (answer == FileChangeAnswer::Load) {
      try {
         LoadedGraph loaded;
         document.file.Load(document.path, MakeParser(document.path, m_Registry, loaded));
         ReplaceGraph(document, std::move(*loaded.graph), std::move(loaded.warnings));
      } catch (const std::exception& e) {
         m_Toasts.Show(e.what(), ToastKind::Error);
      }
   }
}


bool
GraphPanel::Save(Document& document) {
   if (document.path.empty()) {
      return SaveAs(document);
   }
   // Checked here as well as when the editor regains the focus, as the file may have changed since.
   switch (const FileChange change = CheckFile(document)) {
      case FileChange::None:
      case FileChange::Missing:
         break;
      case FileChange::Reload:
         ShowFileChangeToast(m_Toasts, change, "graph", std::array{document.GetName()});
         return true;
      case FileChange::Conflict:
      case FileChange::Unreadable:
         AskAboutFile(document);
         return false;
   }
   return WriteFile(document);
}


bool
GraphPanel::WriteFile(Document& document) {
   // Its file is being read by the compile under way (see AssetDatabase.h). Saving waits, rather
   // than racing it: compiling a graph is quick.
   if (const AssetSource* source = FindSource(document); source != nullptr && m_Database.IsCompiling(source->id)) {
      m_Toasts.Show(std::format("'{}' was not saved, as it is being compiled: save it again in a moment", document.GetName()), ToastKind::Warning);
      return false;
   }
   try {
      document.file.Write(document.path, SerializeGraph(document.graph, m_Registry, document.path.parent_path()));
      document.history.MarkSaved();
      document.autosave.Remove();
      PKZL_LOG_INFO("Saved graph '{}'", Filesystem::ToUtf8(document.path));
      // Another one if it was saved as another file, or its .meta was deleted along with the file.
      UpdateSourceId(document);
      m_OnSaved();
      return true;
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
      return false;
   }
}


// Graphs are kept in the project's Assets folder, like scenes, where the asset browser lists
// them and version control sees them.
bool
GraphPanel::SaveAs(Document& document) {
   const std::filesystem::path directory = document.path.empty() ? m_Database.GetAssetsDirectory() : document.path.parent_path();
   std::optional<std::filesystem::path> path;
   try {
      path = m_FileDialogs.Save(s_GraphFilters, directory, document.path.empty() ? std::string("Untitled") : Filesystem::ToUtf8(document.path.stem()));
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
   // While the dialog was open the editor's window received no input, so ImGui never heard
   // about keys and buttons released over it (see Editor::RunFileAction).
   ImGui::GetIO().ClearInputKeys();
   ImGui::GetIO().ClearInputMouse();
   if (!path) {
      return false;
   }
   // Not every platform's dialog adds the extension of the chosen filter.
   if (!path->has_extension()) {
      *path += GraphFileExtension;
   }
   if (!m_Database.GetAssetsRelativePath(*path)) {
      m_Toasts.Show(std::format("'{}' is not in this project. Graphs must be kept in the project's Assets folder, '{}'", Filesystem::ToUtf8(*path), Filesystem::ToUtf8(m_Database.GetAssetsDirectory())), ToastKind::Error);
      return false;
   }
   const std::filesystem::path previous = std::exchange(document.path, *path);
   // The dialog has asked about writing over a file that is already there.
   if (!WriteFile(document)) {
      document.path = previous;
      return false;
   }
   return true;
}


// Recovered as a step on top of the graph as saved, which undoing reverts, as the scene is (see
// Editor::RecoverAutosave).
void
GraphPanel::RecoverAutosave(Document& document) {
   if (document.sourceId.IsNull()) {
      return;
   }
   try {
      const bool isRecovered = document.autosave.Recover(document.sourceId, document.path, [&](const std::string& text) {
         std::vector<Diagnostic> warnings;
         const Graph recovered = DeserializeGraph(text, m_Registry, warnings, document.path.parent_path());
         document.history.Record("Recover Unsaved Changes", recovered);
         document.graph = recovered;
         Validate(document);
      });
      if (isRecovered) {
         m_Toasts.Show(std::format("Recovered unsaved changes to graph '{}'. Undo (Ctrl+Z) in its tab goes back to the graph as it was saved.", document.GetName()));
      }
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("Unsaved changes to graph '{}' could not be recovered. {} The auto-saved copy is '{}'.", document.GetName(), e.what(), Filesystem::ToUtf8(document.autosave.GetPath(document.sourceId))), ToastKind::Error);
   }
}


// Waits while a node or link is being dragged in the graph editor, as the graph is changing under
// it and is recorded only when the drag ends.
void
GraphPanel::UpdateAutosave() {
   if (GraphEditor::IsEditing()) {
      return;
   }
   for (const std::unique_ptr<Document>& document : m_Documents) {
      UpdateAutosave(*document);
   }
}


void
GraphPanel::UpdateAutosave(Document& document) {
   if (document.sourceId.IsNull()) {
      return;
   }
   try {
      document.autosave.Update(document.sourceId, document.path, document.HasUnsavedChanges(), [&] {
         return SerializeGraph(document.graph, m_Registry, document.path.parent_path());
      });
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("Graph '{}' could not be auto-saved. {}", document.GetName(), e.what()), ToastKind::Warning);
   }
}


void
GraphPanel::RemoveAutosaves() {
   for (const std::unique_ptr<Document>& document : m_Documents) {
      document->autosave.Remove();
   }
}


// Closing a tab keeps nothing unsaved: its changes were saved, or the user chose not to.
void
GraphPanel::Close(Document& document) {
   document.autosave.Remove();
   std::erase_if(m_Documents, [&document](const std::unique_ptr<Document>& candidate) {
      return candidate.get() == &document;
   });
   m_CloseRequest = nullptr;
   m_FileQuestion = nullptr;
   m_Active = nullptr;
}


void
GraphPanel::Undo(Document& document) {
   if (document.history.CanUndo() && !GraphEditor::IsEditing()) {
      document.graph = document.history.Undo();
      Validate(document);
   }
}


void
GraphPanel::Redo(Document& document) {
   if (document.history.CanRedo() && !GraphEditor::IsEditing()) {
      document.graph = document.history.Redo();
      Validate(document);
   }
}


void
GraphPanel::DrawCloseConfirmation() {
   if (!ImGui::BeginPopupModal("Close Graph", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      return;
   }
   Document* document = m_CloseRequest;
   if (document == nullptr) {
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return;
   }
   ImGui::Text("Save the changes to '%s' before closing it?", document->GetName().c_str());
   bool isClosing = false;
   if (ImGui::Button("Save")) {
      isClosing = Save(*document);
      // Not saved because of its file: that is asked about next, before closing goes on.
      if (m_FileQuestion != nullptr) {
         ImGui::CloseCurrentPopup();
      }
   }
   ImGui::SameLine();
   if (ImGui::Button("Don't Save")) {
      isClosing = true;
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel")) {
      m_CloseRequest = nullptr;
      ImGui::CloseCurrentPopup();
   }
   if (isClosing) {
      Close(*document);
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
}

}
