#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/IK/JointLimits.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/IKJointLimits.h"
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

// The highest frequency a powered joint's spring is given, in hertz, whatever load it carries: a
// share of the rate of the solver's sub-steps, 90 Hz at 240 of them a second. Box3D's soft
// constraints are stable one at a time, but a sub-step solves the joints of a chain one after
// another, and with springs much above this, each overcorrects for its neighbours and the whole
// upper body shakes (see "Powered ragdolls" in docs/Physics.md).
constexpr float s_MaxMuscleHertz = 0.375f * static_cast<float>(PhysicsWorld::SubStepCount) / PhysicsWorld::FixedDeltaTime;

// How fast a joint must be closing on a limit, in radians per second, for its soft limit to resist
// with all its friction (see FindJointFriction). Slow beside a limb in a fall, which swings at several
// radians per second, so the soft limit fades out only as the limb has all but stopped.
constexpr float s_FullFrictionSpeed = 1.0f;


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
// straight line from jointFriction, softLimitAngle from the nearest limit, to limitFriction at it,
// for a joint closing on that limit. margin is how far it is from it (see FindLimitMargin), and
// closingSpeed how fast that is shrinking, in radians per second.
//
// Friction resists turning either way, but a stretched ligament does not hold a limb out. So the
// rise is scaled by the closing speed, up to s_FullFrictionSpeed: none for a joint that is
// leaving its limit, or is at rest near it, such as a straight knee.
float
FindJointFriction(const RagdollDefinition& definition, const float margin, const float closingSpeed) {
   if (definition.softLimitAngle <= 0.0f) {
      return definition.jointFriction;
   }
   const float closeness = std::clamp(1.0f - margin / definition.softLimitAngle, 0.0f, 1.0f);
   const float speedShare = std::clamp(closingSpeed / s_FullFrictionSpeed, 0.0f, 1.0f);
   return definition.jointFriction + (definition.limitFriction - definition.jointFriction) * closeness * speedShare;
}


// A joint's spring target for the animated pose (bones, in world space, one per bone): the bone's
// animated rotation relative to its parent bone's, as a change from the bind pose in the bone's
// frame, as a relaxedRotation is. The relative rotation is bind * target, so target =
// inverse(bind) * relative. rtm::quat_mul applies its first argument first.
rtm::quatf
FindAnimatedTarget(const RagdollBinding& binding, const std::span<const RagdollBonePose> bones, const uint32_t bone) {
   const rtm::quatf relative = rtm::quat_mul(bones[bone].rotation, rtm::quat_conjugate(bones[binding.parents[bone]].rotation));
   return rtm::quat_normalize(rtm::quat_mul(relative, rtm::quat_conjugate(binding.bindRotations[bone])));
}


// The part of rotation that turns about axis (a unit vector), leaving out any swing of the axis
// itself: the rotation's vector part projected onto the axis. A half turn that only swings the axis
// has no such part.
rtm::quatf
FindTwist(const rtm::quatf rotation, const rtm::vector4f axis) {
   const float along = rtm::vector_dot3(rtm::quat_to_vector(rotation), axis);
   const float w = rtm::quat_get_w(rotation);
   if (along * along + w * w < 1e-12f) {
      return rtm::quat_identity();
   }
   return rtm::quat_normalize(rtm::vector_to_quat(rtm::vector_set_w(rtm::vector_mul(axis, along), w)));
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


// How strongly the muscles pull as a fall begins, as a share of muscleHertz.
float
GetFallStrength(const Ragdoll& ragdoll) {
   return ragdoll.IsKnockedDown ? ragdoll.KnockdownStrength : ragdoll.Strength;
}


// The engine makes the character fall, which gameplay had not asked for.
void
KnockDown(Ragdoll& ragdoll) {
   ragdoll.Mode = RagdollMode::Falling;
   ragdoll.IsKnockedDown = true;
}

}


RagdollBinding
BindRagdoll(const RagdollDefinition& definition, const Skeleton& skeleton) {
   CheckRagdollDefinition(definition);
   if (definition.bones.empty()) {
      throw std::invalid_argument("it has no bones");
   }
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
         binding.parents.push_back(RagdollBinding::NoBone);
         binding.bindRotations.push_back(rtm::quat_identity());
         continue;
      }
      // A checked definition declares each parent before its children.
      const auto parent = std::ranges::find(definition.bones, bone.parent, &RagdollBone::joint);
      const auto parentBone = static_cast<uint32_t>(parent - definition.bones.begin());
      binding.parents.push_back(parentBone);
      const uint16_t parentJoint = binding.joints[parentBone];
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


