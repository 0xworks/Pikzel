#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"

#include <rtm/types.h>

#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Pikzel {

class Scene;

// Updates every Animator in a scene: plays its clip, works out its pose, and writes it to the
// Animator for the renderer and anything else that reads it.
//
// The system finds each Animator's skeleton and clip through the AssetManager, loading them
// in the background the first time they are asked for. An Animator whose skeleton is not
// loaded yet has no pose (and its skinned meshes are not drawn) until it is; one whose clip
// is not loaded yet, or was made for another skeleton, holds the rest pose. The Animation
// subsystem itself (Animation/) knows nothing of scenes or assets; this is where the two
// meet.
//
// Characters are independent of each other, so this loop is the natural first job for a job
// system once there is one.
class AnimationSystem {
public:
   // Skeletons are loaded through assets, which must outlive the system.
   explicit AnimationSystem(AssetManager& assets);

   // Loads every skeleton and clip the scene's Animators use, waiting until they have loaded
   // (or failed), so that the next Update poses every character. For when a scene is opened.
   void LoadAssets(const Scene& scene);

   // Forgets the given skeletons and clips, so that they are loaded again when next needed:
   // for after they have been recompiled. Call AssetManager::Invalidate as well.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Forgets every skeleton and clip, for when the scene is replaced.
   void ReleaseAssets();

   // Advances every Animator's clip by deltaTime seconds (times its speed), and poses every
   // Animator whose skeleton has loaded. A deltaTime of 0 poses them where they are.
   void Update(Scene& scene, float deltaTime);

   // The clip, if it has loaded; null while it loads, or if it failed to. Starts loading it
   // the first time it is asked for. For tools that show a clip's length and frames, such as
   // the editor's timeline.
   const ClipAsset* FindClip(AssetId id);

private:
   AssetHandle<SkeletonAsset>& RequestSkeleton(AssetId id);
   AssetHandle<ClipAsset>& RequestClip(AssetId id);

   AssetManager& m_Assets;
   std::unordered_map<AssetId, AssetHandle<SkeletonAsset>> m_Skeletons;
   std::unordered_map<AssetId, AssetHandle<ClipAsset>> m_Clips;
   // Clips an Animator has asked to play on a skeleton they were not made for, each reported
   // once.
   std::unordered_set<AssetId> m_MismatchedClips;
   // A clip's joint-local pose, before it is taken to model space. Kept between updates so
   // that it allocates only when a bigger skeleton comes along.
   std::vector<rtm::vqvf> m_LocalPose;
};

}
