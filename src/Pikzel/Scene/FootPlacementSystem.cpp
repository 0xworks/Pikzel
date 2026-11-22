#include "Pikzel/Scene/FootPlacementSystem.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/ParallelFor.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/IKMath.h"
#include "Pikzel/IK/TwoBoneIK.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace Pikzel {

namespace {

// Feet are cheap to place, so many characters share a job.
constexpr std::size_t s_CharactersPerRange = 16;

const rtm::vector4f s_Up = rtm::vector_set(0.0f, 1.0f, 0.0f);


// Points and directions between world space and the skeleton's model space, through the skeleton
// entity's world transform (as CombineTransforms places a child: scaled, turned, then moved).
rtm::vector4f
ModelToWorldPoint(const Transform& skeletonWorld, const rtm::vector4f& point) {
   return rtm::vector_add(skeletonWorld.Translation, rtm::quat_mul_vector3(rtm::vector_mul(point, skeletonWorld.Scale), skeletonWorld.Rotation));
}


rtm::vector4f
WorldToModelVector(const Transform& skeletonWorld, const rtm::vector4f& vector) {
   return rtm::vector_div(rtm::quat_mul_vector3(vector, rtm::quat_conjugate(skeletonWorld.Rotation)), skeletonWorld.Scale);
}


rtm::vector4f
WorldToModelPoint(const Transform& skeletonWorld, const rtm::vector4f& point) {
   return WorldToModelVector(skeletonWorld, rtm::vector_sub(point, skeletonWorld.Translation));
}


// The fraction of the way to its target a value smoothed at speed (per second) moves in
// deltaTime: exponential smoothing, the same whatever the frame rate.
float
SmoothingFactor(const float speed, const float deltaTime) {
   return 1.0f - std::exp(-std::max(speed, 0.0f) * deltaTime);
}


// The rotation tilting up onto the ground's normal, no further than maxAngle.
rtm::quatf
FindTilt(const rtm::vector4f& normal, const float maxAngle) {
   const rtm::quatf tilt = ShortestArc(s_Up, normal);
   const float angle = rtm::quat_get_angle(tilt);
   if (angle <= maxAngle || angle < 1e-6f) {
      return tilt;
   }
   return rtm::quat_from_axis_angle(rtm::quat_get_axis(tilt), std::max(maxAngle, 0.0f));
}

}


FootPlacementSystem::FootPlacementSystem(JobPool& jobs)
: m_Jobs(jobs) {}