std::vector<rtm::vqvf>
MakeRelaxedPose(const RagdollDefinition& definition, const RagdollBinding& binding, const Skeleton& skeleton) {
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const std::span<const rtm::vqvf> restPose = skeleton.GetRestPose();
   std::vector<rtm::vqvf> model(skeleton.GetJointCount());
   // Parents come before their children, so each joint is placed on a parent already posed.
   for (size_t joint = 0; joint < model.size(); ++joint) {
      model[joint] = parents[joint] == NoParent ? restPose[joint] : rtm::vqv_mul(restPose[joint], model[parents[joint]]);
      const uint32_t bone = binding.jointBones[joint];
      if (bone == RagdollBinding::NoBone || binding.parents[bone] == RagdollBinding::NoBone) {
         continue;
      }
      const RagdollBone& definitionBone = definition.bones[bone];
      rtm::quatf relaxed = rtm::quat_normalize(rtm::quat_load(definitionBone.relaxedRotation.data()));
      if (definitionBone.constraint.type == RagdollJointType::Hinge) {
         relaxed = FindTwist(relaxed, rtm::vector_load3(definitionBone.constraint.axis.data()));
      }
      // The inverse of FindAnimatedTarget: parent * bind * relaxed. It is relative to the parent
      // bone, which may be several joints up. rtm::quat_mul applies its first argument first.
      const rtm::quatf parentRotation = model[binding.joints[binding.parents[bone]]].rotation;
      const rtm::quatf rotation = rtm::quat_normalize(rtm::quat_mul(rtm::quat_mul(relaxed, binding.bindRotations[bone]), parentRotation));
      model[joint] = rtm::vqv_set(rotation, model[joint].translation, model[joint].scale);
   }
   return model;
}


void
KeepRelaxedPose(const RagdollDefinition& previous, RagdollDefinition& definition) {
   for (RagdollBone& bone : definition.bones) {
      const auto old = std::ranges::find(previous.bones, bone.joint, &RagdollBone::joint);
      if (bone.parent.empty() || old == previous.bones.end() || old->parent.empty()) {
         continue;
      }
      // Relaxed rotations are measured from the bind pose, as the limits are, so the rest rotation
      // is none.
      const rtm::quatf relaxed = rtm::quat_normalize(rtm::quat_load(old->relaxedRotation.data()));
      const rtm::quatf clamped = ApplyJointLimit(MakeIKJointLimit(bone.constraint, rtm::quat_identity()), relaxed);
      rtm::quat_store(clamped, bone.relaxedRotation.data());
   }
}


std::vector<bool>
FindPoweredBones(const RagdollBinding& binding, const std::span<const float> jointWeights) {
   std::vector<bool> powered(binding.joints.size(), false);
   // Parents come before their children, so a parent's choice is made before its children look.
   for (size_t bone = 1; bone < powered.size(); ++bone) {
      const bool isMasked = jointWeights.empty() || jointWeights[binding.joints[bone]] > 0.0f;
      const uint32_t parent = binding.parents[bone];
      powered[bone] = isMasked || (parent != RagdollBinding::NoBone && powered[parent]);
   }
   return powered;
}


float
GetMuscleHertz(const RagdollDefinition& definition, const uint32_t bone, const float strength) {
   return definition.muscleHertz * std::max(definition.bones[bone].muscleStrength * strength, 0.0f);
}


