#include "Pikzel/Game/GameSession.h"
#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/DefaultFont.h"

#include <cstddef>
#include <exception>
#include <format>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace Pikzel {

namespace {

// Brings the scene's prefab instances up to date with their compiled prefabs (see Scene/Prefab.h),
// as the editor does when it opens a scene: a scene saved before its prefabs last changed still
// plays with the change. An instance whose prefab cannot be loaded plays as it was saved.
void
UpdatePrefabInstancesFromAssets(Scene& scene, const ComponentRegistry& components, AssetManager& assets) {
   std::unordered_map<AssetId, Scene> prefabs;
   const std::size_t updatedCount = UpdatePrefabInstances(scene, components, [&](const AssetId id) -> const Scene* {
      try {
         const AssetHandle<PrefabAsset> prefab = assets.Load<PrefabAsset>(id);
         return &prefabs.emplace(id, DeserializeScene(prefab.Wait().text, components, {})).first->second;
      } catch (const std::exception& e) {
         PKZL_LOG_WARN("Prefab {} could not be loaded, so its instances play as they were saved: {}", id, e.what());
         return nullptr;
      }
   });
   if (updatedCount > 0) {
      scene.UpdateWorldTransforms();
   }
}

}


GameSession::GameSession(AssetManager& assets, JobPool& frameJobs, const ProjectSettings& settings, const std::filesystem::path& scriptAssembly, const ScriptHostSettings& scriptHost)
: m_Assets(assets)
, m_ScriptHost(scriptHost)
, m_World(assets, frameJobs, settings.inputActions) {
   AddPrimitiveAssets(m_Assets);
   try {
      AddDefaultFont(m_Assets);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("The UI's default font could not be loaded, so text without a font of its own will not be shown: {}", e.what());
   }

   // Before the script system, which resolves the components scripts use against the registry.
   RegisterSceneComponents(m_Components);
   RegisterPhysicsComponents(m_Components);
   RegisterGameplayComponents(m_Components);
   RegisterAiComponents(m_Components);
   RegisterScriptComponents(m_Components);

   AddAiSystems(m_World);
   AddGameplaySystems(m_World);
   m_World.GetPhysics().SetCollisionLayers(settings.collisionLayers);
   m_World.GetAudio().SetMix(settings.audioMix);
   m_World.SetFixedDeltaTime(1.0f / settings.fixedUpdateRate);

   // As in the editor, scripts run after the engine's own gameplay.
   if (!scriptAssembly.empty() && !m_ScriptHost.LoadGameAssembly(scriptAssembly)) {
      throw std::runtime_error(std::format("The game's scripts could not be loaded from '{}'", Filesystem::ToUtf8(scriptAssembly)));
   }
   auto scriptSystem = std::make_unique<ScriptSystem>(m_ScriptHost, m_Components, m_Assets);
   m_ScriptSystem = scriptSystem.get();
   m_World.AddGameplaySystem(std::move(scriptSystem));
}


void
GameSession::LoadScene(const AssetId scene) {
   // A scene asset holds its file's text (see SceneAsset), read here as the file would be. Paths in
   // it would be relative to the file, which a compiled asset has no notion of; no component of the
   // engine's holds one.
   const AssetHandle<SceneAsset> sceneAsset = m_Assets.Load<SceneAsset>(scene);
   Scene loaded = DeserializeScene(sceneAsset.Wait().text, m_Components, {});
   UpdatePrefabInstancesFromAssets(loaded, m_Components, m_Assets);
   m_World.SetScene(std::move(loaded));
}


void
GameSession::SetSaveDirectory(const std::filesystem::path& directory) {
   m_ScriptHost.SetSaveDirectory(directory);
}


World&
GameSession::GetWorld() {
   return m_World;
}


const World&
GameSession::GetWorld() const {
   return m_World;
}


const ComponentRegistry&
GameSession::GetComponents() const {
   return m_Components;
}


ScriptSystem&
GameSession::GetScriptSystem() {
   return *m_ScriptSystem;
}

}
