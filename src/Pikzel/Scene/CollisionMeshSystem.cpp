#include "Pikzel/Scene/CollisionMeshSystem.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Scene.h"

#include <exception>
#include <ranges>

namespace Pikzel {

CollisionMeshSystem::CollisionMeshSystem(AssetManager& assets)
: m_Assets(assets) {}


void
CollisionMeshSystem::LoadAssets(const Scene& scene) {
   PKZL_PROFILE_FUNCTION();
   // All are started before any is waited for, so that they load in parallel.
   scene.Each<const Collider>([this](Entity, const Collider& collider) {
      if (UsesCollisionMesh(collider)) {
         Request(collider.Mesh);
      }
   });
   for (Entry& entry : m_Meshes | std::views::values) {
      Wait(entry);
   }
}


void
CollisionMeshSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      m_Meshes.erase(id);
   }
}


void
CollisionMeshSystem::ReleaseAssets() {
   m_Meshes.clear();
}


void
CollisionMeshSystem::Update(const Scene& scene, PhysicsWorld& physics) {
   PKZL_PROFILE_FUNCTION();
   scene.Each<const Collider>([&](Entity, const Collider& collider) {
      if (UsesCollisionMesh(collider)) {
         physics.SetCollisionMesh(collider.Mesh, Wait(Request(collider.Mesh)));
      }
   });
}


const CollisionMesh*
CollisionMeshSystem::Find(const AssetId id) {
   if (id.IsNull()) {
      return nullptr;
   }
   const CollisionMeshAsset* asset = Request(id).handle.Get();
   return asset != nullptr ? &asset->mesh : nullptr;
}


CollisionMeshSystem::Entry&
CollisionMeshSystem::Request(const AssetId id) {
   const auto [found, isNew] = m_Meshes.try_emplace(id);
   if (isNew) {
      found->second.handle = m_Assets.Load<CollisionMeshAsset>(id);
   }
   return found->second;
}


const std::shared_ptr<const CollisionMesh>&
CollisionMeshSystem::Wait(Entry& entry) {
   if (!entry.mesh && !entry.handle.IsFailed()) {
      try {
         const CollisionMesh& mesh = entry.handle.Wait().mesh;
         const auto owner = std::make_shared<const AssetHandle<CollisionMeshAsset>>(entry.handle);
         entry.mesh = std::shared_ptr<const CollisionMesh>(owner, &mesh);
      } catch (const std::exception&) {
         // The manager logs a failed load once. A collider whose mesh failed has no shape.
      }
   }
   return entry.mesh;
}

}