std::vector<float>
FindMuscleLoadFactors(const RagdollDefinition& definition, const RagdollBinding& binding, const std::span<const RagdollBonePose> bones, const float scale) {
   const size_t count = definition.bones.size();
   std::vector<float> factors(count, 1.0f);
   if (bones.size() != count || binding.parents.size() != count) {
      return factors;
   }
   // Each bone as a point mass at its centre of mass, plus its own inertia about that centre: the
   // parallel axis theorem, with the rough scalar inertia a blast uses (GetGyrationSquared).
   std::vector<float> masses(count);
   std::vector<float> ownInertias(count);
   std::vector<rtm::vector4f> centers(count);
   for (size_t bone = 0; bone < count; ++bone) {
      const RagdollShape& shape = definition.bones[bone].shape;
      masses[bone] = GetBoneMass(shape, scale);
      ownInertias[bone] = masses[bone] * GetGyrationSquared(shape, scale);
      const rtm::vector4f center = rtm::vector_mul(rtm::vector_load3(shape.center.data()), scale);
      centers[bone] = rtm::vector_add(bones[bone].position, rtm::quat_mul_vector3(center, bones[bone].rotation));
   }
   constexpr float minInertia = 1e-9f;
   for (size_t joint = 1; joint < count; ++joint) {
      if (ownInertias[joint] < minInertia) {
         continue;
      }
      float load = 0.0f;
      for (size_t bone = 0; bone < count; ++bone) {
         // Whether bone hangs from joint: joint is bone or one of its ancestors.
         uint32_t ancestor = static_cast<uint32_t>(bone);
         while (ancestor != RagdollBinding::NoBone && ancestor != joint) {
            ancestor = binding.parents[ancestor];
         }
         if (ancestor == joint) {
            const float distanceSquared = rtm::vector_length_squared3(rtm::vector_sub(centers[bone], bones[joint].position));
            load += ownInertias[bone] + masses[bone] * distanceSquared;
         }
      }
      factors[joint] = std::sqrt(load / ownInertias[joint]);
   }
   return factors;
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
      if (!ragdoll.PoweredMask.IsNull()) {
         auto [slot, isNew] = m_Masks.try_emplace(ragdoll.PoweredMask);
         if (isNew) {
            slot->second = m_Assets.Load<BoneMaskAsset>(ragdoll.PoweredMask);
         }
         Wait(slot->second);
      }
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
      m_Masks.erase(id);
      std::erase_if(m_Bindings, [&](const auto& entry) {
         return entry.first.first == id || entry.first.second == id;
      });
      std::erase_if(m_ResolvedMasks, [&](const auto& entry) {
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
   m_ResolvedMasks.clear();
   m_Ragdolls.clear();
   m_Skeletons.clear();
   m_Masks.clear();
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


const std::vector<float>*
RagdollSystem::FindMaskWeights(const AssetId maskId, const AssetId skeletonId, const Skeleton& skeleton) {
   static const std::vector<float> everyBone;
   if (maskId.IsNull()) {
      return &everyBone;
   }
   auto [handle, isNewHandle] = m_Masks.try_emplace(maskId);
   if (isNewHandle) {
      handle->second = m_Assets.Load<BoneMaskAsset>(maskId);
   }
   const BoneMaskAsset* mask = handle->second.Get();
   if (mask == nullptr) {
      return nullptr;
   }
   const auto [slot, isNew] = m_ResolvedMasks.try_emplace(std::pair(maskId, skeletonId));
   if (isNew) {
      slot->second.weights.resize(skeleton.GetJointCount());
      const std::vector<std::string> missing = ResolveBoneMask(mask->mask, skeleton, slot->second.weights);
      if (!missing.empty()) {
         PKZL_CORE_LOG_WARN("Bone mask '{}' names {} joints the skeleton does not have, such as '{}', which its powered ragdolls leave out", mask->name, missing.size(), missing.front());
      }
   }
   return &slot->second.weights;
}


void
RagdollSystem::Release(PhysicsWorld& physics, Character& character) {
   physics.DestroyRagdoll(character.entity);
   if (character.isFalling) {
      physics.SetCharacterSuspended(character.entity, false);
   }
   const Entity entity = character.entity;
   const uint64_t lastUpdate = character.lastUpdate;
   character = Character{.entity = entity, .lastUpdate = lastUpdate};
}


void
RagdollSystem::Build(const Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, const bool isKinematic, const float scale, const float poseLeadTime) {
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
   physics.CreateRagdoll(character.entity, definition, placements, {.layer = ragdoll.Layer, .scale = scale, .isKinematic = isKinematic, .poseLeadTime = poseLeadTime});
   character.builtLayer = ragdoll.Layer;
   character.builtScale = scale;
   // The character's forward, carried into the pelvis's frame, for GetFacing.
   const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), scene.ComputeWorldTransform(character.entity).Rotation);
   rtm::vector_store3(rtm::quat_mul_vector3(forward, rtm::quat_conjugate(character.bones[0].rotation)), &character.pelvisForward);
}


void
RagdollSystem::StartFalling(Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, const std::span<const rtm::vqvf> modelPose, const float scale, const float poseLeadTime) {
   ModelToLocal(*character.skeleton, modelPose, character.takeoverPose);
   const Transform characterWorld = scene.ComputeWorldTransform(character.entity);
   character.pelvisHeight = std::max<float>(rtm::vector_get_y(character.bones[0].position) - rtm::vector_get_y(characterWorld.Translation), 0.0f);
   // Kinematic bones following the pose, or a powered ragdoll's mix of kinematic and dynamic
   // bones, carry on with the velocities they have.
   if (physics.HasRagdoll(character.entity)) {
      physics.SetRagdollKinematic(character.entity, false);
      const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), characterWorld.Rotation);
      rtm::vector_store3(rtm::quat_mul_vector3(forward, rtm::quat_conjugate(character.bones[0].rotation)), &character.pelvisForward);
   } else {
      Build(scene, physics, character, ragdoll, false, scale, poseLeadTime);
   }
   physics.SetCharacterSuspended(character.entity, true);
   character.isFalling = true;
   character.isPowered = false;
   character.isWholeBody = true;
   character.tone = GetFallStrength(ragdoll) > 0.0f && ragdoll.FadeTime > 0.0f ? 1.0f : 0.0f;
   character.limitMargins.clear();
   // The loads the relaxed springs are scaled for, in the rest pose, limbs straight.
   const std::span<const rtm::vqvf> restPose = character.skeleton->GetModelRestPose();
   std::vector<RagdollBonePose> restBones;
   for (const uint16_t joint : character.binding->joints) {
      restBones.push_back(ToBonePose(restPose[joint], Transform{.Scale = rtm::vector_set(scale)}));
   }
   character.relaxedLoadFactors = FindMuscleLoadFactors(*character.definition, *character.binding, restBones, scale);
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
      // Taken now, so that whatever stops this update early (the ragdoll released, or animated)
      // drops them, as ApplyImpulse promises.
      const std::vector<PendingImpulse> impulses = std::exchange(character.impulses, {});
      const std::vector<RagdollBlast> blasts = std::exchange(character.blasts, {});
      const std::vector<rtm::vqvf> earlierPose = std::exchange(character.earlierPose, {});
      const float earlierTime = character.earlierTime;
      // Anything missing leaves the character without a ragdoll, and the pose to animation.
      const auto release = [&] {
         Release(physics, character);
         ragdoll.Weight = 0.0f;
         ragdoll.Recovery = 1.0f;
         ragdoll.Deviation = 0.0f;
         ragdoll.Tone = 0.0f;
         ragdoll.IsKnockedDown = false;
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

      // Find where the animated pose has the bones. Velocities are measured from the last frame
      // that took a physics step (see "Powered"), so previousBones is only replaced after such a
      // frame. While paused, nothing moves on.
      const Transform skeletonWorld = scene.ComputeWorldTransform(skeletonEntity);
      const float scale = GetUniformScale(skeletonWorld.Scale);
      constexpr float minScale = 1e-6f;
      if (scale < minScale) {
         release();
         return;
      }
      const bool isAfterStep = character.hasStepped && deltaTime > 0.0f;
      if (deltaTime > 0.0f) {
         if (character.hasStepped || character.previousBones.size() != character.bones.size()) {
            std::swap(character.previousBones, character.bones);
            character.bonesDeltaTime = 0.0f;
         }
         character.bonesDeltaTime += deltaTime;
         character.hasStepped = physics.IsStepDue(deltaTime);
      }
      character.bones.resize(binding.joints.size());
      for (size_t i = 0; i < binding.joints.size(); ++i) {
         character.bones[i] = ToBonePose(pose.ModelPose[binding.joints[i]], skeletonWorld);
      }

      // A falling ragdoll whose bodies are gone (destroyed by gameplay, say) is built again.
      if (character.isFalling && !physics.HasRagdoll(entity)) {
         Build(scene, physics, character, ragdoll, false, scale);
      }

      // Gameplay has got the character up, or never let it fall.
      if (ragdoll.Mode != RagdollMode::Falling) {
         ragdoll.IsKnockedDown = false;
      }
      // Losing balance: a powered character knocked too far from the animation falls (see "Powered").
      if (character.isPowered && ragdoll.Mode != RagdollMode::Falling && ragdoll.KnockdownDistance > 0.0f && character.deviation > ragdoll.KnockdownDistance) {
         KnockDown(ragdoll);
      }

      if (ragdoll.Mode == RagdollMode::Falling && !character.isFalling) {
         const bool isStartingMoving = earlierPose.size() == pose.ModelPose.size();
         if (isStartingMoving) {
            // Build new bodies. StartFalling finds their velocities from previousBones, so put the
            // earlier pose there.
            physics.DestroyRagdoll(entity);
            character.previousBones.resize(binding.joints.size());
            for (size_t i = 0; i < binding.joints.size(); ++i) {
               character.previousBones[i] = ToBonePose(earlierPose[binding.joints[i]], skeletonWorld);
            }
            character.bonesDeltaTime = earlierTime;
         }
         StartFalling(scene, physics, character, ragdoll, pose.ModelPose, scale, isStartingMoving ? deltaTime : 0.0f);
      } else if (ragdoll.Mode != RagdollMode::Falling && character.isFalling) {
         physics.SetCharacterSuspended(entity, false);
         if (CharacterController* controller = scene.TryGet<CharacterController>(entity)) {
            controller->VerticalSpeed = 0.0f;
         }
         if (ragdoll.IsKinematicWhenAnimated) {
            physics.SetRagdollKinematic(entity, true);
         } else {
            physics.DestroyRagdoll(entity);
            character.previousBones.clear();
         }
         character.isFalling = false;
         character.blendOutTime = ragdoll.BlendOutTime;
         // Never written, as when it fell and got up before a step: there is nothing to blend from.
         if (character.ragdollPose.size() != pose.ModelPose.size()) {
            character.weight = 0.0f;
         }
      }

      if (!character.isFalling) {
         // Powered only once fully animated, not while blending out of a fall (see "Powered"), and
         // then until the mode changes.
         const bool isPowered = ragdoll.Mode == RagdollMode::Powered && (character.isPowered || character.weight <= 0.0f);
         if (character.isPowered && !isPowered) {
            physics.SetRagdollKinematic(entity, true);
            character.isPowered = false;
            character.blendOutTime = ragdoll.BlendInTime;
            if (character.ragdollPose.size() != pose.ModelPose.size()) {
               character.weight = 0.0f;
            }
         }
         // Settings that change how the bodies are built take a rebuild, while animated. In a
         // fall, the bodies are kept as they are.
         const bool needsBodies = ragdoll.IsKinematicWhenAnimated || isPowered;
         if (physics.HasRagdoll(entity) && (!needsBodies || character.builtLayer != ragdoll.Layer || character.builtScale != scale)) {
            physics.DestroyRagdoll(entity);
            if (!needsBodies) {
               // Forget where the bones were. The character may be moved before its bodies are
               // built again, and that move must not count as speed.
               character.previousBones.clear();
            }
         }
         if (needsBodies) {
            if (physics.HasRagdoll(entity)) {
               physics.SetRagdollTargets(entity, character.bones);
            } else {
               Build(scene, physics, character, ragdoll, true, scale);
            }
         }
         if (isPowered) {
            if (!character.isPowered) {
               character.recovery = 1.0f;
               character.deviation = 0.0f;
               character.animatedVelocities.clear();
               character.poweredBones.clear();
               character.isWholeBody = false;
            }
            character.isPowered = true;
            if (UpdatePowered(physics, character, ragdoll, !impulses.empty() || !blasts.empty(), deltaTime)) {
               ApplyPending(physics, character, id, impulses, blasts);
            }
         } else {
            character.recovery = 1.0f;
            character.deviation = 0.0f;
         }
         ragdoll.Recovery = character.recovery;
         ragdoll.Deviation = character.deviation;
         ragdoll.Tone = 0.0f;
         return;
      }

      // Falling: for the coming steps, each joint's muscles while they last, or else the relaxed
      // spring and soft limits (see "Falling").
      const float fallStrength = std::clamp(GetFallStrength(ragdoll), 0.0f, 1.0f) * character.tone;
      std::vector<float> loadFactors;
      if (fallStrength > 0.0f) {
         // The load each joint carries as the body lies now, not as the animation has it: the two
         // part as it falls.
         m_Simulated.resize(binding.joints.size());
         for (uint32_t bone = 0; bone < binding.joints.size(); ++bone) {
            m_Simulated[bone] = physics.GetRagdollBonePose(entity, bone).value_or(character.bones[bone]);
         }
         loadFactors = FindMuscleLoadFactors(definition, binding, m_Simulated, character.builtScale);
      }
      // How fast each joint is closing on its nearest limit, for the soft limits: measured
      // between frames that took a physics step, as joints turn only in those.
      const bool isFirstMeasure = character.limitMargins.size() != definition.bones.size();
      if (isFirstMeasure) {
         character.limitMargins.assign(definition.bones.size(), 0.0f);
         character.closingSpeeds.assign(definition.bones.size(), 0.0f);
      }
      const float marginsDeltaTime = std::max(character.marginsDeltaTime, PhysicsWorld::FixedDeltaTime);
      for (uint32_t bone = 1; bone < definition.bones.size() && (isAfterStep || isFirstMeasure); ++bone) {
         if (const std::optional<RagdollJointAngles> angles = physics.GetRagdollJointAngles(entity, bone)) {
            const float margin = FindLimitMargin(definition.bones[bone].constraint, *angles);
            character.closingSpeeds[bone] = isFirstMeasure ? 0.0f : (character.limitMargins[bone] - margin) / marginsDeltaTime;
            character.limitMargins[bone] = margin;
         }
      }
      character.marginsDeltaTime = isAfterStep || isFirstMeasure ? deltaTime : character.marginsDeltaTime + deltaTime;

      for (uint32_t bone = 1; bone < definition.bones.size(); ++bone) {
         const RagdollBone& definitionBone = definition.bones[bone];
         // Scaled for the load the joint carries, as the muscles are, or it would be far too weak to
         // move a limb.
         const float relaxedLoadFactor = character.relaxedLoadFactors[bone];
         const float relaxedHertz = std::min(definition.relaxedHertz * relaxedLoadFactor, s_MaxMuscleHertz);
         // The muscles have the joint while their fading spring is stiffer than the relaxed one, so
         // that the hand-over from one to the other comes where the two are alike, rather than when
         // tone reaches 0.
         const float muscleHertz = fallStrength > 0.0f ? GetMuscleHertz(definition, bone, fallStrength) * loadFactors[bone] : 0.0f;
         if (muscleHertz > relaxedHertz) {
            physics.SetRagdollJointSpring(entity, bone, muscleHertz, definition.muscleDampingRatio * loadFactors[bone]);
            physics.SetRagdollJointTarget(entity, bone, FindAnimatedTarget(binding, character.bones, bone));
            // No friction, as for a powered joint: it would hold the joint against its spring.
            physics.SetRagdollJointFriction(entity, bone, 0.0f);
            continue;
         }
         physics.SetRagdollJointSpring(entity, bone, relaxedHertz, definition.relaxedDampingRatio * relaxedLoadFactor);
         physics.SetRagdollJointTarget(entity, bone, rtm::quat_load(definitionBone.relaxedRotation.data()));
         physics.SetRagdollJointFriction(entity, bone, FindJointFriction(definition, character.limitMargins[bone], character.closingSpeeds[bone]));
      }
      ragdoll.Tone = character.tone;
      character.tone = AdvanceWeight(character.tone, deltaTime, ragdoll.FadeTime, false);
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
RagdollSystem::UpdatePowered(PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, const bool isHit, const float deltaTime) {
   const RagdollDefinition& definition = *character.definition;
   const RagdollBinding& binding = *character.binding;
   const std::vector<float>* weights = FindMaskWeights(ragdoll.PoweredMask, character.skeletonId, *character.skeleton);
   if (weights == nullptr) {
      return false;
   }
   character.poweredBones = FindPoweredBones(binding, *weights);

   // The hit reaction: strength climbs back towards full, unless a hit knocks it down again now.
   character.recovery = AdvanceWeight(character.recovery, deltaTime, ragdoll.RecoveryTime, true);
   if (isHit) {
      character.recovery = std::min(character.recovery, std::clamp(ragdoll.HitStrength, 0.0f, 1.0f));
   }
   const float strength = std::clamp(ragdoll.Strength, 0.0f, 1.0f) * character.recovery;
   const std::vector<float> loadFactors = FindMuscleLoadFactors(definition, binding, character.bones, character.builtScale);

   physics.SetRagdollBoneKinematic(character.entity, 0, true);
   std::vector<bool> isNewlyDynamic(definition.bones.size(), false);
   for (uint32_t bone = 1; bone < definition.bones.size(); ++bone) {
      const bool isSimulated = character.poweredBones[bone];
      isNewlyDynamic[bone] = isSimulated && physics.IsRagdollBoneKinematic(character.entity, bone);
      physics.SetRagdollBoneKinematic(character.entity, bone, !isSimulated);
      if (!isSimulated) {
         continue;
      }
      const rtm::quatf target = FindAnimatedTarget(binding, character.bones, bone);
      // Scaled for the load the joint carries, so that the spring holds the bones below it, not
      // only its own (see "Powered"). The damping ratio is scaled by the same factor: Box3D damps
      // by the bone's own inertia too, so a frequency raised by the factor alone would leave the
      // load damped by only 1 / factor of the ratio asked for, and it would bob.
      const float loadFactor = loadFactors[bone];
      const float hertz = std::min(GetMuscleHertz(definition, bone, strength) * loadFactor, s_MaxMuscleHertz);
      physics.SetRagdollJointSpring(character.entity, bone, hertz, definition.muscleDampingRatio * loadFactor);
      physics.SetRagdollJointTarget(character.entity, bone, target);
      // No friction, and so no soft limits: friction resists all motion, the animation's too, and
      // a joint the animation holds near its limit would be all but locked. The spring's damping
      // does friction's work here.
      physics.SetRagdollJointFriction(character.entity, bone, 0.0f);
   }
   CarryWithAnimation(physics, character, isNewlyDynamic, deltaTime);
   return true;
}


void
RagdollSystem::CarryWithAnimation(PhysicsWorld& physics, Character& character, const std::vector<bool>& isNewlyDynamic, const float deltaTime) {
   // Paused, or no earlier pose to tell the animation's velocity from: nothing to carry yet.
   if (deltaTime <= 0.0f || character.bonesDeltaTime <= 0.0f || character.previousBones.size() != character.bones.size()) {
      return;
   }
   const RagdollDefinition& definition = *character.definition;
   std::vector<BoneVelocity> velocities(character.bones.size());
   for (size_t bone = 0; bone < velocities.size(); ++bone) {
      const rtm::vector4f centerOfMass = rtm::vector_mul(rtm::vector_load3(definition.bones[bone].shape.center.data()), character.builtScale);
      RagdollBonePlacement placement;
      FindVelocities(character.previousBones[bone], character.bones[bone], character.bonesDeltaTime, centerOfMass, placement);
      velocities[bone] = {.linear = placement.linearVelocity, .angular = placement.angularVelocity};
   }
   const bool hasAnimatedVelocities = character.animatedVelocities.size() == velocities.size();
   if (!hasAnimatedVelocities) {
      character.animatedVelocities = velocities;
   }
   for (uint32_t bone = 1; bone < velocities.size(); ++bone) {
      if (!character.poweredBones[bone]) {
         continue;
      }
      // A body made dynamic this frame starts at the animation's velocity now. The velocity it
      // has from following the animation kinematically is the last frame's (or none, if just
      // built), and a character that changes course as it is powered, recoiling from a wall,
      // say, would leave it carrying on the old way, cancelling whatever pushes it the new way.
      if (isNewlyDynamic[bone]) {
         physics.SetRagdollVelocity(character.entity, bone, velocities[bone].linear, velocities[bone].angular);
         character.animatedVelocities[bone] = velocities[bone];
      } else if (hasAnimatedVelocities && character.hasStepped) {
         // Wait for a frame that takes a step: the change in velocity is measured from one step to
         // the next.
         const rtm::vector4f linearChange = rtm::vector_sub(velocities[bone].linear, character.animatedVelocities[bone].linear);
         const rtm::vector4f angularChange = rtm::vector_sub(velocities[bone].angular, character.animatedVelocities[bone].angular);
         const rtm::vector4f linear = rtm::vector_add(physics.GetRagdollLinearVelocity(character.entity, bone), linearChange);
         const rtm::vector4f angular = rtm::vector_add(physics.GetRagdollAngularVelocity(character.entity, bone), angularChange);
         physics.SetRagdollVelocity(character.entity, bone, linear, angular);
         character.animatedVelocities[bone] = velocities[bone];
      }
   }
}


void
RagdollSystem::WritePoweredPose(const Scene& scene, const PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, SkeletonPose& pose, const float deltaTime) {
   const Skeleton& skeleton = *character.skeleton;
   const RagdollDefinition& definition = *character.definition;
   const RagdollBinding& binding = *character.binding;
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const Transform skeletonWorld = scene.ComputeWorldTransform(character.skeletonEntity);
   const auto isSimulatedJoint = [&](const size_t joint) {
      const uint32_t bone = binding.jointBones[joint];
      return bone != RagdollBinding::NoBone && bone < character.poweredBones.size() && character.poweredBones[bone];
   };

   // The ragdoll's pose in model space: simulated bones where their bodies are, the rest as the
   // animation has them relative to their parents.
   ModelToLocal(skeleton, pose.ModelPose, m_AnimatedPose);
   m_Model.resize(pose.ModelPose.size());
   float deviation = 0.0f;
   for (size_t joint = 0; joint < m_Model.size(); ++joint) {
      if (isSimulatedJoint(joint)) {
         const uint32_t bone = binding.jointBones[joint];
         const RagdollBonePose body = *physics.GetRagdollBonePose(character.entity, bone);
         m_Model[joint] = FromBonePose(body, pose.ModelPose[joint], skeletonWorld);
         // Measured at the centre of mass: a bone's joint may be held to an animated parent, and
         // not move however far the bone turns about it.
         const rtm::vector4f center = rtm::vector_mul(rtm::vector_load3(definition.bones[bone].shape.center.data()), character.builtScale);
         const rtm::vector4f simulated = rtm::vector_add(body.position, rtm::quat_mul_vector3(center, body.rotation));
         const rtm::vector4f animated = rtm::vector_add(character.bones[bone].position, rtm::quat_mul_vector3(center, character.bones[bone].rotation));
         deviation = std::max<float>(deviation, rtm::vector_length3(rtm::vector_sub(simulated, animated)));
      } else if (parents[joint] == NoParent) {
         m_Model[joint] = pose.ModelPose[joint];
      } else {
         m_Model[joint] = rtm::vqv_mul(m_AnimatedPose[joint], m_Model[parents[joint]]);
      }
   }
   character.deviation = deviation;

   // Joint-local, with each simulated joint's translation and scale relative to its parent kept
   // from the animation, so that it stays joined to its parent as drawn (see "Powered").
   ModelToLocal(skeleton, m_Model, character.ragdollPose);
   for (size_t joint = 0; joint < m_Model.size(); ++joint) {
      if (isSimulatedJoint(joint)) {
         character.ragdollPose[joint] = rtm::vqv_set(character.ragdollPose[joint].rotation, m_AnimatedPose[joint].translation, m_AnimatedPose[joint].scale);
      }
   }

   character.weight = AdvanceWeight(character.weight, deltaTime, ragdoll.BlendInTime, true);
   if (character.weight >= 1.0f) {
      LocalToModel(skeleton, character.ragdollPose, pose.ModelPose);
   } else {
      BlendIntoPose(skeleton, pose, character.ragdollPose, character.weight);
   }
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

      if (character.isFalling && physics.HasRagdoll(character.entity)) {
         m_Simulated.resize(binding.joints.size());
         for (uint32_t bone = 0; bone < binding.joints.size(); ++bone) {
            m_Simulated[bone] = *physics.GetRagdollBonePose(character.entity, bone);
         }
         FollowPelvis(scene, physics, character, *ragdoll, m_Simulated[0].position);

         // While its muscles last, a falling character still moves the joints that have no body,
         // such as the fingers, as the animation does. Once they are spent, those stay as they are.
         if (ragdoll->Tone > 0.0f) {
            ModelToLocal(skeleton, pose->ModelPose, character.takeoverPose);
         }

         // The ragdoll's pose: joints with bodies where their bodies are, and the others as they
         // were, relative to their parents, when the fall started or the muscles were spent.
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
      } else if (character.isPowered && physics.HasRagdoll(character.entity)) {
         WritePoweredPose(scene, physics, character, *ragdoll, *pose, deltaTime);
         ragdoll->Deviation = character.deviation;
         isPoseChanged = true;
      } else if (!character.isFalling && character.weight > 0.0f) {
         character.weight = AdvanceWeight(character.weight, deltaTime, character.blendOutTime, false);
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
   // Under the pelvis (less FollowOffset, turned with the character), on the ground if there is
   // ground within pelvisHeight below the pelvis, or else pelvisHeight below it, in the air.
   const float pelvisY = rtm::vector_get_y(pelvis);
   float y = pelvisY - character.pelvisHeight;
   if (character.pelvisHeight > 0.0f) {
      const uint32_t mask = physics.GetCollisionLayers().GetCollisionMask(ragdoll.Layer);
      if (const std::optional<PhysicsHit> ground = physics.CastRay(pelvis, rtm::vector_set(0.0f, -1.0f, 0.0f), character.pelvisHeight, character.entity, mask)) {
         y = std::max<float>(y, rtm::vector_get_y(ground->point));
      }
   }
   Transform world = scene.ComputeWorldTransform(character.entity);
   const rtm::vector4f offset = rtm::quat_mul_vector3(rtm::vector_set(rtm::vector_get_x(ragdoll.FollowOffset), 0.0f, rtm::vector_get_z(ragdoll.FollowOffset)), world.Rotation);
   world.Translation = rtm::vector_set(rtm::vector_get_x(pelvis) - rtm::vector_get_x(offset), y, rtm::vector_get_z(pelvis) - rtm::vector_get_z(offset));
   Transform& transform = scene.Get<Transform>(character.entity);
   transform = RelativeTransform(world, scene.ComputeParentWorldTransform(character.entity), transform);
}


float
RagdollSystem::GetJointWeight(const Id character, const std::string_view joint) const {
   const auto found = m_Characters.find(character);
   if (found == m_Characters.end() || found->second.weight <= 0.0f) {
      return 0.0f;
   }
   const Character& state = found->second;
   if (state.isWholeBody) {
      return state.weight;
   }
   if (state.skeleton == nullptr || state.binding == nullptr) {
      return 0.0f;
   }
   const std::optional<uint16_t> index = state.skeleton->FindJoint(joint);
   if (!index) {
      return 0.0f;
   }
   // A joint without a body rides on the nearest one above it that has one. That one's own choice
   // is enough, as every bone below a simulated one is simulated (see FindPoweredBones).
   const std::span<const uint16_t> parents = state.skeleton->GetParents();
   for (uint16_t ancestor = *index; ancestor != NoParent; ancestor = parents[ancestor]) {
      if (const uint32_t bone = state.binding->jointBones[ancestor]; bone != RagdollBinding::NoBone) {
         return bone < state.poweredBones.size() && state.poweredBones[bone] ? state.weight : 0.0f;
      }
   }
   return 0.0f;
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


bool
RagdollSystem::StartMoving(Scene& scene, const Entity entity, const std::span<const rtm::vqvf> earlierPose, const float elapsed) {
   if (!std::isfinite(elapsed) || elapsed <= 0.0f || !scene.IsValid(entity) || !scene.Has<Ragdoll>(entity)) {
      return false;
   }
   const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
   if (skeletonEntity.IsNull() || earlierPose.empty() || earlierPose.size() != scene.Get<SkeletonPose>(skeletonEntity).ModelPose.size()) {
      return false;
   }
   Character& character = GetCharacter(scene, entity);
   character.earlierPose.assign(earlierPose.begin(), earlierPose.end());
   character.earlierTime = elapsed;
   Ragdoll& ragdoll = scene.Get<Ragdoll>(entity);
   ragdoll.Mode = RagdollMode::Falling;
   // A blast earlier in the frame may have knocked it down, but this fall is gameplay's own.
   if (!character.isFalling) {
      ragdoll.IsKnockedDown = false;
   }
   return true;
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
      if (blast.isSwitchingOn && ragdoll.Mode != RagdollMode::Falling) {
         KnockDown(ragdoll);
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
