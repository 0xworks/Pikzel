#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <numbers>
#include <ranges>
#include <stdexcept>
#include <string>

namespace Pikzel {

namespace {

template<typename T>
void
Wait(AssetHandle<T>& handle) {
   try {
      handle.Wait();
   } catch (const std::exception&) {
      // Logged by the asset manager. The Ragdoll is left without it.
   }
}


Transform
ToTransform(const rtm::vqvf& transform) {
   return Transform{.Translation = transform.translation, .Rotation = transform.rotation, .Scale = transform.scale};
}


rtm::vqvf
ToVqv(const Transform& transform) {
   return rtm::vqv_set(transform.Rotation, transform.Translation, transform.Scale);
}


// The inverse of LocalToModel: each joint's transform relative to its parent's, or, for a root,
// to model space.
void
ModelToLocal(const Skeleton& skeleton, const std::span<const rtm::vqvf> model, std::vector<rtm::vqvf>& local) {
   const std::span<const uint16_t> parents = skeleton.GetParents();
   local.resize(model.size());
   for (size_t i = 0; i < model.size(); ++i) {
      if (parents[i] == NoParent) {
         local[i] = model[i];
      } else {
         local[i] = ToVqv(RelativeTransform(ToTransform(model[i]), ToTransform(model[parents[i]]), ToTransform(model[i])));
      }
   }
}


// Where a bone's body goes for its joint's model space transform: through the skeleton entity's
// world transform, leaving out scale, which a body does not have.
RagdollBonePose
ToBonePose(const rtm::vqvf& model, const Transform& skeletonWorld) {
   const Transform world = CombineTransforms(ToTransform(model), skeletonWorld);
   return {.position = world.Translation, .rotation = rtm::quat_normalize(world.Rotation)};
}


// The joint's model space transform for its bone's body, keeping the joint's scale from the
// animated pose, model.
rtm::vqvf
FromBonePose(const RagdollBonePose& bone, const rtm::vqvf& model, const Transform& skeletonWorld) {
   const Transform world{.Translation = bone.position, .Rotation = bone.rotation, .Scale = rtm::vector_mul(model.scale, skeletonWorld.Scale)};
   Transform relative = RelativeTransform(world, skeletonWorld, ToTransform(model));
   relative.Scale = model.scale;
   return ToVqv(relative);
}


// A bone's mass, as Box3D works it out: its shape's volume, at scale, times its density.
float
GetBoneMass(const RagdollShape& shape, const float scale) {
   constexpr float pi = std::numbers::pi_v<float>;
   const float sphere = 4.0f / 3.0f * pi * shape.radius * shape.radius * shape.radius;
   float volume = 0.0f;
   switch (shape.type) {
      case RagdollShapeType::Capsule:
         volume = sphere + pi * shape.radius * shape.radius * 2.0f * shape.halfLength;
         break;
      case RagdollShapeType::Sphere:
         volume = sphere;
         break;
      case RagdollShapeType::Box:
         volume = 8.0f * shape.halfExtents[0] * shape.halfExtents[1] * shape.halfExtents[2];
         break;
   }
   return volume * scale * scale * scale * shape.density;
}


// The square of a bone's radius of gyration, roughly: a third of the square of its half-size along
// its longest axis, as for a rod spinning about its middle. Its moment of inertia is about its
// mass times this, near enough to turn a wanted spin into an angular impulse; Box3D's own inertia
// tensor is not exposed, and a blast's spin needs only to look right, not be exact.
float
GetGyrationSquared(const RagdollShape& shape, const float scale) {
   float extent = shape.radius;
   if (shape.type == RagdollShapeType::Capsule) {
      extent = shape.halfLength + shape.radius;
   } else if (shape.type == RagdollShapeType::Box) {
      extent = std::max({shape.halfExtents[0], shape.halfExtents[1], shape.halfExtents[2]});
   }
   return extent * extent * scale * scale / 3.0f;
}


// A number from 0 to 1 that is always the same for the same character and bone, so that a blast
// varies its spin from bone to bone, but the same blast gives the same result every run: no
// random number generator, whose state would depend on what else used it.
float
HashToUnit(const uint64_t character, const uint32_t bone) {
   uint64_t value = character ^ (static_cast<uint64_t>(bone) * 0x9E3779B97F4A7C15ull);
   value ^= value >> 33;
   value *= 0xFF51AFD7ED558CCDull;
   value ^= value >> 33;
   return static_cast<float>(value >> 40) / static_cast<float>(1ull << 24);
}


// The largest axis of a scale, which sizes a ragdoll's shapes, as it does a round collider's.
float
GetUniformScale(const rtm::vector4f scale) {
   const rtm::vector4f absScale = rtm::vector_abs(scale);
   return std::max<float>({rtm::vector_get_x(absScale), rtm::vector_get_y(absScale), rtm::vector_get_z(absScale)});
}


// A body's velocities from where its bone was a time apart: the angular velocity that turns
// previous into current, and the linear velocity of its center of mass, which Box3D's velocity
// is, from the velocity of the joint (the body's origin) and the turn about it.
void
FindVelocities(const RagdollBonePose& previous, const RagdollBonePose& current, const float deltaTime, const rtm::vector4f centerOfMass, RagdollBonePlacement& placement) {
   // The turn from previous to current, in world space: current = turn * previous, in the usual
   // order, which RTM writes the other way round.
   rtm::quatf turn = rtm::quat_normalize(rtm::quat_mul(rtm::quat_conjugate(previous.rotation), current.rotation));
   if (rtm::quat_get_w(turn) < 0.0f) {
      turn = rtm::quat_neg(turn);
   }
   const rtm::vector4f axis = rtm::vector_set(rtm::quat_get_x(turn), rtm::quat_get_y(turn), rtm::quat_get_z(turn), 0.0f);
   const float sine = rtm::vector_length3(axis);
   rtm::vector4f angular = rtm::vector_zero();
   constexpr float minSine = 1e-7f;
   if (sine > minSine) {
      const float angle = 2.0f * std::atan2(sine, rtm::quat_get_w(turn));
      angular = rtm::vector_mul(axis, angle / (sine * deltaTime));
   }
   const rtm::vector4f origin = rtm::vector_mul(rtm::vector_sub(current.position, previous.position), 1.0f / deltaTime);
   const rtm::vector4f arm = rtm::quat_mul_vector3(centerOfMass, current.rotation);
   placement.linearVelocity = rtm::vector_add(origin, rtm::vector_cross3(angular, arm));
   placement.angularVelocity = angular;
}


// How far a joint is from the nearest of its limits, in radians: negative past one.
float
FindLimitMargin(const RagdollJoint& joint, const RagdollJointAngles& angles) {
   switch (joint.type) {
      case RagdollJointType::Ball:
         return std::min({joint.coneAngle - angles.coneAngle, joint.upperTwistAngle - angles.twistAngle, angles.twistAngle - joint.lowerTwistAngle});
      case RagdollJointType::Hinge:
         return std::min(joint.upperAngle - angles.hingeAngle, angles.hingeAngle - joint.lowerAngle);
   }
   return 0.0f;
}


// Soft limits (see "Weight and tension" in RagdollSystem.h): the joint's friction, rising in a
// straight line from jointFriction, softLimitAngle from the nearest limit, to limitFriction at it.
float
FindJointFriction(const RagdollDefinition& definition, const RagdollJoint& joint, const RagdollJointAngles& angles) {
   if (definition.softLimitAngle <= 0.0f) {
      return definition.jointFriction;
   }
   const float closeness = std::clamp(1.0f - FindLimitMargin(joint, angles) / definition.softLimitAngle, 0.0f, 1.0f);
   return definition.jointFriction + (definition.limitFriction - definition.jointFriction) * closeness;
}


// Moves a blend weight towards 1 (or 0) by deltaTime over duration, at once if duration is zero.
float
AdvanceWeight(const float weight, const float deltaTime, const float duration, const bool isRising) {
   if (duration <= 0.0f) {
      return isRising ? 1.0f : 0.0f;
   }
   const float step = deltaTime / duration;
   return std::clamp(isRising ? weight + step : weight - step, 0.0f, 1.0f);
}

}


RagdollBinding
BindRagdoll(const RagdollDefinition& definition, const Skeleton& skeleton) {
   CheckRagdollDefinition(definition);
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const std::span<const rtm::vqvf> restPose = skeleton.GetModelRestPose();
   RagdollBinding binding;
   binding.jointBones.assign(skeleton.GetJointCount(), RagdollBinding::NoBone);
   for (size_t i = 0; i < definition.bones.size(); ++i) {
      const RagdollBone& bone = definition.bones[i];
      const std::optional<uint16_t> joint = skeleton.FindJoint(bone.joint);
      if (!joint) {
         throw std::invalid_argument(std::format("bone '{}' names a joint the skeleton does not have", bone.joint));
      }
      binding.joints.push_back(*joint);
      binding.jointBones[*joint] = static_cast<uint32_t>(i);
      if (i == 0) {
         binding.bindRotations.push_back(rtm::quat_identity());
         continue;
      }
      // A checked definition declares each parent before its children.
      const auto parent = std::ranges::find(definition.bones, bone.parent, &RagdollBone::joint);
      const uint16_t parentJoint = binding.joints[static_cast<size_t>(parent - definition.bones.begin())];
      uint16_t ancestor = parents[*joint];
      while (ancestor != NoParent && ancestor != parentJoint) {
         ancestor = parents[ancestor];
      }
      if (ancestor == NoParent) {
         throw std::invalid_argument(std::format("bone '{}' hangs from bone '{}', whose joint is not one of its joint's ancestors in the skeleton", bone.joint, bone.parent));
      }
      // The bone's rest rotation relative to its parent's: child = bind * parent in the usual
      // order, so bind = child * inverse(parent), which RTM writes the other way round.
      binding.bindRotations.push_back(rtm::quat_normalize(rtm::quat_mul(restPose[*joint].rotation, rtm::quat_conjugate(restPose[parentJoint].rotation))));
   }
   return binding;
}


RagdollSystem::RagdollSystem(AssetManager& assets)
: m_Assets(assets) {}


AssetHandle<RagdollAsset>&
RagdollSystem::RequestRagdoll(const AssetId id) {
   const auto [slot, isNew] = m_Ragdolls.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<RagdollAsset>(id);
   }
   return slot->second;
}


