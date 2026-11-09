#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"

#include <span>
#include <unordered_map>

namespace Pikzel {

class Scene;

// Updates every Animator in a scene: works out its pose, and writes it to the Animator for
// the renderer and anything else that reads it.
//
// For now an Animator holds its skeleton in its rest pose; playing clips comes next (see
// docs/AnimationBrief.md). What does not change is the shape of the update: the system finds
// each Animator's skeleton through the AssetManager, loading it in the background the first
// time it is asked for, and an Animator whose skeleton is not loaded yet simply has no pose
// (and its skinned meshes are not drawn) until it is. The Animation subsystem itself
// (Animation/) knows nothing of scenes or assets; this is where the two meet.
//
// Characters are independent of each other, so this loop is the natural first job for a job
// system once there is one.
class AnimationSystem {
public:
   // Skeletons are loaded through assets, which must outlive the system.
   explicit AnimationSystem(AssetManager& assets);

   // Loads every skeleton the scene's Animators use, waiting until they have loaded (or
   // failed), so that the next Update poses every character. For when a scene is opened.
   void LoadAssets(const Scene& scene);

   // Forgets the given skeletons, so that they are loaded again when next needed: for after
   // they have been recompiled. Call AssetManager::Invalidate as well.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Forgets every skeleton, for when the scene is replaced.
   void ReleaseAssets();

   // Poses every Animator whose skeleton has loaded.
   void Update(Scene& scene);

private:
   AssetHandle<SkeletonAsset>& RequestSkeleton(AssetId id);

   AssetManager& m_Assets;
   std::unordered_map<AssetId, AssetHandle<SkeletonAsset>> m_Skeletons;
};

}
