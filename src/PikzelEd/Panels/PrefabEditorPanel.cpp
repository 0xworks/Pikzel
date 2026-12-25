#include "PikzelEd/Panels/PrefabEditorPanel.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/EntityCommandControls.h"
#include "PikzelEd/FileChangeControls.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelEd/Toasts.h"
#include "PikzelEd/ViewportDebugLines.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr const char* s_UnsavedChangesPopup = "Unsaved Prefab Changes";


// A bar between two regions that can be dragged to move the boundary, as a fraction of total, the
// length of the region the two share. Vertical bars sit between regions side by side, and move
// left and right. Neither region is let shrink below minimum.
void
DrawSplitter(const char* id, const bool isVertical, const float total, const float minimum, float& fraction) {
   const float thickness = 6_lp;
   const ImVec2 size = isVertical ? ImVec2(thickness, ImGui::GetContentRegionAvail().y) : ImVec2(ImGui::GetContentRegionAvail().x, thickness);
   ImGui::InvisibleButton(id, size);
   const bool isActive = ImGui::IsItemActive();
   if (ImGui::IsItemHovered() || isActive) {
      ImGui::SetMouseCursor(isVertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
   }
   if (isActive && total > 0.0f) {
      const ImVec2 delta = ImGui::GetIO().MouseDelta;
      const float lowest = std::min(0.5f, minimum / total);
      fraction = std::clamp(fraction + (isVertical ? delta.x : delta.y) / total, lowest, 1.0f - lowest);
   }
   const ImVec2 min = ImGui::GetItemRectMin();
   const ImVec2 max = ImGui::GetItemRectMax();
   const ImVec2 centre(0.5f * (min.x + max.x), 0.5f * (min.y + max.y));
   const ImU32 color = ImGui::GetColorU32(isActive || ImGui::IsItemHovered() ? ImGuiCol_SeparatorActive : ImGuiCol_Separator);
   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   if (isVertical) {
      drawList.AddLine(ImVec2(centre.x, min.y), ImVec2(centre.x, max.y), color);
   } else {
      drawList.AddLine(ImVec2(min.x, centre.y), ImVec2(max.x, centre.y), color);
   }
}

}


PrefabEditorPanel::Contents::Contents(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, const EditorServices& services, const uint32_t framesInFlight, const std::function<void(const std::string&)>& onEditScript)
: renderer(device, assets, {.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = framesInFlight})
// The prefab's world only previews, so it has no use for the game's input actions.
, document(services, {})
, viewport(device, imGuiRenderer, renderer, document.world.GetCameras(), document.world.GetJiggle(), framesInFlight)
, properties(document.world.GetAnimation(), onEditScript) {
   document.context.isPrefab = true;
   document.world.GetPhysics().SetCollisionLayers(services.collisionLayers);
   // Exposed for the renderer's default sky (see the panel's description).
   viewport.SetExposure({.ev100 = ComputeMeteredEv100(SkyLight{}.Intensity)});
}


PrefabEditorPanel::PrefabEditorPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, const EditorServices& services, const uint32_t framesInFlight, const Autosave& autosave, Toasts& toasts, Callbacks callbacks)
: Panel("Prefab Editor", PKZL_ICON_PACKAGE)
, m_Device(device)
, m_ImGuiRenderer(imGuiRenderer)
, m_Services(services)
, m_FramesInFlight(framesInFlight)
, m_Callbacks(std::move(callbacks))
, m_Autosave(autosave, PrefabFileExtension)
, m_Toasts(toasts) {
   // Closed until there is a prefab to show.
   SetOpenByDefault(false);
}


PrefabEditorPanel::~PrefabEditorPanel() = default;