AssetHandle<SkeletonAsset>&
RagdollSystem::RequestSkeleton(const AssetId id) {
   const auto [slot, isNew] = m_Skeletons.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<SkeletonAsset>(id);
   }
   return slot->second;
}


void
RagdollSystem::LoadAssets(const Scene& scene) {
   PKZL_PROFILE_FUNCTION();
   scene.Each<const Ragdoll>([&](const Entity entity, const Ragdoll& ragdoll) {
      if (ragdoll.Asset.IsNull()) {
         return;
      }
      Wait(RequestRagdoll(ragdoll.Asset));
      const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
      if (!skeletonEntity.IsNull()) {
         if (const AssetId skeleton = scene.Get<const SkeletonPose>(skeletonEntity).Skeleton; !skeleton.IsNull()) {
            Wait(RequestSkeleton(skeleton));
         }
      }
   });
}


void
RagdollSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      m_Ragdolls.erase(id);
      m_Skeletons.erase(id);
      std::erase_if(m_Bindings, [&](const auto& entry) {
         return entry.first.first == id || entry.first.second == id;
      });
      // Forgetting which assets a character's ragdoll was built from has the next update release
      // it, and build it again from the new ones.
      for (Character& character : m_Characters | std::views::values) {
         if (character.ragdollId == id || character.skeletonId == id) {
            character.ragdollId = {};
            character.skeletonId = {};
            character.definition = nullptr;
            character.binding = nullptr;
            character.skeleton = nullptr;
         }
      }
   }
}


