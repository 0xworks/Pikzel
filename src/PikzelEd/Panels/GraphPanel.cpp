#include "PikzelEd/Panels/GraphPanel.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "PikzelEd/FileDialogs.h"
#include "PikzelImGui/GraphEditor.h"
#include "PikzelImGui/GraphHistory.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace Pikzel {

struct GraphPanel::Document {
   uint32_t id = 0;
   // Empty for a graph never saved.
   std::filesystem::path path;
   Graph graph;
   GraphHistory history;
   GraphEditor editor;
   // Warnings from loading the file, shown for as long as it is open.
   std::vector<Diagnostic> loadDiagnostics;
   // Those, and validation's, from the last time the graph changed.
   std::vector<Diagnostic> diagnostics;

   Document(const uint32_t documentId, std::filesystem::path filePath, Graph documentGraph, std::vector<Diagnostic> warnings)
   : id(documentId)
   , path(std::move(filePath))
   , graph(std::move(documentGraph))
   , history(graph)
   , loadDiagnostics(std::move(warnings)) {}

   std::string GetName() const {
      return path.empty() ? std::string("Untitled") : Filesystem::ToUtf8(path.filename());
   }
};


namespace {

constexpr std::array s_GraphFilters = {FileFilter{.name = "Pikzel graph", .extensions = "pkgraph"}};

}


GraphPanel::GraphPanel(const NodeRegistry& registry, const std::span<const NewGraphKind> newKinds, const AssetDatabase& database, const FileDialogs& fileDialogs, std::function<void()> onSaved)
: Panel("Graph")
, m_Registry(registry)
, m_NewKinds(newKinds)
, m_Database(database)
, m_FileDialogs(fileDialogs)
, m_OnSaved(std::move(onSaved)) {
   // Opened by double-clicking a graph in the asset browser (see Open), or from the View menu.
   SetOpenByDefault(false);
}


GraphPanel::~GraphPanel() = default;


void GraphPanel::Open(const std::filesystem::path& path) {
   SetOpen(true);
   for (const std::unique_ptr<Document>& document : m_Documents) {
      if (!document->path.empty() && std::filesystem::equivalent(document->path, path)) {
         m_SelectRequest = document.get();
         return;
      }
   }
   try {
      std::vector<Diagnostic> warnings;
      Graph graph = LoadGraph(path, m_Registry, warnings);
      auto document = std::make_unique<Document>(m_NextDocumentId++, path, std::move(graph), std::move(warnings));
      Validate(*document);
      m_SelectRequest = document.get();
      m_Documents.push_back(std::move(document));
      PKZL_LOG_INFO("Opened graph '{}'", Filesystem::ToUtf8(path));
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
   }
}


