#include "PikzelEd/PrefabLibrary.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include <exception>
#include <utility>

namespace Pikzel {

PrefabLibrary::PrefabLibrary(AssetManager& assets, const ComponentRegistry& components)
: m_Assets(assets)
, m_Components(components) {}


const Scene*
PrefabLibrary::Find(const AssetId prefab) {
   if (const auto found = m_Prefabs.find(prefab); found != m_Prefabs.end()) {
      return &found->second;
   }
   if (prefab.IsNull() || m_Failed.contains(prefab)) {
      return nullptr;
   }
   try {
      const AssetHandle<PrefabAsset> handle = m_Assets.Load<PrefabAsset>(prefab);
      Scene scene = DeserializeScene(handle.Wait().text, m_Components, {});
      GetPrefabRoot(scene);
      return &m_Prefabs.emplace(prefab, std::move(scene)).first->second;
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Prefab {} cannot be loaded, so its instances are left as they are: {}", prefab, e.what());
      m_Failed.insert(prefab);
      return nullptr;
   }
}


std::optional<Scene>
PrefabLibrary::Take(const AssetId prefab) {
   m_Failed.erase(prefab);
   const auto found = m_Prefabs.find(prefab);
   if (found == m_Prefabs.end()) {
      return std::nullopt;
   }
   std::optional<Scene> scene(std::move(found->second));
   m_Prefabs.erase(found);
   return scene;
}


void
PrefabLibrary::Set(const AssetId id, Scene prefab) {
   m_Failed.erase(id);
   m_Prefabs.insert_or_assign(id, std::move(prefab));
}


bool
PrefabLibrary::Contains(const AssetId prefab) const {
   return m_Prefabs.contains(prefab);
}


void
PrefabLibrary::Clear() {
   m_Prefabs.clear();
   m_Failed.clear();
}

}