void
RagdollSystem::ReleaseAssets() {
   m_Characters.clear();
   m_Bindings.clear();
   m_Ragdolls.clear();
   m_Skeletons.clear();
   m_RagdollsWithoutSkeleton.clear();
   m_RagdollsCollidingWithController.clear();
}


void
RagdollSystem::Clear() {
   m_Characters.clear();
}


const RagdollBinding*
RagdollSystem::FindBinding(const AssetId ragdollId, const RagdollAsset& ragdoll, const AssetId skeletonId, const SkeletonAsset& skeleton) {
   const auto [slot, isNew] = m_Bindings.try_emplace(std::pair(ragdollId, skeletonId));
   if (isNew) {
      try {
         slot->second.binding = BindRagdoll(ragdoll.ragdoll, skeleton.skeleton);
      } catch (const std::invalid_argument& error) {
         PKZL_CORE_LOG_WARN("Ragdoll '{}' cannot be used on skeleton '{}', and characters with it get no ragdoll: {}", ragdoll.name, skeleton.name, error.what());
      }
   }
   return slot->second.binding ? &*slot->second.binding : nullptr;
}


void
RagdollSystem::Release(PhysicsWorld& physics, Character& character) {
   physics.DestroyRagdoll(character.entity);
   if (character.isSimulated) {
      physics.SetCharacterSuspended(character.entity, false);
   }
   const Entity entity = character.entity;
   const uint64_t lastUpdate = character.lastUpdate;
   character = Character{.entity = entity, .lastUpdate = lastUpdate};
}


