#include "PikzelEd/EditorDocument.h"
#include "Pikzel/Core/Filesystem.h"
#include "PikzelEd/TransformGizmo.h"

#include <imgui.h>

#include <utility>

namespace Pikzel {

EditorDocument::EditorDocument(const EditorServices& services, std::vector<InputAction> inputActions)
: world(services.assetManager, services.frameJobs, std::move(inputActions))
, prefabs(services.assetManager, services.components)
, context{.scene = world.GetScene(), .components = services.components, .history = history, .assetDatabase = services.assetDatabase, .assetManager = services.assetManager, .prefabs = prefabs, .collisionLayers = services.collisionLayers, .scriptClasses = services.scriptClasses, .scriptClassDescriptions = services.scriptClassDescriptions} {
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
   sourceId = {};
   context.selection = {};
   history.Clear();
}


void
EditorDocument::Undo() {
   if (history.CanUndo() && !IsEditUnderWay()) {
      context.selection = history.Undo(world.GetScene(), context.components);
   }
}


void
EditorDocument::Redo() {
   if (history.CanRedo() && !IsEditUnderWay()) {
      context.selection = history.Redo(world.GetScene(), context.components);
   }
}


bool
IsEditUnderWay() {
   return ImGui::IsAnyItemActive() || TransformGizmo::IsAnyUsing();
}

}
