#include "PikzelEd/EditorDocument.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/TransformGizmo.h"

#include <imgui.h>

#include <utility>

namespace Pikzel {

EditorDocument::EditorDocument(const EditorServices& services, std::vector<InputAction> inputActions)
: world(services.assetManager, services.frameJobs, std::move(inputActions))
, prefabs(services.assetManager, services.components)
, context{.scene = world.GetScene(), .components = services.components, .history = history, .assetDatabase = services.assetDatabase, .assetManager = services.assetManager, .prefabs = prefabs, .clipboard = services.clipboard, .collisionLayers = services.collisionLayers, .scriptClasses = services.scriptClasses, .scriptClassDescriptions = services.scriptClassDescriptions} {
   // Documents are edited, and only the scene document plays (see "Play mode" in Editor.h).
   world.SetSimulating(false);
}


std::string
EditorDocument::GetName() const {
   return path.empty() ? std::string("Untitled") : Filesystem::ToUtf8(path.filename());
}


// The context refers to the world's scene, which stays the same object: only its contents are
// replaced.
void
EditorDocument::Replace(Scene scene, std::filesystem::path newPath) {
   world.SetScene(std::move(scene));
   path = std::move(newPath);
   file = {};
   sourceId = {};
   context.selection.Clear();
   history.Clear();
}


// The scene is changed in place (see RestoreScene), as stopping play does, so entities in both keep
// their handles, and the selection with them. The step's before is the whole scene as it was, so
// undoing it puts everything back, whatever contents changed.
void
EditorDocument::ReplaceContents(const Scene& contents, std::string description) {
   Scene& scene = world.GetScene();
   std::vector<EntitySnapshot> before = CaptureScene(scene, context.components);
   std::vector<EntitySnapshot> after = CaptureScene(contents, context.components);
   RestoreScene(scene, context.components, after);
   scene.UpdateWorldTransforms();
   RecordEntitiesEdit(context, std::move(description), std::move(before), std::move(after));
   context.selection.RemoveInvalid(scene);
}


FileChange
EditorDocument::CheckFile(const bool hasUnsavedEdits, std::optional<Scene>& loaded) {
   return file.Check(path, hasUnsavedEdits, [&](const std::string& text) {
      loaded = DeserializeScene(text, context.components, path.parent_path());
   });
}


void
EditorDocument::Undo() {
   if (history.CanUndo() && !IsEditUnderWay()) {
      context.selection.Set(history.Undo(world.GetScene(), context.components));
   }
}


void
EditorDocument::Redo() {
   if (history.CanRedo() && !IsEditUnderWay()) {
      context.selection.Set(history.Redo(world.GetScene(), context.components));
   }
}


Scene
LoadSceneFile(DocumentFile& file, const std::filesystem::path& path, const ComponentRegistry& components) {
   Scene scene;
   file.Load(path, [&](const std::string& text) {
      scene = DeserializeScene(text, components, path.parent_path());
   });
   return scene;
}


bool
IsEditUnderWay() {
   return ImGui::IsAnyItemActive() || TransformGizmo::IsAnyUsing();
}

}