void
RagdollSystem::Build(const Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, const bool isKinematic, const float scale) {
   const RagdollDefinition& definition = *character.definition;
   const RagdollBinding& binding = *character.binding;
   const bool hasVelocities = !isKinematic && character.previousBones.size() == character.bones.size() && character.bonesDeltaTime > 0.0f;
   std::vector<RagdollBonePlacement> placements(character.bones.size());
   for (size_t i = 0; i < placements.size(); ++i) {
      RagdollBonePlacement& placement = placements[i];
      placement.pose = character.bones[i];
      placement.bindRotation = binding.bindRotations[i];
      if (hasVelocities) {
         const RagdollShape& shape = definition.bones[i].shape;
         const rtm::vector4f centerOfMass = rtm::vector_mul(rtm::vector_load3(shape.center.data()), scale);
         FindVelocities(character.previousBones[i], character.bones[i], character.bonesDeltaTime, centerOfMass, placement);
      }
   }
   physics.CreateRagdoll(character.entity, definition, placements, {.layer = ragdoll.Layer, .scale = scale, .isKinematic = isKinematic});
   character.builtLayer = ragdoll.Layer;
   character.builtScale = scale;
   // The character's forward, carried into the pelvis's frame, for GetFacing.
   const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), scene.ComputeWorldTransform(character.entity).Rotation);
   rtm::vector_store3(rtm::quat_mul_vector3(forward, rtm::quat_conjugate(character.bones[0].rotation)), &character.pelvisForward);
}


void
RagdollSystem::SwitchOn(Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, const std::span<const rtm::vqvf> modelPose, const float scale) {
   ModelToLocal(*character.skeleton, modelPose, character.takeoverPose);
   const Transform characterWorld = scene.ComputeWorldTransform(character.entity);
   character.pelvisHeight = std::max<float>(rtm::vector_get_y(character.bones[0].position) - rtm::vector_get_y(characterWorld.Translation), 0.0f);
   if (physics.HasRagdoll(character.entity) && physics.IsRagdollKinematic(character.entity)) {
      physics.SetRagdollKinematic(character.entity, false);
      const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), characterWorld.Rotation);
      rtm::vector_store3(rtm::quat_mul_vector3(forward, rtm::quat_conjugate(character.bones[0].rotation)), &character.pelvisForward);
   } else {
      Build(scene, physics, character, ragdoll, false, scale);
   }
   physics.SetCharacterSuspended(character.entity, true);
   character.isSimulated = true;
}