void
PrefabEditorPanel::Open(const AssetId prefab) {
   if (prefab != m_Prefab && IsModified()) {
      m_PendingOpen = prefab;
   } else if (prefab != m_Prefab) {
      try {
         Load(prefab);
      } catch (const std::exception& e) {
         m_Toasts.Show(e.what(), ToastKind::Error);
         return;
      }
   }
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


void
PrefabEditorPanel::Reload() {
   if (m_Prefab.IsNull()) {
      return;
   }
   try {
      Load(m_Prefab);
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}


AssetId
PrefabEditorPanel::GetPrefab() const {
   return m_Prefab;
}


bool
PrefabEditorPanel::IsModified() const {
   return m_Contents && !m_Prefab.IsNull() && (!m_Contents->document.history.IsSaved() || m_Contents->document.file.GetChange() == FileChange::Missing);
}


std::string
PrefabEditorPanel::GetPrefabName() const {
   return m_Contents ? m_Contents->document.GetName() : std::string();
}


// The file is read from the project's sources by id, so a prefab renamed or moved in the asset
// browser is still found, and saved where it now is.
void
PrefabEditorPanel::Load(const AssetId prefab) {
   const AssetSource* source = m_Services.assetDatabase.FindSource(prefab);
   if (source == nullptr) {
      throw std::runtime_error(std::format("Cannot open prefab {}: it is not in the project", prefab));
   }
   const std::filesystem::path path = m_Services.assetDatabase.GetAssetsDirectory() / source->path;
   DocumentFile file;
   Scene scene = LoadSceneFile(file, path, m_Services.components);
   // The open prefab's edits have been saved or discarded by now (see Open), or it is being
   // reverted.
   m_Autosave.Remove();
   if (!m_Contents) {
      m_Contents = std::make_unique<Contents>(m_Device, m_ImGuiRenderer, m_Services.assetManager, m_Services, m_FramesInFlight, m_Callbacks.onEditScript);
   }
   Contents& contents = *m_Contents;
   contents.renderer.ReleaseAssets();
   contents.document.Replace(std::move(scene), path);
   contents.document.file = std::move(file);
   contents.document.sourceId = prefab;
   contents.renderer.LoadAssets(contents.document.world.GetScene());
   if (const std::optional<BoundingBox> bounds = contents.renderer.ComputeBounds(contents.document.world.GetScene())) {
      contents.viewport.FrameBounds(*bounds);
   }
   m_Prefab = prefab;
   m_PendingOpen.reset();
   m_IsAskingAboutFile = false;
   PKZL_LOG_INFO("Opened prefab '{}'", Filesystem::ToUtf8(source->path.generic_u8string()));
   RecoverAutosave();
}


// As the scene is (see Editor::RecoverAutosave): a step on top of the prefab as saved, which
// undoing reverts.
void
PrefabEditorPanel::RecoverAutosave() {
   EditorDocument& document = m_Contents->document;
   const std::string name = document.GetName();
   try {
      std::optional<std::string> text = m_Autosave.Read(m_Prefab, document.path);
      if (!text) {
         return;
      }
      const Scene recovered = DeserializeScene(*text, m_Services.components, document.path.parent_path());
      document.ReplaceContents(recovered, "Recover Unsaved Changes");
      m_Contents->renderer.LoadAssets(document.world.GetScene());
      m_Autosave.Adopt(m_Prefab, std::move(*text));
      m_Toasts.Show(std::format("Recovered unsaved changes to prefab '{}'. Undo (Ctrl+Z) in the prefab editor goes back to the prefab as it was saved.", name));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("Unsaved changes to prefab '{}' could not be recovered. {} The auto-saved copy is '{}'.", name, e.what(), Filesystem::ToUtf8(m_Autosave.GetPath(m_Prefab))), ToastKind::Error);
   }
}


void
PrefabEditorPanel::UpdateAutosave() {
   if (!IsModified()) {
      m_Autosave.Remove();
      return;
   }
   const EditorDocument& document = m_Contents->document;
   try {
      m_Autosave.Write(m_Prefab, SerializeScene(document.world.GetScene(), m_Services.components, document.path.parent_path()));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("Prefab '{}' could not be auto-saved. {}", document.GetName(), e.what()), ToastKind::Warning);
   }
}


void
PrefabEditorPanel::RemoveAutosave() {
   m_Autosave.Remove();
}


bool
PrefabEditorPanel::CanSave() const {
   return m_Contents && !m_Prefab.IsNull() && !m_Services.assetDatabase.IsCompiling(m_Prefab);
}


