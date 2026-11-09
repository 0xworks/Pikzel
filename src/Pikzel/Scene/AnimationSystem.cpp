#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Playback.h"
#include "Pikzel/Animation/RootMotion.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <exception>
#include <span>

namespace Pikzel {

namespace {

template<typename T>
void Wait(AssetHandle<T>& handle) {
   try {
      handle.Wait();
   } catch (const std::exception&) {
      // Logged by the asset manager. The Animator is left without it.
   }
}

}


AnimationSystem::AnimationSystem(AssetManager& assets)
: m_Assets(assets) {}


AssetHandle<SkeletonAsset>& AnimationSystem::RequestSkeleton(const AssetId id) {
   const auto [slot, isNew] = m_Skeletons.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<SkeletonAsset>(id);
   }
   return slot->second;
}


AssetHandle<ClipAsset>& AnimationSystem::RequestClip(const AssetId id) {
   const auto [slot, isNew] = m_Clips.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<ClipAsset>(id);
   }
   return slot->second;
}


void AnimationSystem::LoadAssets(const Scene& scene) {
   scene.Each<const Animator>([&](Entity, const Animator& animator) {
      if (!animator.Skeleton.IsNull()) {
         Wait(RequestSkeleton(animator.Skeleton));
      }
      if (!animator.Clip.IsNull()) {
         Wait(RequestClip(animator.Clip));
      }
   });
}


void AnimationSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      m_Skeletons.erase(id);
      m_Clips.erase(id);
      m_MismatchedClips.erase(id);
   }
}


void AnimationSystem::ReleaseAssets() {
   m_Skeletons.clear();
   m_Clips.clear();
   m_MismatchedClips.clear();
}


const ClipAsset* AnimationSystem::FindClip(const AssetId id) {
   return id.IsNull() ? nullptr : RequestClip(id).Get();
}


void AnimationSystem::Update(Scene& scene, const float deltaTime) {
   scene.Each<Animator>([&](Entity, Animator& animator) {
      animator.RootMotion = rtm::vqv_identity();
      animator.Events.clear();

      const SkeletonAsset* skeletonAsset = animator.Skeleton.IsNull() ? nullptr : RequestSkeleton(animator.Skeleton).Get();
      if (skeletonAsset == nullptr) {
         // No skeleton, or one still loading or that failed to: no pose.
         animator.ModelPose.clear();
         animator.PoseSkeleton = {};
         return;
      }
      const Skeleton& skeleton = skeletonAsset->skeleton;

      // A clip made for another skeleton would move the wrong joints, or read past the end of
      // the pose. Until retargeting exists, it is not played.
      const ClipAsset* clipAsset = FindClip(animator.Clip);
      if (clipAsset != nullptr && (clipAsset->skeleton != animator.Skeleton || clipAsset->clip.GetJointCount() != skeleton.GetJointCount())) {
         if (m_MismatchedClips.insert(animator.Clip).second) {
            PKZL_CORE_LOG_WARN("Clip '{}' was made for another skeleton than '{}', and cannot be played on it", clipAsset->name, skeletonAsset->name);
         }
         clipAsset = nullptr;
      }

      // The vectors keep their memory from one update to the next, so this allocates only the
      // first time, or for a bigger skeleton.
      const uint32_t jointCount = skeleton.GetJointCount();
      animator.ModelPose.resize(jointCount);
      if (clipAsset == nullptr) {
         LocalToModel(skeleton, skeleton.GetRestPose(), animator.ModelPose);
      } else {
         const Clip& clip = clipAsset->clip;
         // The span starts where the time is now, so a time set directly (by scrubbing) since
         // the last update moves nothing and fires nothing.
         const float speed = animator.Speed * animator.PlaybackRate;
         const float startTime = ClampNormalizedTime(animator.Time);
         const PlaybackStep step = AdvancePlayback(animator.Time, clip.GetDuration(), deltaTime, speed, animator.IsLooping);
         const PlaybackSpan span{.startTime = startTime, .endTime = animator.Time, .loopCount = step.loopCount, .isBackwards = speed * deltaTime < 0.0f};

         animator.RootMotion = GetRootMotion(clip, span);
         m_CrossedEvents.clear();
         FindCrossedEvents(clip, span, m_CrossedEvents);
         for (const uint32_t event : m_CrossedEvents) {
            animator.Events.push_back({.name = clip.GetEvents()[event].name, .clip = animator.Clip});
         }

         m_LocalPose.resize(jointCount);
         const std::span<rtm::vqvf> localPose(m_LocalPose.data(), jointCount);
         SampleClip(clip, skeleton, animator.Time * clip.GetDuration(), localPose);
         LocalToModel(skeleton, localPose, animator.ModelPose);
      }
      animator.PoseSkeleton = animator.Skeleton;
   });
}


void AnimationSystem::ApplyRootMotion(Scene& scene) const {
   scene.Each<const Animator, Transform>([](Entity, const Animator& animator, Transform& transform) {
      // Most characters are not moving: leave their Transforms exactly as they are.
      if (rtm::vector_all_equal3(animator.RootMotion.translation, rtm::vector_zero()) && rtm::quat_get_w(animator.RootMotion.rotation) == 1.0f) {
         return;
      }
      const Transform motion{.Translation = animator.RootMotion.translation, .Rotation = animator.RootMotion.rotation};
      transform = CombineTransforms(motion, transform);
      // Many small rotations multiplied together drift from unit length.
      transform.Rotation = rtm::quat_normalize(transform.Rotation);
   });
}

}
