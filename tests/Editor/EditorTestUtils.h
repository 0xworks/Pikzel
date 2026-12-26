#pragma once

#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/EditorContext.h"
#include "PikzelEd/EntityClipboard.h"
#include "PikzelEd/UndoHistory.h"
#include "TemporaryDirectory.h"

#include <filesystem>
#include <string>
#include <vector>

// Everything an EditorContext refers to, for testing edits to a scene as the editor's panels make
// them: an empty scene with its undo history, in a project with no assets. Tests give assets and
// prefabs the assets they need directly.
struct EditorFixture {
   TemporaryDirectory directory{"Editor"};
   Pikzel::ComponentRegistry components = MakeComponents();
   Pikzel::JobPool jobs{{.name = "Editor test worker", .threadCount = 1}};
   // Loads from where the project's compiled assets go (AssetDatabase::GetCompiledDirectory).
   Pikzel::AssetManager assets{{.directory = directory.GetPath() / "Library" / "Assets"}, jobs};
   Pikzel::AssetDatabase database{MakeProject(directory)};
   Pikzel::PrefabLibrary prefabs{assets, components};
   Pikzel::EntityClipboard clipboard;
   Pikzel::CollisionLayers collisionLayers;
   std::vector<std::string> scriptClasses;
   std::vector<Pikzel::ScriptClassDescription> scriptClassDescriptions;
   Pikzel::Scene scene{1};
   Pikzel::UndoHistory history;
   Pikzel::EditorContext context{.scene = scene, .components = components, .history = history, .assetDatabase = database, .assetManager = assets, .prefabs = prefabs, .clipboard = clipboard, .collisionLayers = collisionLayers, .scriptClasses = scriptClasses, .scriptClassDescriptions = scriptClassDescriptions};

   // The scene's contents as text: every entity with its Id, parent, place among its siblings and
   // saved components. Equal text means equal scenes, as far as a saved file could tell.
   std::string GetState() const {
      return Pikzel::SerializeScene(scene, components, {});
   }

   // Undo and redo as EditorDocument does them, selecting what changed.
   void Undo() {
      context.selection.Set(history.Undo(scene, components));
   }

   void Redo() {
      context.selection.Set(history.Redo(scene, components));
   }

   Pikzel::Id GetId(const Pikzel::Entity entity) const {
      return scene.Get<const Pikzel::Id>(entity);
   }

   std::vector<Pikzel::Entity> GetChildren(const Pikzel::Entity parent) const {
      std::vector<Pikzel::Entity> children;
      scene.ForEachChild(parent, [&children](const Pikzel::Entity child) {
         children.push_back(child);
      });
      return children;
   }

private:
   static Pikzel::ComponentRegistry MakeComponents() {
      Pikzel::ComponentRegistry registry;
      Pikzel::RegisterSceneComponents(registry);
      return registry;
   }

   static std::filesystem::path MakeProject(const TemporaryDirectory& directory) {
      std::filesystem::create_directories(directory.GetPath() / "Assets");
      return directory.GetPath();
   }
};