void
RagdollSystem::UpdateBeforePhysics(Scene& scene, PhysicsWorld& physics, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   ++m_UpdateCount;
   scene.Each<Ragdoll>([&](const Entity entity, Ragdoll& ragdoll) {
      const Id id = scene.Get<const Id>(entity);
      Character& character = m_Characters[id];
      if (character.entity != entity) {
         character = Character{.entity = entity};
      }
      character.lastUpdate = m_UpdateCount;
      // Taken now, so that whatever stops this update early (the ragdoll released, not simulated)
      // drops them, as ApplyImpulse promises.
      const std::vector<PendingImpulse> impulses = std::exchange(character.impulses, {});
      const std::vector<RagdollBlast> blasts = std::exchange(character.blasts, {});
      // Anything missing leaves the character without a ragdoll, and the pose to animation.
      const auto release = [&] {
         Release(physics, character);
         ragdoll.Weight = 0.0f;
      };

      const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
      if (skeletonEntity.IsNull()) {
         if (m_RagdollsWithoutSkeleton.insert(id).second) {
            PKZL_CORE_LOG_WARN("Ragdoll of entity {} has no skeleton: there is no SkeletonPose on its entity or below it", id);
         }
         release();
         return;
      }
      SkeletonPose& pose = scene.Get<SkeletonPose>(skeletonEntity);
      const RagdollAsset* ragdollAsset = ragdoll.Asset.IsNull() ? nullptr : RequestRagdoll(ragdoll.Asset).Get();
      const SkeletonAsset* skeletonAsset = pose.PoseSkeleton.IsNull() ? nullptr : RequestSkeleton(pose.PoseSkeleton).Get();
      // A skeleton or ragdoll still loading, or that failed to: no ragdoll until there is.
      if (pose.ModelPose.empty() || ragdollAsset == nullptr || skeletonAsset == nullptr || pose.ModelPose.size() != skeletonAsset->skeleton.GetJointCount()) {
         release();
         return;
      }
      if (character.skeletonEntity != skeletonEntity || character.ragdollId != ragdoll.Asset || character.skeletonId != pose.PoseSkeleton) {
         release();
         character.skeletonEntity = skeletonEntity;
         character.ragdollId = ragdoll.Asset;
         character.skeletonId = pose.PoseSkeleton;
      }
      character.definition = &ragdollAsset->ragdoll;
      character.skeleton = &skeletonAsset->skeleton;
      character.binding = FindBinding(ragdoll.Asset, *ragdollAsset, pose.PoseSkeleton, *skeletonAsset);
      if (character.binding == nullptr) {
         release();
         return;
      }
      const RagdollDefinition& definition = *character.definition;
      const RagdollBinding& binding = *character.binding;

      if (const CharacterController* controller = scene.TryGet<CharacterController>(entity)) {
         if (physics.GetCollisionLayers().DoCollide(ragdoll.Layer, controller->Layer) && m_RagdollsCollidingWithController.insert(id).second) {
            PKZL_CORE_LOG_WARN("Ragdoll of entity {} is on layer '{}', which collides with its CharacterController's layer '{}', so its capsule will push against its own limbs", id, physics.GetCollisionLayers().GetName(ragdoll.Layer), physics.GetCollisionLayers().GetName(controller->Layer));
         }
      }

      // Where the bones are in the animated pose. The last pose's places are kept for velocities,
      // unless the clock stood still (paused), in which case the pose before is kept instead.
      const Transform skeletonWorld = scene.ComputeWorldTransform(skeletonEntity);
      const float scale = GetUniformScale(skeletonWorld.Scale);
      constexpr float minScale = 1e-6f;
      if (scale < minScale) {
         release();
         return;
      }
      if (deltaTime > 0.0f) {
         std::swap(character.previousBones, character.bones);
         character.bonesDeltaTime = deltaTime;
      }
      character.bones.resize(binding.joints.size());
      for (size_t i = 0; i < binding.joints.size(); ++i) {
         character.bones[i] = ToBonePose(pose.ModelPose[binding.joints[i]], skeletonWorld);
      }

      // A simulated ragdoll whose bodies are gone (destroyed by gameplay, say) is built again.
      if (character.isSimulated && !physics.HasRagdoll(entity)) {
         Build(scene, physics, character, ragdoll, false, scale);
      }

      if (ragdoll.IsSimulated && !character.isSimulated) {
         SwitchOn(scene, physics, character, ragdoll, pose.ModelPose, scale);
      } else if (!ragdoll.IsSimulated && character.isSimulated) {
         physics.SetCharacterSuspended(entity, false);
         if (CharacterController* controller = scene.TryGet<CharacterController>(entity)) {
            controller->VerticalSpeed = 0.0f;
         }
         if (ragdoll.IsKinematicWhenAnimated) {
            physics.SetRagdollKinematic(entity, true);
         } else {
            physics.DestroyRagdoll(entity);
         }
         character.isSimulated = false;
         // Never written, as when switched on and off before a step: there is nothing to blend from.
         if (character.ragdollPose.size() != pose.ModelPose.size()) {
            character.weight = 0.0f;
         }
      }

      if (!character.isSimulated) {
         // Settings that change how the bodies are built take a rebuild, while animated. While
         // simulated, the bodies are kept as they are.
         if (physics.HasRagdoll(entity) && (!ragdoll.IsKinematicWhenAnimated || character.builtLayer != ragdoll.Layer || character.builtScale != scale)) {
            physics.DestroyRagdoll(entity);
         }
         if (ragdoll.IsKinematicWhenAnimated) {
            if (physics.HasRagdoll(entity)) {
               physics.SetRagdollTargets(entity, character.bones);
            } else {
               Build(scene, physics, character, ragdoll, true, scale);
            }
         }
         return;
      }

      // Simulated: the relaxed spring and soft limits for the coming steps.
      for (uint32_t bone = 1; bone < definition.bones.size(); ++bone) {
         const RagdollBone& definitionBone = definition.bones[bone];
         physics.SetRagdollJointSpring(entity, bone, definition.relaxedHertz, definition.relaxedDampingRatio);
         physics.SetRagdollJointTarget(entity, bone, rtm::quat_load(definitionBone.relaxedRotation.data()));
         if (const std::optional<RagdollJointAngles> angles = physics.GetRagdollJointAngles(entity, bone)) {
            physics.SetRagdollJointFriction(entity, bone, FindJointFriction(definition, definitionBone.constraint, *angles));
         }
      }
      ApplyPending(physics, character, id, impulses, blasts);
   });

   // Characters whose Ragdoll, or entity, is gone.
   std::erase_if(m_Characters, [&](auto& entry) {
      if (entry.second.lastUpdate == m_UpdateCount) {
         return false;
      }
      Release(physics, entry.second);
      return true;
   });
}


