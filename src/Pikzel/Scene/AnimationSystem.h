#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Id.h"

#include <rtm/types.h>

#include <cstdint>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Pikzel {

class Scene;

// Poses every skeleton in a scene (each SkeletonPose), for the renderer and anything else that
// reads the pose: first in its rest pose, then with the clip of the Animator that plays it,
// if it has one. Each Animator also gets how far its clip's root motion moved the character
// and which of its events it passed.
//
// The system finds skeletons and clips through the AssetManager, loading them in the
// background the first time they are asked for. A skeleton that is not loaded yet has no pose
// (and its skinned meshes are not drawn) until it is; one whose Animator's clip is not loaded
// yet, or was made for another skeleton, stands in its rest pose. The Animation
// subsystem itself (Animation/) knows nothing of scenes or assets; this is where the two
// meet.
//
// Characters are independent of each other, so this loop is the natural first job for a job
// system once there is one.
class AnimationSystem {
public:
   // Skeletons are loaded through assets, which must outlive the system.
   explicit AnimationSystem(AssetManager& assets);

   // Loads every skeleton and clip the scene uses, waiting until they have loaded
   // (or failed), so that the next Update poses every character. For when a scene is opened.
   void LoadAssets(const Scene& scene);

   // Forgets the given skeletons and clips, so that they are loaded again when next needed:
   // for after they have been recompiled. Call AssetManager::Invalidate as well.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Forgets every skeleton and clip, for when the scene is replaced.
   void ReleaseAssets();

   // Poses every skeleton that has loaded in its rest pose, then advances every Animator's
   // clip by deltaTime seconds (times its speed) and poses its skeleton with it. A deltaTime
   // of 0 poses them where they are. Each Animator's RootMotion and Events are set to what
   // happened in this update.
   void Update(Scene& scene, float deltaTime);

   // Moves each Animator's entity by the RootMotion from the last Update. The motion is taken
   // from the skeleton's model space (its SkeletonPose entity's) to the Animator entity's,
   // and applied before its Transform, so that the character moves the way it faces, and scaled
   // with it. Call it after Update and before Scene::UpdateWorldTransforms.
   //
   // It is separate from Update because not everything that plays animation wants the scene
   // changed by it. The editor plays clips while a scene is being edited, and moving
   // characters there would change the scene being saved; a character controller will want to
   // take the movement and decide itself where the character can go.
   void ApplyRootMotion(Scene& scene) const;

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
   // The entities of Animators with no skeleton to play, each reported once.
   std::unordered_set<Id> m_AnimatorsWithoutSkeleton;
   // A clip's joint-local pose, before it is taken to model space. Kept between updates so
   // that it allocates only when a bigger skeleton comes along.
   std::vector<rtm::vqvf> m_LocalPose;
   // The events an Animator's clip passed, as indices into the clip's events. Kept between
   // updates for the same reason.
   std::vector<uint32_t> m_CrossedEvents;
};

}