bool
FootPlacementSystem::Update(Scene& scene, AnimationSystem& animation, const PhysicsWorld& physics, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   ++m_UpdateCount;
   m_Characters.clear();

   // Gather (serial): resolve each character's legs and cast its rays, as physics queries are made
   // from one thread at a time.
   scene.Each<FootPlacement>([&](const Entity entity, FootPlacement& placement) {
      const Id id = scene.Get<const Id>(entity);
      placement.IsLeftGrounded = false;
      placement.IsRightGrounded = false;
      float weight = std::clamp(placement.Weight, 0.0f, 1.0f);
      if (const Ragdoll* ragdoll = scene.TryGet<const Ragdoll>(entity)) {
         // Whatever of the pose is the ragdoll's, physics placed.
         weight *= 1.0f - std::clamp(ragdoll->Weight, 0.0f, 1.0f);
      }
      if (weight <= 1e-4f) {
         return;
      }
      const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
      if (skeletonEntity.IsNull()) {
         if (m_Reported.insert(id).second) {
            PKZL_CORE_LOG_WARN("FootPlacement of entity {} has no skeleton to place: there is no SkeletonPose on its entity or below it", id);
         }
         return;
      }
      SkeletonPose& pose = scene.Get<SkeletonPose>(skeletonEntity);
      const SkeletonAsset* skeletonAsset = pose.PoseSkeleton.IsNull() ? nullptr : animation.FindSkeleton(pose.PoseSkeleton);
      if (skeletonAsset == nullptr || pose.ModelPose.size() != skeletonAsset->skeleton.GetJointCount()) {
         return;
      }
      const Skeleton& skeleton = skeletonAsset->skeleton;

      // The legs, resolved again when the skeleton or the joints named change. Each leg is a
      // two-bone chain ending at its ankle, as a Two-Bone IK node's is, rest bend axis and all.
      Legs& legs = m_Legs[id];
      if (legs.skeleton != pose.PoseSkeleton || legs.leftFoot != placement.LeftFoot || legs.rightFoot != placement.RightFoot || legs.pelvis != placement.Pelvis) {
         legs = {.skeleton = pose.PoseSkeleton, .leftFoot = placement.LeftFoot, .rightFoot = placement.RightFoot, .pelvis = placement.Pelvis};
         const std::array<AnimationIK, 2> iks = {AnimationIK{.joints = {placement.LeftFoot}}, AnimationIK{.joints = {placement.RightFoot}}};
         const std::vector<ResolvedIKChain> chains = ResolveIKChains(iks, skeleton);
         legs.chains = {chains[0], chains[1]};
         legs.pelvisJoint = skeleton.FindJoint(placement.Pelvis);
         std::string problem;
         for (const ResolvedIKChain& chain : legs.chains) {
            if (problem.empty() && !chain.problem.empty()) {
               problem = chain.problem;
            }
         }
         if (problem.empty() && !legs.pelvisJoint) {
            problem = std::format("The skeleton has no pelvis joint '{}'", placement.Pelvis);
         }
         if (problem.empty()) {
            for (const ResolvedIKChain& chain : legs.chains) {
               if (chain.joints[0] != *legs.pelvisJoint && !IsAncestor(skeleton.GetParents(), *legs.pelvisJoint, chain.joints[0])) {
                  problem = std::format("The pelvis '{}' is not above the leg ending at '{}'", placement.Pelvis, skeleton.GetJointNames()[chain.joints[2]]);
               }
            }
         }
         if (!problem.empty()) {
            legs.chains = {};
            if (m_Reported.insert(id).second) {
               PKZL_CORE_LOG_WARN("FootPlacement of entity {} places no feet on skeleton '{}': {}", id, skeletonAsset->name, problem);
            }
         }
      }
      legs.lastUpdate = m_UpdateCount;
      if (legs.chains[0].joints.empty()) {
         return;
      }

      Character character{.placement = &placement, .pose = &pose, .legs = &legs, .parents = skeleton.GetParents(), .skeletonWorld = scene.ComputeWorldTransform(skeletonEntity), .origin = scene.ComputeWorldTransform(entity).Translation, .weight = weight};
      const uint32_t layerMask = physics.GetCollisionLayers().GetCollisionMask(placement.Layer);
      for (std::size_t foot = 0; foot < 2; ++foot) {
         const rtm::vector4f ankle = ModelToWorldPoint(character.skeletonWorld, pose.ModelPose[legs.chains[foot].joints[2]].translation);
         // From RayHeight above the ankle down to RayDepth below the character's feet, not below
         // the ankle: a foot high in its swing (a run's back kick, over the steps below) must
         // still find the ground under it. A miss would send that foot, and the pelvis following
         // it, back to the flat for a frame, and the next hit back again: visible jerking.
         const float ankleHeight = rtm::vector_dot3(rtm::vector_sub(ankle, character.origin), s_Up);
         const float rayLength = std::max(placement.RayHeight, 0.0f) + std::max(ankleHeight + std::max(placement.RayDepth, 0.0f), 0.0f);
         FootPlacementRay& ray = legs.rays[foot];
         ray.origin = rtm::vector_add(ankle, rtm::vector_mul(s_Up, std::max(placement.RayHeight, 0.0f)));
         ray.end = rtm::vector_sub(ray.origin, rtm::vector_mul(s_Up, rayLength));
         ray.normal = s_Up;
         ray.hit.reset();
         character.normals[foot] = s_Up;
         // The character's own colliders (its CharacterController) are not ground.
         if (const std::optional<PhysicsHit> hit = physics.CastRay(ray.origin, rtm::vector_neg(s_Up), rayLength, entity, layerMask)) {
            ray.hit = hit->point;
            ray.normal = hit->normal;
            // The ground's height above the character's feet: how far the ankle moves.
            character.offsets[foot] = rtm::vector_dot3(rtm::vector_sub(hit->point, character.origin), s_Up);
            character.normals[foot] = hit->normal;
         }
      }
      placement.IsLeftGrounded = character.offsets[0].has_value();
      placement.IsRightGrounded = character.offsets[1].has_value();
      m_Characters.push_back(character);
   });

   // Solve (parallel): each character writes only its own FootPlacement and SkeletonPose.
   ParallelFor(m_Jobs, m_Characters.size(), s_CharactersPerRange, [&](const std::size_t begin, const std::size_t end) {
      PKZL_PROFILE_SCOPE("Place feet");
      for (std::size_t i = begin; i < end; ++i) {
         Solve(m_Characters[i], deltaTime);
      }
   });
   const bool isPlaced = !m_Characters.empty();
   m_Characters.clear();

   // Characters not seen this update are gone, or have no FootPlacement any more.
   std::erase_if(m_Legs, [&](const auto& legs) {
      return legs.second.lastUpdate != m_UpdateCount;
   });
   return isPlaced;
}