bool
PrefabEditorPanel::Save() {
   if (!CanSave()) {
      if (m_Contents && !m_Prefab.IsNull()) {
         m_Toasts.Show(std::format("'{}' was not saved, as it is being compiled: save it again in a moment", GetPrefabName()), ToastKind::Warning);
      }
      return false;
   }
   // Checked here as well as when the editor regains the focus, as the file may have changed since.
   switch (const FileChange change = UpdateFromFile()) {
      case FileChange::None:
      case FileChange::Missing:
         break;
      case FileChange::Reload: {
         const std::string name = GetPrefabName();
         ShowFileChangeToast(m_Toasts, change, "prefab", {&name, 1});
         return true;
      }
      case FileChange::Conflict:
      case FileChange::Unreadable:
         m_IsAskingAboutFile = true;
         m_IsFileQuestionRequested = true;
         // The popup is part of the panel's window, so that must be in view.
         SetOpen(true);
         ImGui::SetWindowFocus(GetTitle().c_str());
         return false;
   }
   return WriteFile();
}


bool
PrefabEditorPanel::WriteFile() {
   EditorDocument& document = m_Contents->document;
   try {
      // A prefab is a scene with one root: one with more or fewer would fail to compile.
      GetPrefabRoot(document.world.GetScene());
      document.file.Write(document.path, SerializeScene(document.world.GetScene(), m_Services.components, document.path.parent_path()));
      PKZL_LOG_INFO("Saved prefab '{}'", Filesystem::ToUtf8(document.path));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The prefab was not saved: {}", e.what()), ToastKind::Error);
      return false;
   }
   document.history.MarkSaved();
   m_Autosave.Remove();
   try {
      // The same id as before, unless the file was deleted along with its .meta.
      m_Prefab = m_Services.assetDatabase.ReadOrCreateSourceId(document.path);
      document.sourceId = m_Prefab;
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
   if (m_Callbacks.onSaved) {
      m_Callbacks.onSaved(m_Prefab);
   }
   return true;
}


// Only what is new is told, as in GraphPanel::CheckFiles.
void
PrefabEditorPanel::CheckFile() {
   if (!m_Contents || m_Prefab.IsNull()) {
      return;
   }
   const EditorDocument& document = m_Contents->document;
   const FileChange previous = document.file.GetChange();
   const FileChange change = UpdateFromFile();
   if (change == previous) {
      return;
   }
   const std::string name = GetPrefabName();
   ShowFileChangeToast(m_Toasts, change, "prefab", {&name, 1});
   // Now older than the file, the recovery file would be ignored, so it is written again (see
   // GraphPanel::CheckFiles).
   if (!document.history.IsSaved() && (change == FileChange::Conflict || change == FileChange::Unreadable)) {
      m_Autosave.Remove();
      UpdateAutosave();
   }
}


FileChange
PrefabEditorPanel::UpdateFromFile() {
   EditorDocument& document = m_Contents->document;
   // The source is found by id, so a file renamed or moved with its .meta is followed.
   if (const AssetSource* source = m_Services.assetDatabase.FindSource(m_Prefab)) {
      document.path = m_Services.assetDatabase.GetAssetsDirectory() / source->path;
   }
   std::optional<Scene> loaded;
   // An edit still under way is not in the history yet.
   const FileChange change = document.CheckFile(!document.history.IsSaved() || IsEditUnderWay(), loaded);
   if (change == FileChange::Reload) {
      ReplacePrefab(*loaded);
   }
   return change;
}


// Undone, it goes back to the prefab as it was, as unsaved edits (see GraphPanel::ReplaceGraph).
void
PrefabEditorPanel::ReplacePrefab(const Scene& scene) {
   EditorDocument& document = m_Contents->document;
   document.ReplaceContents(scene, "Reload File");
   document.history.MarkSaved();
   m_Autosave.Remove();
   m_Contents->renderer.LoadAssets(document.world.GetScene());
}


void
PrefabEditorPanel::DrawFileQuestion() {
   if (!m_IsAskingAboutFile) {
      return;
   }
   EditorDocument& document = m_Contents->document;
   const FileChangeAnswer answer = DrawFileChangePopup(m_IsFileQuestionRequested, document.GetName(), document.file);
   if (answer == FileChangeAnswer::None) {
      return;
   }
   m_IsAskingAboutFile = false;
   if (answer == FileChangeAnswer::Overwrite) {
      WriteFile();
   } else if (answer == FileChangeAnswer::Load) {
      try {
         ReplacePrefab(LoadSceneFile(document.file, document.path, m_Services.components));
      } catch (const std::exception& e) {
         m_Toasts.Show(e.what(), ToastKind::Error);
      }
   }
}


void
PrefabEditorPanel::Update(const float deltaTime) {
   if (m_Contents && !m_Prefab.IsNull()) {
      m_Contents->document.world.Update({}, deltaTime);
   }
}


void
PrefabEditorPanel::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   if (!m_Contents) {
      return;
   }
   std::vector<DebugLine> debugLines;
   AddViewportDebugLines(m_Contents->viewport, m_Contents->document.world, nullptr, debugLines);
   m_Contents->viewport.RenderScene(m_Contents->document.world.GetScene(), debugLines, commandList, inFlightIndex);
}


