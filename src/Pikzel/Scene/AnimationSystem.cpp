#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Scene.h"

#include <exception>

namespace Pikzel {

AnimationSystem::AnimationSystem(AssetManager& assets)
: m_Assets(assets) {}


AssetHandle<SkeletonAsset>& AnimationSystem::RequestSkeleton(const AssetId id) {
   const auto [slot, isNew] = m_Skeletons.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<SkeletonAsset>(id);
   }
   return slot->second;
}


void AnimationSystem::LoadAssets(const Scene& scene) {
   scene.Each<const Animator>([&](Entity, const Animator& animator) {
      if (!animator.Skeleton.IsNull()) {
         try {
            RequestSkeleton(animator.Skeleton).Wait();
         } catch (const std::exception&) {
            // Logged by the asset manager. The Animator is left without a pose.
         }
      }
   });
}


void AnimationSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      m_Skeletons.erase(id);
   }
}


void AnimationSystem::ReleaseAssets() {
   m_Skeletons.clear();
}


void AnimationSystem::Update(Scene& scene) {
   scene.Each<Animator>([&](Entity, Animator& animator) {
      const SkeletonAsset* asset = animator.Skeleton.IsNull() ? nullptr : RequestSkeleton(animator.Skeleton).Get();
      if (asset == nullptr) {
         // No skeleton, or one still loading or that failed to: no pose.
         animator.ModelPose.clear();
         animator.PoseSkeleton = {};
         return;
      }

      // The rest pose, taken to model space as any pose will be once clips play. The vector
      // keeps its memory from one update to the next, so this allocates only the first time.
      const Skeleton& skeleton = asset->skeleton;
      animator.ModelPose.resize(skeleton.GetJointCount());
      LocalToModel(skeleton, skeleton.GetRestPose(), animator.ModelPose);
      animator.PoseSkeleton = animator.Skeleton;
   });
}

}
