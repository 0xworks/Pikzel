#pragma once

#include "Pikzel/Scene/Entity.h"

#include <string>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class AssetManager;
class ComponentRegistry;
class PrefabLibrary;
class Scene;
class ScriptSystem;
class UndoHistory;
struct CollisionLayers;
struct ScriptClassDescription;

// A prefab action that writes files or compiles (see Editor), which a panel asks for and the
// editor carries out between frames: making a prefab from an entity, applying an instance to its
// prefab, or opening an instance's prefab for editing.
struct PrefabRequest {
   enum class Kind {
      None,
      Create,
      Apply,
      Open,
   };
   Kind kind = Kind::None;
   // The entity to make a prefab from, or the root of the instance to apply or open.
   Entity entity;
};

// What the editor's panels share: the scene being edited (or played), the current selection, the
// registry describing the component types that can be shown and edited, the undo history
// that edits are recorded in, and the project's assets: the database, to show what an asset
// id refers to, and the asset manager, to load an asset that is dropped into the scene.
//
// Panels never talk to each other directly. The hierarchy sets the selection and the
// properties panel shows it, without either knowing the other exists, so a panel can be added,
// removed or studied on its own.
struct EditorContext {
   Scene& scene;
   const ComponentRegistry& components;
   UndoHistory& history;
   const AssetDatabase& assetDatabase;
   AssetManager& assetManager;
   // The prefabs the scene's instances were last updated from (see PrefabLibrary.h).
   PrefabLibrary& prefabs;
   // The project's collision layers (see Physics/CollisionLayers.h), for showing a layer by name.
   const CollisionLayers& collisionLayers;
   // The full names of the script classes in the project's scripts, sorted, for choosing a Script
   // component's class (see Scripting/ScriptSystem.h). Empty if they have not been built.
   const std::vector<std::string>& scriptClasses;
   // The same classes, with the fields each exposes for editing (see Scripting/ScriptFields.h).
   const std::vector<ScriptClassDescription>& scriptClassDescriptions;
   // The system running the scripts, for their live values while playing; null if .NET could not
   // be started.
   ScriptSystem* scriptSystem = nullptr;
   // Null when nothing is selected. Whoever destroys an entity clears the selection if it was
   // the one selected.
   Entity selection;
   // Whether the scene is being played rather than edited (see Editor). Panels may still edit
   // it, but what they change is thrown away when play stops.
   bool isPlaying = false;
   // Whether the scene is a prefab open in the prefab editor (see PrefabEditorPanel) rather than
   // the scene being edited. A prefab cannot hold prefab instances yet (see Scene/Prefab.h), so
   // panels do not offer to make or add them.
   bool isPrefab = false;
   // Whether the game has the mouse and keyboard (see "Play mode" in Editor.h). Panels leave keys
   // alone while it does, so that W moves the character rather than switching the gizmo.
   bool isInputCaptured = false;
   // Set by a panel, carried out and cleared by the editor.
   PrefabRequest prefabRequest;
};

// What the panels show in place of the name of an entity with no name.
inline constexpr const char* UnnamedEntityLabel = "<unnamed entity>";

// The entity's name, or UnnamedEntityLabel, for showing in the UI.
std::string GetEntityLabel(const Scene& scene, Entity entity);

}