void
PrefabEditorPanel::InvalidateAssets(const std::span<const AssetId> ids) {
   if (m_Contents) {
      m_Contents->renderer.InvalidateAssets(ids);
      m_Contents->document.world.InvalidateAssets(ids);
   }
}


void
PrefabEditorPanel::SetCollisionLayers(const CollisionLayers& layers) {
   if (m_Contents) {
      m_Contents->document.world.GetPhysics().SetCollisionLayers(layers);
   }
}


// The context given is the scene's, which the panel leaves alone: everything in it edits the
// prefab's document, through that document's own context.
void
PrefabEditorPanel::OnImGui(EditorContext&) {
   DrawUnsavedChangesPopup();
   DrawFileQuestion();
   if (!m_Contents || m_Prefab.IsNull()) {
      DrawEmpty();
      return;
   }
   HandleShortcuts();
   DrawToolbar();
   DrawFileChangeNotice(m_Contents->document.file);
   DrawDocument();
   // The panels may ask for prefab actions, which make no sense inside a prefab (they hide them
   // here anyway: see EditorContext::isPrefab).
   m_Contents->document.context.prefabRequest = {};
}


// Called in the panel's window, outside its child windows. Shortcuts default to the focused
// route, which includes a window's children: the panel gets these while anything in it has the
// focus, before the editor's global shortcuts, which then act on the scene.
void
PrefabEditorPanel::HandleShortcuts() {
   EditorDocument& document = m_Contents->document;
   EditorContext& context = document.context;
   switch (ReadHistoryShortcuts()) {
      case HistoryAction::Undo:
         document.Undo();
         break;
      case HistoryAction::Redo:
         document.Redo();
         break;
      case HistoryAction::None:
         break;
   }
   if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S)) {
      Save();
   }
   const EntityCommand menuCommand = std::exchange(context.entityCommand, EntityCommand::None);
   const EntityCommand shortcutCommand = ReadEntityShortcuts();
   if (const EntityCommand command = shortcutCommand != EntityCommand::None ? shortcutCommand : menuCommand; !IsEditUnderWay()) {
      if (std::string message = RunEntityCommand(context, command); !message.empty()) {
         m_Toasts.Show(std::move(message), ToastKind::Warning);
      }
   }
}