void
FootPlacementSystem::Solve(const Character& character, const float deltaTime) {
   FootPlacement& placement = *character.placement;
   const Legs& legs = *character.legs;
   std::vector<rtm::vqvf>& pose = character.pose->ModelPose;
   const Transform& skeletonWorld = character.skeletonWorld;
   const float weight = character.weight;

   // Smooth the offsets and normals towards what the rays found; a foot with no ground under it
   // goes back to where the animation has it.
   const float footFactor = SmoothingFactor(placement.FootSpeed, deltaTime);
   const std::array<float*, 2> offsets = {&placement.LeftOffset, &placement.RightOffset};
   const std::array<std::array<float, 3>*, 2> storedNormals = {&placement.LeftNormal, &placement.RightNormal};
   std::array<rtm::vector4f, 2> normals;
   for (std::size_t foot = 0; foot < 2; ++foot) {
      *offsets[foot] += (character.offsets[foot].value_or(0.0f) - *offsets[foot]) * footFactor;
      const rtm::vector4f previous = rtm::vector_load3(storedNormals[foot]->data());
      normals[foot] = rtm::vector_normalize3(rtm::vector_lerp(previous, character.normals[foot], footFactor), s_Up);
      rtm::vector_store3(normals[foot], storedNormals[foot]->data());
   }
   // The pelvis follows the lower foot down, so that its leg can reach (see FootPlacementSystem.h).
   const float lowest = std::min(character.offsets[0].value_or(0.0f), character.offsets[1].value_or(0.0f));
   const float pelvisTarget = std::clamp(lowest, -std::max(placement.MaxPelvisDrop, 0.0f), std::max(placement.MaxPelvisRaise, 0.0f));
   placement.PelvisOffset += (pelvisTarget - placement.PelvisOffset) * SmoothingFactor(placement.PelvisSpeed, deltaTime);

   // Where the animation put each ankle, before the pelvis moves it.
   std::array<rtm::vqvf, 2> animatedAnkles;
   for (std::size_t foot = 0; foot < 2; ++foot) {
      animatedAnkles[foot] = pose[legs.chains[foot].joints[2]];
   }

   // Lower the pelvis, and everything hanging from it, by its offset.
   const rtm::vector4f pelvisShift = WorldToModelVector(skeletonWorld, rtm::vector_mul(s_Up, placement.PelvisOffset * weight));
   const uint16_t pelvis = *legs.pelvisJoint;
   for (std::size_t joint = pelvis; joint < pose.size(); ++joint) {
      if (joint == pelvis || IsAncestor(character.parents, pelvis, static_cast<uint16_t>(joint))) {
         pose[joint].translation = rtm::vector_add(pose[joint].translation, pelvisShift);
      }
   }

   // Solve each leg in model space.
   for (std::size_t foot = 0; foot < 2; ++foot) {
      const ResolvedIKChain& chain = legs.chains[foot];
      // The ground's tilt, in world space, and the ankle's height above the sole: h above flat
      // ground is h / cos(tilt) above tilted ground, measured straight down.
      const rtm::quatf tilt = FindTilt(normals[foot], placement.MaxFootAngle);
      const rtm::vector4f animatedWorld = ModelToWorldPoint(skeletonWorld, animatedAnkles[foot].translation);
      const float height = rtm::vector_dot3(rtm::vector_sub(animatedWorld, character.origin), s_Up);
      const float lift = height > 0.0f ? height * (1.0f / std::cos(rtm::quat_get_angle(tilt)) - 1.0f) : 0.0f;
      const rtm::vector4f targetWorld = rtm::vector_add(animatedWorld, rtm::vector_mul(s_Up, (*offsets[foot] + lift) * weight));

      // The tilt in model space, R_model = R · tilt · R⁻¹ (RTM order: R applied first), applied
      // after the ankle's animated rotation, by weight.
      const rtm::quatf weightedTilt = rtm::quat_lerp(rtm::quat_identity(), tilt, weight);
      const rtm::quatf modelTilt = rtm::quat_mul(rtm::quat_mul(skeletonWorld.Rotation, weightedTilt), rtm::quat_conjugate(skeletonWorld.Rotation));

      const std::array<rtm::vqvf, 3> before = {pose[chain.joints[0]], pose[chain.joints[1]], pose[chain.joints[2]]};
      std::array<rtm::vqvf, 3> solved = before;
      SolveTwoBoneIK(solved, {
                                .target = WorldToModelPoint(skeletonWorld, targetWorld),
                                .targetRotation = rtm::quat_normalize(rtm::quat_mul(animatedAnkles[foot].rotation, modelTilt)),
                                .restBendAxis = chain.restBendAxis,
                             });
      ApplyChainToModelPose(character.parents, chain.joints, before, solved, pose);
   }
}


void
FootPlacementSystem::Clear() {
   m_Legs.clear();
   m_Reported.clear();
}


std::vector<FootPlacementRay>
FootPlacementSystem::Inspect(const Scene& scene, const Entity entity) const {
   if (entity.IsNull() || !scene.IsValid(entity)) {
      return {};
   }
   const auto found = m_Legs.find(scene.Get<const Id>(entity));
   if (found == m_Legs.end() || found->second.chains[0].joints.empty()) {
      return {};
   }
   return {found->second.rays.begin(), found->second.rays.end()};
}

}