void GraphPanel::OnImGui(EditorContext&) {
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
         ImGuiTabItemFlags flags = document->history.IsSaved() ? ImGuiTabItemFlags_None : ImGuiTabItemFlags_UnsavedDocument;
         if (m_SelectRequest == document.get()) {
            flags |= ImGuiTabItemFlags_SetSelected;
         }
         const std::string label = std::format("{}###Document{}", document->GetName(), document->id);
         if (ImGui::BeginTabItem(label.c_str(), &isOpen, flags)) {
            m_Active = document.get();
            DrawDocument(*document);
            ImGui::EndTabItem();
         }
         if (!isOpen) {
            m_CloseRequest = document.get();
         }
      }
      ImGui::EndTabBar();
   }
   m_SelectRequest = nullptr;

   // A document with nothing unsaved closes at once; otherwise the user is asked.
   if (m_CloseRequest != nullptr && m_CloseRequest->history.IsSaved()) {
      std::erase_if(m_Documents, [this](const std::unique_ptr<Document>& document) {
         return document.get() == m_CloseRequest;
      });
      m_CloseRequest = nullptr;
      m_Active = nullptr;
   } else if (m_CloseRequest != nullptr && !ImGui::IsPopupOpen("Close Graph")) {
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


void GraphPanel::DrawToolbar() {
   if (ImGui::Button("New")) {
      ImGui::OpenPopup("NewGraph");
   }
   if (ImGui::BeginPopup("NewGraph")) {
      for (const NewGraphKind& kind : m_NewKinds) {
         if (ImGui::MenuItem(kind.label)) {
            auto document = std::make_unique<Document>(m_NextDocumentId++, std::filesystem::path(), Graph(std::string(kind.kind)), std::vector<Diagnostic>{});
            Validate(*document);
            m_SelectRequest = document.get();
            m_Documents.push_back(std::move(document));
         }
      }
      ImGui::EndPopup();
   }

   const ScopedDisabled disabled(m_Active == nullptr);
   ImGui::SameLine();
   if (ImGui::Button("Save") && m_Active != nullptr) {
      Save(*m_Active);
   }
   ImGui::SetItemTooltip("Ctrl+S");
   ImGui::SameLine();
   if (ImGui::Button("Save As...") && m_Active != nullptr) {
      SaveAs(*m_Active);
   }
   ImGui::SameLine();
   {
      const ScopedDisabled noUndo(m_Active == nullptr || !m_Active->history.CanUndo());
      if (ImGui::Button("Undo") && m_Active != nullptr) {
         Undo(*m_Active);
      }
      if (m_Active != nullptr && m_Active->history.CanUndo()) {
         ImGui::SetItemTooltip("Undo %s (Ctrl+Z)", std::string(m_Active->history.GetUndoDescription()).c_str());
      }
   }
   ImGui::SameLine();
   {
      const ScopedDisabled noRedo(m_Active == nullptr || !m_Active->history.CanRedo());
      if (ImGui::Button("Redo") && m_Active != nullptr) {
         Redo(*m_Active);
      }
      if (m_Active != nullptr && m_Active->history.CanRedo()) {
         ImGui::SetItemTooltip("Redo %s (Ctrl+Y)", std::string(m_Active->history.GetRedoDescription()).c_str());
      }
   }
}


// On the left, the graph's inputs, then the selection's properties and the graph's problems
// below them; the graph on the right.
void GraphPanel::DrawDocument(Document& document) {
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
         result |= document.editor.Draw("Editor", document.graph, m_Registry, document.diagnostics);
      }
      ImGui::EndChild();

      ImGui::TableSetColumnIndex(0);
      if (ImGui::BeginChild("Details")) {
         result |= document.editor.DrawInputs(document.graph, m_Registry);
         ImGui::Spacing();
         result |= document.editor.DrawProperties(document.graph, m_Registry, &m_Database);
         if (!document.diagnostics.empty()) {
            ImGui::SeparatorText("Problems");
            for (const Diagnostic& diagnostic : document.diagnostics) {
               const ScopedColor color(ImGuiCol_Text, diagnostic.severity == DiagnosticSeverity::Error ? Theme::Error : Theme::Warning);
               ImGui::TextWrapped("%s", FormatDiagnostic(diagnostic).c_str());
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


// An animation graph is checked by compiling it, which validates it and then finds what only
// its compiler knows to be wrong (a node with no clip, nodes that do nothing), so that the
// problems shown are the ones compiling the saved file would report.
void GraphPanel::Validate(Document& document) const {
   document.diagnostics = document.loadDiagnostics;
   if (document.graph.GetKind() == AnimationGraphKind) {
      CompileAnimationGraph(document.graph, m_Registry, document.diagnostics);
      return;
   }
   const std::vector<Diagnostic> problems = ValidateGraph(document.graph, m_Registry);
   document.diagnostics.insert(document.diagnostics.end(), problems.begin(), problems.end());
}


bool GraphPanel::Save(Document& document) {
   if (document.path.empty()) {
      return SaveAs(document);
   }
   try {
      SaveGraph(document.graph, m_Registry, document.path);
      document.history.MarkSaved();
      PKZL_LOG_INFO("Saved graph '{}'", Filesystem::ToUtf8(document.path));
      m_OnSaved();
      return true;
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
      return false;
   }
}


// Graphs are kept in the project's Assets folder, like scenes, where the asset browser lists
// them and version control sees them.
bool GraphPanel::SaveAs(Document& document) {
   const std::filesystem::path directory = document.path.empty() ? m_Database.GetAssetsDirectory() : document.path.parent_path();
   std::optional<std::filesystem::path> path;
   try {
      path = m_FileDialogs.Save(s_GraphFilters, directory, document.path.empty() ? std::string("Untitled") : Filesystem::ToUtf8(document.path.stem()));
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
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
      PKZL_LOG_ERROR("'{}' is not in this project. Graphs must be kept in the project's Assets folder, '{}'", Filesystem::ToUtf8(*path), Filesystem::ToUtf8(m_Database.GetAssetsDirectory()));
      return false;
   }
   const std::filesystem::path previous = std::exchange(document.path, *path);
   if (!Save(document)) {
      document.path = previous;
      return false;
   }
   return true;
}


void GraphPanel::Undo(Document& document) {
   if (document.history.CanUndo() && !GraphEditor::IsEditing()) {
      document.graph = document.history.Undo();
      Validate(document);
   }
}


void GraphPanel::Redo(Document& document) {
   if (document.history.CanRedo() && !GraphEditor::IsEditing()) {
      document.graph = document.history.Redo();
      Validate(document);
   }
}


void GraphPanel::DrawCloseConfirmation() {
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
      std::erase_if(m_Documents, [document](const std::unique_ptr<Document>& candidate) {
         return candidate.get() == document;
      });
      m_CloseRequest = nullptr;
      m_Active = nullptr;
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
}

}
