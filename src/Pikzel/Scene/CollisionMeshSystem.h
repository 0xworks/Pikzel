#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"

#include <memory>
#include <span>
#include <unordered_map>

namespace Pikzel {

class PhysicsWorld;
class Scene;

// Loads the collision meshes a scene's Colliders use (ColliderShape::ConvexHull and Mesh), and
// gives them to the physics world, which knows nothing of loading assets.
//
// A collision mesh is waited for, unlike a mesh to be drawn: scenery that arrived a few frames late
// would be seen to pop in, but a floor that did would let everything on it fall through. A scene's
// are loaded with it (LoadAssets), so the wait is part of loading. Something spawned while the game
// plays with a collision mesh nothing has used yet is waited for when it appears; meshes are
// kept, once loaded, so only the first is.
class CollisionMeshSystem {
public:
   // The manager must outlive the system.
   explicit CollisionMeshSystem(AssetManager& assets);

   // Loads what scene's colliders use, and waits for it.
   void LoadAssets(const Scene& scene);
   // Forgets assets that have been compiled again. The next Update loads the new ones, and the
   // physics world rebuilds the bodies that use them.
   void InvalidateAssets(std::span<const AssetId> ids);
   void ReleaseAssets();

   // Gives physics the collision mesh of every collider that uses one. Called before each
   // PhysicsWorld::Update.
   void Update(const Scene& scene, PhysicsWorld& physics);

   // The collision mesh, for tools to draw, which is not waited for: null while it is loading, or
   // if it could not be loaded.
   const CollisionMesh* Find(AssetId id);

private:
   struct Entry {
      AssetHandle<CollisionMeshAsset> handle;
      // The loaded asset's mesh, sharing ownership of it through the handle. Made once loaded.
      std::shared_ptr<const CollisionMesh> mesh;
   };

   Entry& Request(AssetId id);
   // The mesh, once loaded, or null if it could not be (which the manager has logged).
   const std::shared_ptr<const CollisionMesh>& Wait(Entry& entry);

   AssetManager& m_Assets;
   std::unordered_map<AssetId, Entry> m_Meshes;
};

}
