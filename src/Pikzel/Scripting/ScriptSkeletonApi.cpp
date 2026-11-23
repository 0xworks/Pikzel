#include "Pikzel/Scripting/ScriptApi.h"

#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The skeleton functions C# scripts call, through NativeApi (see ScriptInterop.h): a skeleton's
// joints, by name and index, and their model space transforms, which scripts read and override
// for procedural animation (see "Procedural animation" in docs/Scripting.md).
//
// Joints are not entities, so these work on the SkeletonPose of an entity, by joint index. A
// script writes JointOverrides, not ModelPose: scripts run before animation, which would pose the
// skeleton over anything written straight into ModelPose (see Scene/Components/SkeletonPose.h).
//
// They follow the same rules as ScriptApi.cpp's: nothing may escape, and nothing given is
// trusted. A batch is checked whole before any of it is applied, so a bad joint or a NaN part
// way through leaves the pose as it was, rather than half set.
namespace Pikzel {

namespace {

// The kind of component the skeleton functions report missing (see ReportMissingComponent).
// Ragdoll's, 102, is ScriptPhysicsApi.cpp's.
constexpr int32_t SkeletonComponentKind = 103;

// The shortest rotation an override may have before it is made unit length. Anything shorter is
// no rotation at all, and is refused rather than turned into an arbitrary one.
constexpr float MinRotationLength = 1e-6f;


ScriptTransform
ToScriptTransform(const rtm::vqvf& transform) {
   return {
      .translation = {rtm::vector_get_x(transform.translation), rtm::vector_get_y(transform.translation), rtm::vector_get_z(transform.translation)},
      .rotation = {rtm::quat_get_x(transform.rotation), rtm::quat_get_y(transform.rotation), rtm::quat_get_z(transform.rotation), rtm::quat_get_w(transform.rotation)},
      .scale = {rtm::vector_get_x(transform.scale), rtm::vector_get_y(transform.scale), rtm::vector_get_z(transform.scale)},
   };
}


// A joint transform a script passed in, if it is finite and its rotation is not zero. The
// rotation is made unit length, unlike an entity's (see FromScriptTransform in ScriptApi.cpp):
// it goes into skinning, where a quaternion a little off unit length scales the mesh, and a
// script integrating rotations itself drifts off it.
std::optional<rtm::vqvf>
ReadJointTransform(const ScriptTransform& transform) {
   const float values[] = {
      transform.translation.x, transform.translation.y, transform.translation.z,
      transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w,
      transform.scale.x, transform.scale.y, transform.scale.z
   };
   for (const float value : values) {
      if (!std::isfinite(value)) {
         PKZL_LOG_ERROR("A script set a joint transform that is not finite (NaN or infinity). The joints were left as they were.");
         return std::nullopt;
      }
   }
   const rtm::quatf rotation = rtm::quat_set(transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w);
   if (rtm::quat_length(rotation) < MinRotationLength) {
      PKZL_LOG_ERROR("A script set a joint rotation of zero length. The joints were left as they were.");
      return std::nullopt;
   }
   return rtm::vqv_set(
      rtm::quat_normalize(rotation),
      rtm::vector_set(transform.translation.x, transform.translation.y, transform.translation.z),
      rtm::vector_set(transform.scale.x, transform.scale.y, transform.scale.z)
   );
}


// The SkeletonPose a skeleton function is about, or null if the handle is stale, or the entity
// has no SkeletonPose (reported once).
SkeletonPose*
ResolveSkeleton(ScriptContext* context, const uint64_t handle) {
   if (!IsScriptContextValid(context)) {
      return nullptr;
   }
   const Entity entity = ResolveScriptEntity(*context, handle);
   if (entity.IsNull()) {
      return nullptr;
   }
   SkeletonPose* pose = context->scene.TryGet<SkeletonPose>(entity);
   if (!pose) {
      ReportMissingComponent(*context, handle, SkeletonComponentKind, "SkeletonPose");
   }
   return pose;
}


// The skeleton the pose was made for, by which its joints are named, or null while it loads (its
// pose is empty then), or where there is no animation system to ask (a context made outside a
// World), which is reported.
const Skeleton*
FindPoseSkeleton(const ScriptContext& context, const SkeletonPose& pose) {
   if (pose.ModelPose.empty()) {
      return nullptr;
   }
   if (!context.animation) {
      PKZL_LOG_ERROR("A script asked for a skeleton's joints where there is no animation system (outside a world). It was ignored.");
      return nullptr;
   }
   const SkeletonAsset* asset = context.animation->FindSkeleton(pose.PoseSkeleton);
   return asset ? &asset->skeleton : nullptr;
}


// Whether joint is one of the pose's. The pose is empty while its skeleton loads, which is not
// a mistake (a script cannot know when it has loaded), so that is refused without a word.
bool
IsJointInPose(const SkeletonPose& pose, const int32_t joint) {
   if (joint >= 0 && static_cast<size_t>(joint) < pose.ModelPose.size()) {
      return true;
   }
   if (!pose.ModelPose.empty()) {
      PKZL_LOG_ERROR("A script named joint {} of a skeleton with {} joints. It was ignored.", joint, pose.ModelPose.size());
   }
   return false;
}


int32_t
GetSkeletonJointCount(ScriptContext* context, const uint64_t entity, int32_t* count) {
   return CallSafely("GetSkeletonJointCount", 0, [&] {
      const SkeletonPose* pose = count ? ResolveSkeleton(context, entity) : nullptr;
      if (!pose) {
         return 0;
      }
      *count = static_cast<int32_t>(pose->ModelPose.size());
      return 1;
   });
}


int32_t
FindSkeletonJoint(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length) {
   return CallSafely("FindSkeletonJoint", -1, [&] {
      std::string_view joint;
      const SkeletonPose* pose = ResolveSkeleton(context, entity);
      if (!pose || !ToScriptStringView(name, length, joint)) {
         return -1;
      }
      const Skeleton* skeleton = FindPoseSkeleton(*context, *pose);
      const std::optional<uint16_t> index = skeleton ? skeleton->FindJoint(joint) : std::nullopt;
      return index ? static_cast<int32_t>(*index) : -1;
   });
}


int32_t
GetSkeletonJointName(ScriptContext* context, const uint64_t entity, const int32_t joint, const char** name, int32_t* length) {
   return CallSafely("GetSkeletonJointName", 0, [&] {
      // Asking for a joint that is not there is not a mistake: it is how a script learns the
      // names, as with a ragdoll's bones.
      const SkeletonPose* pose = name && length ? ResolveSkeleton(context, entity) : nullptr;
      if (!pose || joint < 0 || static_cast<size_t>(joint) >= pose->ModelPose.size()) {
         return 0;
      }
      const Skeleton* skeleton = FindPoseSkeleton(*context, *pose);
      if (!skeleton) {
         return 0;
      }
      const std::string& jointName = skeleton->GetJointNames()[static_cast<size_t>(joint)];
      *name = jointName.data();
      *length = static_cast<int32_t>(jointName.size());
      return 1;
   });
}


// A joint's override, if a script has set one, or else its transform in the pose as last posed:
// so a script reads back what it set earlier in the frame, before animation has applied it.
int32_t
GetSkeletonJointTransforms(ScriptContext* context, const uint64_t entity, const int32_t first, const int32_t count, ScriptTransform* transforms) {
   return CallSafely("GetSkeletonJointTransforms", 0, [&] {
      const SkeletonPose* pose = transforms && count >= 0 ? ResolveSkeleton(context, entity) : nullptr;
      if (!pose || count == 0 || !IsJointInPose(*pose, first) || !IsJointInPose(*pose, first + count - 1)) {
         return 0;
      }
      const bool hasOverrides = pose->JointOverrides.size() == pose->ModelPose.size();
      for (int32_t i = 0; i < count; ++i) {
         const size_t joint = static_cast<size_t>(first + i);
         const std::optional<rtm::vqvf>* jointOverride = hasOverrides ? &pose->JointOverrides[joint] : nullptr;
         transforms[i] = ToScriptTransform(jointOverride && *jointOverride ? **jointOverride : pose->ModelPose[joint]);
      }
      return 1;
   });
}


// Overrides count joints: joints[i] is set to transforms[i], or, with joints null, joint i is.
// The overrides are made the size of the skeleton the first time one is set, which is the
// skeleton the pose was made for: the animation system clears them if that changes.
int32_t
SetSkeletonJointTransforms(ScriptContext* context, const uint64_t entity, const int32_t* joints, const ScriptTransform* transforms, const int32_t count) {
   return CallSafely("SetSkeletonJointTransforms", 0, [&] {
      SkeletonPose* pose = transforms && count >= 0 ? ResolveSkeleton(context, entity) : nullptr;
      if (!pose || count == 0) {
         return 0;
      }
      for (int32_t i = 0; i < count; ++i) {
         if (!IsJointInPose(*pose, joints ? joints[i] : i) || !ReadJointTransform(transforms[i])) {
            return 0;
         }
      }
      if (pose->JointOverrides.size() != pose->ModelPose.size()) {
         pose->JointOverrides.assign(pose->ModelPose.size(), std::nullopt);
      }
      for (int32_t i = 0; i < count; ++i) {
         pose->JointOverrides[static_cast<size_t>(joints ? joints[i] : i)] = ReadJointTransform(transforms[i]);
      }
      return 1;
   });
}


// Clears count joints' overrides, or, with joints null, every one, giving them back to animation.
int32_t
ClearSkeletonJointOverrides(ScriptContext* context, const uint64_t entity, const int32_t* joints, const int32_t count) {
   return CallSafely("ClearSkeletonJointOverrides", 0, [&] {
      SkeletonPose* pose = count >= 0 ? ResolveSkeleton(context, entity) : nullptr;
      if (!pose) {
         return 0;
      }
      if (!joints) {
         pose->JointOverrides.clear();
         return 1;
      }
      for (int32_t i = 0; i < count; ++i) {
         if (!IsJointInPose(*pose, joints[i])) {
            return 0;
         }
      }
      if (pose->JointOverrides.size() == pose->ModelPose.size()) {
         for (int32_t i = 0; i < count; ++i) {
            pose->JointOverrides[static_cast<size_t>(joints[i])].reset();
         }
      }
      return 1;
   });
}

}


void
SetScriptSkeletonApiFunctions(NativeApi& api) {
   api.getSkeletonJointCount = &GetSkeletonJointCount;
   api.findSkeletonJoint = &FindSkeletonJoint;
   api.getSkeletonJointName = &GetSkeletonJointName;
   api.getSkeletonJointTransforms = &GetSkeletonJointTransforms;
   api.setSkeletonJointTransforms = &SetSkeletonJointTransforms;
   api.clearSkeletonJointOverrides = &ClearSkeletonJointOverrides;
}

}
