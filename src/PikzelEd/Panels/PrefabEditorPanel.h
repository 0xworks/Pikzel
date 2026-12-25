#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "PikzelEd/Autosave.h"
#include "PikzelEd/EditorDocument.h"
#include "PikzelEd/Panels/HierarchyPanel.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/Panels/PropertiesPanel.h"
#include "PikzelEd/Panels/ViewportPanel.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class ImGuiRenderer;
class Toasts;
struct CollisionLayers;

// Edits a prefab (.pkprefab, see Scene/Prefab.h) beside the scene, rather than in its place, so
// that the panel can be docked next to the viewport and both seen at once.
//
// The prefab is a document of its own (see EditorDocument.h), with its own world, undo history
// and selection, and the panel shows it with its own hierarchy, properties and viewport: the
// editor's panels, embedded in this one's window (see Panel::DrawContents) and given the
// prefab's context instead of the scene's. The hierarchy and properties are stacked on the left,
// with a splitter between them, and the viewport fills the rest; each splitter can be dragged.
// The viewport has its own SceneRenderer, as a renderer draws one scene a frame (see
// SceneRenderer::BeginFrame), made the first time a prefab is opened, along with the rest, so an
// editor that never opens a prefab never makes them.
//
// A prefab has no lights of its own, as a rule, so the viewport shows it in the renderer's
// default sky (see SkyLight), exposed for that sky.
//
// Shortcuts that edit (undo, redo, save and those of EntityCommands.h) are claimed for the panel's
// window while it or anything in it has the focus, which wins over the editor's global shortcuts for
// the scene (see "Documents" in Editor.h). W, E and R work in its viewport as in the scene's.
//
// Saving writes the prefab's file and reports it to onSaved, for the editor to compile it: the
// scene's instances then follow the new version (see "Prefabs" in Editor.h). Unapplied edits are
// seen here only, never in the scene, until saved. A prefab that does not have exactly one root
// is not saved, as it would not compile. While the prefab is being compiled it cannot be saved
// again, as its file is being read. The toolbar's Revert loads the file again, discarding the
// edits since it was saved.
//
// Unsaved edits are auto-saved to a recovery file (see Autosave.h) when the editor asks
// (UpdateAutosave). Opening a prefab with a recovery file newer than its file recovers it, as an
// undoable step on top of the file's contents, so undoing it goes back to the prefab as saved, and
// a toast says so. Saving, discarding the edits and reverting remove the recovery file.
//
// If the prefab's file is changed outside the editor while it is open here (see DocumentFile), it is
// loaded again, as an undo step, unless there are unsaved edits: then saving asks which to keep. If
// the file is deleted, the prefab stays open as unsaved, and saving writes it again.
//
// Opening another prefab while this one has unsaved edits asks whether to save them, discard them
// or keep editing this one. Prefabs cannot hold prefab instances yet, so prefabs cannot be added
// to one (see EditorContext::isPrefab).
class PrefabEditorPanel final : public Panel {
public:
   struct Callbacks {
      // The prefab with the given source id was saved, and should be compiled.
      std::function<void(AssetId source)> onSaved;
      // For the properties panel's Edit Script (see PropertiesPanel).
      std::function<void(const std::string& className)> onEditScript;
   };

   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight). autosave keeps recovery
   // files, and toasts show what is recovered; both must outlive the panel.
   PrefabEditorPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, const EditorServices& services, uint32_t framesInFlight, const Autosave& autosave, Toasts& toasts, Callbacks callbacks);
   ~PrefabEditorPanel() override;

   // Opens the prefab whose source id is prefab, shows the panel and gives it the focus. If
   // another prefab with unsaved edits is open, the panel asks what to do with them first. A
   // prefab already open is only shown, keeping its edits. Failing to read the prefab is shown
   // in a toast, leaving the panel as it was.
   void Open(AssetId prefab);
   // Loads the open prefab's file again, discarding unsaved edits: for when something else has
   // written it, such as applying an instance to it.
   void Reload();

   // The prefab open, or null if none is.
   AssetId GetPrefab() const;
   // Whether the open prefab has been edited since it was opened or saved, or its file is gone.
   bool IsModified() const;
   // The open prefab's file name, for asking about its unsaved edits.
   std::string GetPrefabName() const;
   // Saves the open prefab to its file and reports it to onSaved. Returns whether nothing is left
   // unsaved: not if writing it fails, or while it is being compiled, which a toast says, or if the
   // file was changed outside the editor, when the user is asked what to do first.
   bool Save();

   // Looks for changes made to the prefab's file outside the editor, for when it regains the focus.
   // Not while an edit is under way, as it may replace the prefab.
   void CheckFile();

   // Writes the open prefab's recovery file if it has unsaved edits the file does not have yet,
   // or removes the file if it has none any more. Failures are shown in a toast.
   void UpdateAutosave();
   // Removes the open prefab's recovery file, for when the editor closes normally.
   void RemoveAutosave();

   // Runs the prefab's world for a frame, previewing (see EditorDocument).
   void Update(float deltaTime);
   // Records rendering the prefab into the viewport's image, if the panel was drawn this frame.
   void Render(CommandList& commandList, uint32_t inFlightIndex) override;
   // Has the renderer and the world reload assets that were compiled again.
   void InvalidateAssets(std::span<const AssetId> ids) override;
   void SetCollisionLayers(const CollisionLayers& layers);

protected:
   void OnImGui(EditorContext& context) override;

private:
   // What the panel shows a prefab with, made the first time one is opened (see above).
   // Destroyed in reverse: the panels, then the document, whose world holds assets, then the
   // renderer.
   struct Contents {
      Contents(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, const EditorServices& services, uint32_t framesInFlight, const std::function<void(const std::string&)>& onEditScript);

      SceneRenderer renderer;
      EditorDocument document;
      ViewportPanel viewport;
      HierarchyPanel hierarchy;
      PropertiesPanel properties;
   };

   // Reads the prefab whose source id is prefab into the document. Throws std::runtime_error if it
   // cannot be read.
   void Load(AssetId prefab);
   // Recovers the open prefab from its recovery file, if it has one newer than its file.
   void RecoverAutosave();
   bool CanSave() const;
   // Checks the file for changes made outside the editor, and loads it again if there are some and
   // the prefab has no unsaved edits.
   FileChange UpdateFromFile();
   // Makes the open prefab match scene, loaded from its file, as an undo step.
   void ReplacePrefab(const Scene& scene);
   // The part of saving that writes the file, whatever is in it now.
   bool WriteFile();
   void DrawFileQuestion();
   void HandleShortcuts();
   void DrawToolbar();
   void DrawUnsavedChangesPopup();
   void DrawEmpty();
   void DrawDocument();

   GraphicsDevice& m_Device;
   const ImGuiRenderer& m_ImGuiRenderer;
   EditorServices m_Services;
   uint32_t m_FramesInFlight = 0;
   Callbacks m_Callbacks;
   AutosaveCopy m_Autosave;
   Toasts& m_Toasts;

   std::unique_ptr<Contents> m_Contents;
   // The prefab open: its source id, null for none.
   AssetId m_Prefab;
   // A prefab asked for while the open one has unsaved edits, waiting for the user to say what
   // to do with them.
   std::optional<AssetId> m_PendingOpen;
   // Whether the user is being asked about the prefab's file, and whether the popup is still to be
   // opened.
   bool m_IsAskingAboutFile = false;
   bool m_IsFileQuestionRequested = false;

   // The share of the panel's width the hierarchy and properties take, and of that column's
   // height the hierarchy takes.
   float m_SideFraction = 0.32f;
   float m_HierarchyFraction = 0.45f;
};

}