bool
RagdollSystem::UpdateAfterPhysics(Scene& scene, const PhysicsWorld& physics, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   bool isPoseChanged = false;
   for (Character& character : m_Characters | std::views::values) {
      Ragdoll* ragdoll = scene.IsValid(character.entity) ? scene.TryGet<Ragdoll>(character.entity) : nullptr;
      if (ragdoll == nullptr || character.binding == nullptr || !scene.IsValid(character.skeletonEntity)) {
         continue;
      }
      SkeletonPose* pose = scene.TryGet<SkeletonPose>(character.skeletonEntity);
      const Skeleton& skeleton = *character.skeleton;
      if (pose == nullptr || pose->ModelPose.size() != skeleton.GetJointCount()) {
         continue;
      }
      const RagdollBinding& binding = *character.binding;

      if (character.isSimulated && physics.HasRagdoll(character.entity)) {
         m_Simulated.resize(binding.joints.size());
         for (uint32_t bone = 0; bone < binding.joints.size(); ++bone) {
            m_Simulated[bone] = *physics.GetRagdollBonePose(character.entity, bone);
         }
         FollowPelvis(scene, physics, character, *ragdoll, m_Simulated[0].position);

         // The ragdoll's pose: joints with bodies where their bodies are, and the others as they
         // were, relative to their parents, when the ragdoll took over.
         const Transform skeletonWorld = scene.ComputeWorldTransform(character.skeletonEntity);
         const std::span<const uint16_t> parents = skeleton.GetParents();
         m_Model.resize(pose->ModelPose.size());
         for (size_t joint = 0; joint < m_Model.size(); ++joint) {
            if (const uint32_t bone = binding.jointBones[joint]; bone != RagdollBinding::NoBone) {
               m_Model[joint] = FromBonePose(m_Simulated[bone], pose->ModelPose[joint], skeletonWorld);
            } else if (parents[joint] == NoParent) {
               m_Model[joint] = character.takeoverPose[joint];
            } else {
               m_Model[joint] = rtm::vqv_mul(character.takeoverPose[joint], m_Model[parents[joint]]);
            }
         }
         ModelToLocal(skeleton, m_Model, character.ragdollPose);

         character.weight = AdvanceWeight(character.weight, deltaTime, ragdoll->BlendInTime, true);
         if (character.weight >= 1.0f) {
            std::ranges::copy(m_Model, pose->ModelPose.begin());
         } else {
            BlendIntoPose(skeleton, *pose, character.ragdollPose, character.weight);
         }
         isPoseChanged = true;
      } else if (!character.isSimulated && character.weight > 0.0f) {
         character.weight = AdvanceWeight(character.weight, deltaTime, ragdoll->BlendOutTime, false);
         // At zero the pose is animation's, untouched.
         if (character.weight > 0.0f) {
            BlendIntoPose(skeleton, *pose, character.ragdollPose, character.weight);
            isPoseChanged = true;
         }
      }
      ragdoll->Weight = character.weight;
   }
   return isPoseChanged;
}


void
RagdollSystem::BlendIntoPose(const Skeleton& skeleton, SkeletonPose& pose, const std::span<const rtm::vqvf> ragdollPose, const float weight) {
   ModelToLocal(skeleton, pose.ModelPose, m_AnimatedPose);
   BlendPoses(m_AnimatedPose, ragdollPose, weight, m_AnimatedPose);
   LocalToModel(skeleton, m_AnimatedPose, pose.ModelPose);
}


void
RagdollSystem::FollowPelvis(Scene& scene, const PhysicsWorld& physics, const Character& character, const Ragdoll& ragdoll, const rtm::vector4f pelvis) {
   // Under the pelvis, on the ground if there is ground within pelvisHeight below it, or else
   // pelvisHeight below it, in the air.
   const float pelvisY = rtm::vector_get_y(pelvis);
   float y = pelvisY - character.pelvisHeight;
   if (character.pelvisHeight > 0.0f) {
      const uint32_t mask = physics.GetCollisionLayers().GetCollisionMask(ragdoll.Layer);
      if (const std::optional<PhysicsHit> ground = physics.CastRay(pelvis, rtm::vector_set(0.0f, -1.0f, 0.0f), character.pelvisHeight, character.entity, mask)) {
         y = std::max<float>(y, rtm::vector_get_y(ground->point));
      }
   }
   Transform world = scene.ComputeWorldTransform(character.entity);
   world.Translation = rtm::vector_set(rtm::vector_get_x(pelvis), y, rtm::vector_get_z(pelvis));
   Transform& transform = scene.Get<Transform>(character.entity);
   transform = RelativeTransform(world, scene.ComputeParentWorldTransform(character.entity), transform);
}


