#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Scene/World.h"
#include "PikzelEd/DocumentFile.h"
#include "PikzelEd/Panels/Panel.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "PikzelEd/UndoHistory.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class AssetManager;
class ComponentRegistry;
class JobPool;
struct CollisionLayers;
struct EntityClipboard;
struct ScriptClassDescription;

// What every document's context shares, because it belongs to the editor or the project rather
// than to one scene. Everything here must outlive the documents made with it.
struct EditorServices {
   AssetManager& assetManager;
   JobPool& frameJobs;
   const ComponentRegistry& components;
   EntityClipboard& clipboard;
   const AssetDatabase& assetDatabase;
   const CollisionLayers& collisionLayers;
   const std::vector<std::string>& scriptClasses;
   const std::vector<ScriptClassDescription>& scriptClassDescriptions;
};

// One scene the editor edits, with everything that belongs to editing it rather than to the
// editor: the World that runs it, its undo history, the prefabs its instances follow, the
// selection (in its context), and the file it is saved to.
//
// The editor has two at a time. The scene document is always open, and is what plays. The prefab
// editor (see PrefabEditorPanel) has a second while a prefab is open, so a prefab can be edited
// beside the scene rather than in its place. Each has a context of its own (see EditorContext), so
// the same panels (hierarchy, properties, viewport) edit either one without knowing which: they
// are given the document's context, and its scene, history and selection come with it.
//
// Each document has a World of its own, rather than the prefab borrowing the scene's, because a
// World runs exactly one scene: its animation, cameras, jiggle and physics all hold state for the
// scene they were given. A prefab's world only ever previews (see "Simulating and previewing" in
// Scene/World.h), so clips play on a prefab's characters while it is edited, and nothing else
// moves.
struct EditorDocument {
   // inputActions are the project's, for the world (see World).
   EditorDocument(const EditorServices& services, std::vector<InputAction> inputActions);

   EditorDocument(const EditorDocument&) = delete;
   EditorDocument& operator=(const EditorDocument&) = delete;

   // The file's name, or "Untitled" for a document never saved.
   std::string GetName() const;

   // Makes scene the document's contents, saved at path (empty for none): the file and source id
   // are forgotten, and the selection and undo history cleared, as entity handles and Ids from the
   // old contents mean nothing in the new. The world loads and poses the new scene (see
   // World::SetScene). Whoever renders the document loads its assets.
   void Replace(Scene scene, std::filesystem::path path);

   // Makes the scene match contents as one undoable step, with description for the Edit menu: for
   // recovering a document's unsaved changes from its auto-saved copy, and reverting it to its
   // file, either of which then can be undone. Keeps the file, source id and the history before
   // the step. Whoever renders the document loads any assets the new contents use.
   void ReplaceContents(const Scene& contents, std::string description);

   // Looks for changes made to the document's file outside the editor (see DocumentFile). After
   // FileChange::Reload, loaded is the scene in the file, for the caller to replace the contents with.
   FileChange CheckFile(bool hasUnsavedEdits, std::optional<Scene>& loaded);

   // Undo or redo the latest step, and select the entities it changed. Ignored in the middle of an
   // edit, such as a drag, that has not been recorded yet (see IsEditUnderWay).
   void Undo();
   void Redo();

   World world;
   UndoHistory history;
   PrefabLibrary prefabs;
   // Refers to world's scene, history and prefabs, which is why they come first.
   EditorContext context;
   // The file the document was opened from or last saved to. Empty for one never saved.
   std::filesystem::path path;
   // What has become of that file since.
   DocumentFile file;
   // That file's id as a source (see AssetDatabase::ReadOrCreateSourceId). Null for a document
   // never saved.
   AssetId sourceId;
};

// Loads the scene file at path through file, which then knows what it held. Throws
// std::runtime_error naming the file, leaving file as it was, if it cannot be read.
Scene LoadSceneFile(DocumentFile& file, const std::filesystem::path& path, const ComponentRegistry& components);

// Whether a widget is held, or a gizmo dragged: an edit that will be recorded for undo when it
// ends. Undoing in the middle of one would restore an earlier state underneath it, so undo,
// redo and the entity commands (see EntityCommands.h) wait for it.
bool IsEditUnderWay();

}