void
PrefabEditorPanel::DrawToolbar() {
   EditorDocument& document = m_Contents->document;
   switch (DrawHistoryButtons(document.history.CanUndo(), document.history.GetUndoDescription(), document.history.CanRedo(), document.history.GetRedoDescription())) {
      case HistoryAction::Undo:
         document.Undo();
         break;
      case HistoryAction::Redo:
         document.Redo();
         break;
      case HistoryAction::None:
         break;
   }

   ImGui::SameLine();
   const bool isModified = IsModified();
   const bool isBeingCompiled = m_Services.assetDatabase.IsCompiling(m_Prefab);
   {
      const ScopedDisabled disabled(!isModified || isBeingCompiled);
      if (ImGui::Button(PKZL_ICON_FLOPPY_DISK " Save")) {
         Save();
      }
   }
   ImGui::SetItemTooltip("%s", isBeingCompiled ? "The prefab is being compiled. It can be saved once that is done." : "Save the prefab to its file, and compile it: the scene's instances follow it, keeping their own changes (Ctrl+S)");
   ImGui::SameLine();
   {
      const ScopedDisabled disabled(!isModified);
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         Reload();
      }
   }
   ImGui::SetItemTooltip("Load the prefab's file again, discarding the edits made since it was saved");

   ImGui::SameLine();
   ImGui::TextUnformatted(document.GetName().c_str());
   if (isModified) {
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not saved");
   }
}


// Hierarchy over properties on the left, the viewport on the right. Each is a child window, which
// is what the embedded panels expect to draw into: their own scrolling, hover and focus.
void
PrefabEditorPanel::DrawDocument() {
   Contents& contents = *m_Contents;
   EditorContext& context = contents.document.context;
   const ImVec2 available = ImGui::GetContentRegionAvail();
   const float minimum = 80_lp;
   const float splitterThickness = 6_lp;
   const float sideWidth = std::max(1.0f, std::floor((available.x - splitterThickness) * m_SideFraction));

   if (ImGui::BeginChild("Side", ImVec2(sideWidth, available.y))) {
      const float hierarchyHeight = std::max(1.0f, std::floor((available.y - splitterThickness) * m_HierarchyFraction));
      if (ImGui::BeginChild("Hierarchy", ImVec2(0.0f, hierarchyHeight), ImGuiChildFlags_Borders)) {
         contents.hierarchy.DrawContents(context);
      }
      ImGui::EndChild();
      DrawSplitter("##HierarchySplitter", false, available.y - splitterThickness, minimum, m_HierarchyFraction);
      if (ImGui::BeginChild("Properties", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
         contents.properties.DrawContents(context);
      }
      ImGui::EndChild();
   }
   ImGui::EndChild();

   ImGui::SameLine(0.0f, 0.0f);
   DrawSplitter("##SideSplitter", true, available.x - splitterThickness, minimum, m_SideFraction);
   ImGui::SameLine(0.0f, 0.0f);

   // Edge to edge, and without scrolling, as the scene's viewport window is: the wheel zooms.
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
   if (ImGui::BeginChild("Viewport", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
      contents.viewport.DrawContents(context);
   }
   ImGui::EndChild();
}


void
PrefabEditorPanel::DrawEmpty() {
   const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
   ImGui::TextWrapped("No prefab is open. Open one from an instance's menu in the hierarchy, its prefab bar in the properties, or the asset browser.");
}


// Asked when a prefab is opened while the open one has unsaved edits (see Open).
void
PrefabEditorPanel::DrawUnsavedChangesPopup() {
   if (m_PendingOpen && !ImGui::IsPopupOpen(s_UnsavedChangesPopup)) {
      ImGui::OpenPopup(s_UnsavedChangesPopup);
   }
   if (!ImGui::BeginPopupModal(s_UnsavedChangesPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      return;
   }
   const std::string name = m_Contents ? m_Contents->document.GetName() : std::string();
   ImGui::TextUnformatted(std::format("'{}' has changes that have not been saved.", name).c_str());
   ImGui::Spacing();
   const auto openPending = [this] {
      const std::optional<AssetId> pending = std::exchange(m_PendingOpen, std::nullopt);
      if (pending) {
         try {
            Load(*pending);
         } catch (const std::exception& e) {
            m_Toasts.Show(e.what(), ToastKind::Error);
         }
      }
   };
   {
      const ScopedDisabled disabled(!CanSave());
      if (ImGui::Button("Save")) {
         if (Save()) {
            openPending();
         } else {
            m_PendingOpen.reset();
         }
         ImGui::CloseCurrentPopup();
      }
   }
   ImGui::SameLine();
   if (ImGui::Button("Discard")) {
      openPending();
      ImGui::CloseCurrentPopup();
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      m_PendingOpen.reset();
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
}

}