const RagdollAsset*
RagdollSystem::FindRagdoll(const AssetId id) {
   return id.IsNull() ? nullptr : RequestRagdoll(id).Get();
}


const SkeletonAsset*
RagdollSystem::FindSkeleton(const AssetId id) {
   return id.IsNull() ? nullptr : RequestSkeleton(id).Get();
}


const RagdollDefinition*
RagdollSystem::FindDefinition(const Scene& scene, const Entity entity) {
   const Ragdoll* ragdoll = scene.IsValid(entity) ? scene.TryGet<Ragdoll>(entity) : nullptr;
   const RagdollAsset* asset = ragdoll == nullptr ? nullptr : FindRagdoll(ragdoll->Asset);
   return asset == nullptr ? nullptr : &asset->ragdoll;
}


uint32_t
RagdollSystem::GetBoneCount(const Scene& scene, const Entity entity) {
   const RagdollDefinition* definition = FindDefinition(scene, entity);
   return definition == nullptr ? 0 : static_cast<uint32_t>(definition->bones.size());
}


std::optional<uint32_t>
RagdollSystem::FindBone(const Scene& scene, const Entity entity, const std::string_view joint) {
   const RagdollDefinition* definition = FindDefinition(scene, entity);
   if (definition == nullptr) {
      return std::nullopt;
   }
   const auto found = std::ranges::find(definition->bones, joint, &RagdollBone::joint);
   return found == definition->bones.end() ? std::nullopt : std::optional(static_cast<uint32_t>(found - definition->bones.begin()));
}


const std::string*
RagdollSystem::GetBoneName(const Scene& scene, const Entity entity, const uint32_t bone) {
   const RagdollDefinition* definition = FindDefinition(scene, entity);
   return definition == nullptr || bone >= definition->bones.size() ? nullptr : &definition->bones[bone].joint;
}


RagdollSystem::Character&
RagdollSystem::GetCharacter(const Scene& scene, const Entity entity) {
   Character& character = m_Characters[scene.Get<const Id>(entity)];
   if (character.entity != entity) {
      character = Character{.entity = entity};
   }
   return character;
}


void
RagdollSystem::ApplyImpulse(const Scene& scene, const Entity entity, const uint32_t bone, const rtm::vector4f impulse, const std::optional<rtm::vector4f> point) {
   if (scene.IsValid(entity) && scene.Has<Ragdoll>(entity)) {
      GetCharacter(scene, entity).impulses.push_back({.impulse = impulse, .point = point, .bone = bone});
   }
}


void
RagdollSystem::ApplyAngularImpulse(const Scene& scene, const Entity entity, const uint32_t bone, const rtm::vector4f impulse) {
   if (scene.IsValid(entity) && scene.Has<Ragdoll>(entity)) {
      GetCharacter(scene, entity).impulses.push_back({.impulse = impulse, .bone = bone, .isAngular = true});
   }
}


void
RagdollSystem::ApplyBlast(Scene& scene, PhysicsWorld& physics, const RagdollBlast& blast) {
   PKZL_PROFILE_FUNCTION();
   if (!(blast.radius > 0.0f)) {
      return;
   }
   const rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);
   // Outwards from the centre, lifted, unit length; straight up from the centre itself.
   const auto findDirection = [&](const rtm::vector4f offset, const float distance) {
      const rtm::vector4f outwards = distance > 1e-4f ? rtm::vector_div(offset, rtm::vector_set(distance)) : up;
      return rtm::vector_normalize3(rtm::vector_add(outwards, rtm::vector_mul(up, blast.lift)), up);
   };

   // Bodies, at once: they are dynamic already, or never will be.
   std::vector<Entity>& entities = m_BlastEntities;
   physics.OverlapSphere(blast.center, blast.radius, entities, blast.layerMask);
   for (const Entity entity : entities) {
      if (!scene.IsValid(entity) || scene.Has<Ragdoll>(entity) || physics.GetBodyType(entity) != BodyType::Dynamic) {
         continue;
      }
      const rtm::vector4f offset = rtm::vector_sub(scene.ComputeWorldTransform(entity).Translation, blast.center);
      const float distance = rtm::vector_length3(offset);
      const float falloff = std::max(1.0f - distance / blast.radius, 0.0f);
      physics.ApplyImpulse(entity, rtm::vector_mul(findDirection(offset, distance), physics.GetMass(entity) * blast.speed * falloff));
   }

   // Ragdolls, once their bodies are dynamic (see ApplyPending).
   scene.Each<Ragdoll>([&](const Entity entity, Ragdoll& ragdoll) {
      if (ragdoll.Layer >= 32 || (blast.layerMask & (1u << ragdoll.Layer)) == 0) {
         return;
      }
      const auto isNear = [&](const rtm::vector4f position) {
         return rtm::vector_length3(rtm::vector_sub(position, blast.center)) < blast.radius;
      };
      Character& character = GetCharacter(scene, entity);
      const bool isReached = character.bones.empty() ? isNear(scene.ComputeWorldTransform(entity).Translation) : std::ranges::any_of(character.bones, isNear, &RagdollBonePose::position);
      if (!isReached) {
         return;
      }
      if (blast.isSwitchingOn) {
         ragdoll.IsSimulated = true;
      }
      character.blasts.push_back(blast);
   });
}


void
RagdollSystem::ApplyPending(PhysicsWorld& physics, const Character& character, const Id& id, const std::span<const PendingImpulse> impulses, const std::span<const RagdollBlast> blasts) {
   const RagdollDefinition& definition = *character.definition;
   const auto boneCount = static_cast<uint32_t>(definition.bones.size());
   for (const PendingImpulse& pending : impulses) {
      if (pending.bone >= boneCount) {
         continue;
      }
      if (pending.isAngular) {
         physics.ApplyRagdollAngularImpulse(character.entity, pending.bone, pending.impulse);
      } else if (pending.point) {
         physics.ApplyRagdollImpulse(character.entity, pending.bone, pending.impulse, *pending.point);
      } else {
         physics.ApplyRagdollImpulse(character.entity, pending.bone, pending.impulse);
      }
   }

   const rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);
   for (const RagdollBlast& blast : blasts) {
      for (uint32_t bone = 0; bone < boneCount; ++bone) {
         const std::optional<RagdollBonePose> pose = physics.GetRagdollBonePose(character.entity, bone);
         if (!pose) {
            continue;
         }
         const RagdollShape& shape = definition.bones[bone].shape;
         const rtm::vector4f centerOfMass = rtm::vector_add(pose->position, rtm::quat_mul_vector3(rtm::vector_mul(rtm::vector_load3(shape.center.data()), character.builtScale), pose->rotation));
         const rtm::vector4f offset = rtm::vector_sub(centerOfMass, blast.center);
         const float distance = rtm::vector_length3(offset);
         const float falloff = 1.0f - distance / blast.radius;
         if (falloff <= 0.0f) {
            continue;
         }
         const rtm::vector4f outwards = distance > 1e-4f ? rtm::vector_div(offset, rtm::vector_set(distance)) : up;
         const rtm::vector4f direction = rtm::vector_normalize3(rtm::vector_add(outwards, rtm::vector_mul(up, blast.lift)), up);
         const float mass = GetBoneMass(shape, character.builtScale);
         physics.ApplyRagdollImpulse(character.entity, bone, rtm::vector_mul(direction, mass * blast.speed * falloff));

         // Tipping away from the blast: about the horizontal axis at right angles to the push, the
         // turn that carries up towards the push's horizontal direction. Each bone's turn is
         // between 0.5 and 1.5 times the blast's spin.
         const rtm::vector4f horizontal = rtm::vector_set(rtm::vector_get_x(outwards), 0.0f, rtm::vector_get_z(outwards));
         if (rtm::vector_length_squared3(horizontal) < 1e-8f) {
            continue;
         }
         const rtm::vector4f axis = rtm::vector_normalize3(rtm::vector_cross3(up, horizontal));
         const float spin = blast.spin * falloff * (0.5f + HashToUnit(id.Value, bone));
         physics.ApplyRagdollAngularImpulse(character.entity, bone, rtm::vector_mul(axis, mass * GetGyrationSquared(shape, character.builtScale) * spin));
      }
   }
}


std::optional<RagdollFacing>
RagdollSystem::GetFacing(const PhysicsWorld& physics, const Entity entity) const {
   const std::optional<RagdollBonePose> pelvis = physics.GetRagdollBonePose(entity, 0);
   const auto character = std::ranges::find(m_Characters | std::views::values, entity, &Character::entity);
   if (!pelvis || character == (m_Characters | std::views::values).end()) {
      return std::nullopt;
   }
   const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_load3(&(*character).pelvisForward), pelvis->rotation);
   return rtm::vector_get_y(forward) >= 0.0f ? RagdollFacing::Up : RagdollFacing::Down;
}

}
