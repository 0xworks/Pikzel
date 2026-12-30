#include "Pikzel/Scene/FootPlacementSystem.h"
#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/ParallelFor.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/IK/Fabrik.h"
#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/IKMath.h"
#include "Pikzel/IK/TwoBoneIK.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>

namespace Pikzel {

namespace {

// Feet are cheap to place, so many characters share a job.
constexpr std::size_t s_CharactersPerRange = 16;

// Added to the diagonal of the slope fit's normal equations, in square metres (see "The body" in
// FootPlacementSystem.h): small enough to change no real slope measurably, large enough to make a
// singular system (one or two girdles) solvable.
constexpr double s_Ridge = 1e-6;

// The values of a leg's plant curve that plant its foot and let it go (see "Planted feet" in
// FootPlacementSystem.h).
constexpr float s_PlantThreshold = 0.8f;
constexpr float s_ReleaseThreshold = 0.7f;

const rtm::vector4f s_XAxis = rtm::vector_set(1.0f, 0.0f, 0.0f);
const rtm::vector4f s_YAxis = rtm::vector_set(0.0f, 1.0f, 0.0f);
const rtm::vector4f s_ZAxis = rtm::vector_set(0.0f, 0.0f, 1.0f);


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


// A world space rotation as the same rotation in the skeleton's model space: R_model = R · T · R⁻¹
// (RTM order: R applied first), to be applied after a model space rotation.
rtm::quatf
WorldToModelRotation(const Transform& skeletonWorld, const rtm::quatf& rotation) {
   return rtm::quat_normalize(rtm::quat_mul(rtm::quat_mul(skeletonWorld.Rotation, rotation), rtm::quat_conjugate(skeletonWorld.Rotation)));
}


// The up of a skeleton's rest pose, in model space: the axis nearest the character's up. Rigs are
// Y up or Z up, the skeleton's entity turning the latter upright. Taking the nearest axis tells
// that turn from a lean that gameplay gives the skeleton, which must not change its rest pose.
rtm::vector4f
FindRestUp(const Transform& skeletonWorld, const rtm::vector4f& up) {
   const rtm::vector4f modelUp = rtm::quat_mul_vector3(up, rtm::quat_conjugate(skeletonWorld.Rotation));
   const float x = rtm::vector_get_x(modelUp);
   const float y = rtm::vector_get_y(modelUp);
   const float z = rtm::vector_get_z(modelUp);
   if (std::abs(y) >= std::abs(x) && std::abs(y) >= std::abs(z)) {
      return rtm::vector_set(0.0f, std::copysign(1.0f, y), 0.0f);
   }
   if (std::abs(z) >= std::abs(x)) {
      return rtm::vector_set(0.0f, 0.0f, std::copysign(1.0f, z));
   }
   return rtm::vector_set(std::copysign(1.0f, x), 0.0f, 0.0f);
}


// The fraction of the way to its target a value smoothed at speed (per second) moves in
// deltaTime: exponential smoothing, the same whatever the frame rate.
float
SmoothingFactor(const float speed, const float deltaTime) {
   return 1.0f - std::exp(-std::max(speed, 0.0f) * deltaTime);
}


// Forgets where a leg's foot was planted, leaving it where the animation has it.
void
ForgetPlant(FootPlacementLeg& leg) {
   leg.IsPlanted = false;
   leg.IsPlantBroken = false;
   leg.PlantOffset = rtm::vector_zero();
}


// Plants a leg's foot or lets it go, as its plant curve says, and works out how far that moves it
// across the ground from animated, where the animation has it in world space (see "Planted feet" in
// FootPlacementSystem.h).
void
UpdatePlant(FootPlacementLeg& leg, const std::span<const CurveValue> curves, const rtm::vector4f& animated, const rtm::vector4f& up, const float maxDistance, const float releaseFactor) {
   if (leg.PlantCurve.empty()) {
      ForgetPlant(leg);
      return;
   }
   const float planted = FindCurveValue(curves, leg.PlantCurve).value_or(0.0f);
   if (planted < s_ReleaseThreshold) {
      leg.IsPlanted = false;
      leg.IsPlantBroken = false;
   } else if (planted >= s_PlantThreshold && !leg.IsPlanted && !leg.IsPlantBroken) {
      leg.IsPlanted = true;
      leg.PlantPosition = rtm::vector_add(animated, leg.PlantOffset);
   }
   if (leg.IsPlanted) {
      const rtm::vector4f toPlant = rtm::vector_sub(leg.PlantPosition, animated);
      const rtm::vector4f across = rtm::vector_sub(toPlant, rtm::vector_mul(up, static_cast<float>(rtm::vector_dot3(toPlant, up))));
      if (static_cast<float>(rtm::vector_length3(across)) <= maxDistance) {
         leg.PlantOffset = across;
         return;
      }
      // Let go from where it was held in the last update, not from here, which may be anywhere if
      // the character was moved.
      leg.IsPlanted = false;
      leg.IsPlantBroken = true;
   }
   leg.PlantOffset = rtm::vector_mul(leg.PlantOffset, 1.0f - releaseFactor);
}


// The rotation tilting up onto the ground's normal, no further than maxAngle.
rtm::quatf
FindTilt(const rtm::vector4f& up, const rtm::vector4f& normal, const float maxAngle) {
   const rtm::quatf tilt = ShortestArc(up, normal);
   const float angle = rtm::quat_get_angle(tilt);
   if (angle <= maxAngle || angle < 1e-6f) {
      return tilt;
   }
   return rtm::quat_from_axis_angle(rtm::quat_get_axis(tilt), std::max(maxAngle, 0.0f));
}


// Turns a placed foot up about its heel, and lifts it if need be, so that its toe is at least
// toeHeight above the character's origin along up (see "Toes" in FootPlacementSystem.h). The
// heel is the point heelDepth below the ankle. target and rotation are the ankle's, in model
// space, and are changed in place; toeFromAnkle is the toe's offset in the ankle's own frame.
void
KeepToeAbove(const Transform& skeletonWorld, const rtm::vector4f& origin, const rtm::vector4f& up, const rtm::vector4f& toeFromAnkle, const float heelDepth, const float toeHeight, const float maxAngle, rtm::vector4f& target, rtm::quatf& rotation) {
   const rtm::vector4f ankle = ModelToWorldPoint(skeletonWorld, target);
   const rtm::vector4f toe = ModelToWorldPoint(skeletonWorld, rtm::vector_add(target, rtm::quat_mul_vector3(toeFromAnkle, rotation)));
   const float missing = toeHeight - rtm::vector_dot3(rtm::vector_sub(toe, origin), up);
   if (missing <= 1e-4f) {
      return;
   }
   const rtm::vector4f heel = rtm::vector_sub(ankle, rtm::vector_mul(up, std::max(heelDepth, 0.0f)));
   const rtm::vector4f toeFromHeel = rtm::vector_sub(toe, heel);
   const float y = rtm::vector_dot3(toeFromHeel, up);
   const rtm::vector4f across = rtm::vector_sub(toeFromHeel, rtm::vector_mul(up, y));
   const float d = rtm::vector_length3(across);
   float turn = 0.0f;
   float lift = missing;
   rtm::quatf worldTurn = rtm::quat_identity();
   if (d > 1e-4f) {
      // Turning about across × up raises what is ahead of the heel.
      const float r = std::sqrt((d * d) + (y * y));
      const float alpha = std::atan2(y, d);
      const float wanted = y + missing;
      turn = std::clamp((wanted >= r ? std::numbers::pi_v<float> * 0.5f : std::asin(wanted / r)) - alpha, 0.0f, std::max(maxAngle, 0.0f));
      lift = std::max(wanted - (r * std::sin(alpha + turn)), 0.0f);
      worldTurn = rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_cross3(across, up)), turn);
   }
   const rtm::vector4f placed = rtm::vector_add(rtm::vector_add(heel, rtm::quat_mul_vector3(rtm::vector_sub(ankle, heel), worldTurn)), rtm::vector_mul(up, lift));
   target = WorldToModelPoint(skeletonWorld, placed);
   rotation = rtm::quat_normalize(rtm::quat_mul(rotation, WorldToModelRotation(skeletonWorld, worldTurn)));
}


// The legs' names and bone counts as the component has them, flattened (foot, root, toe, foot,
// root, toe, ...) to compare with what a Body was resolved from.
bool
IsResolvedFrom(const std::vector<std::string>& legNames, const std::vector<uint32_t>& boneCounts, const FootPlacement& placement) {
   if (legNames.size() != placement.Legs.size() * 3 || boneCounts.size() != placement.Legs.size()) {
      return false;
   }
   for (std::size_t i = 0; i < placement.Legs.size(); ++i) {
      const FootPlacementLeg& leg = placement.Legs[i];
      if (legNames[i * 3] != leg.Foot || legNames[i * 3 + 1] != leg.Root || legNames[i * 3 + 2] != leg.Toe || boneCounts[i] != leg.BoneCount) {
         return false;
      }
   }
   return true;
}

}


BodyPlane
FitBodyPlane(const std::span<const GirdleSample> girdles) {
   if (girdles.empty()) {
      return {};
   }
   // In double precision: for two girdles the system is singular but for the ridge, and its
   // determinant is the difference of two nearly equal products, which in single precision would
   // keep only a couple of significant digits.
   const double count = static_cast<double>(girdles.size());
   double meanX = 0.0;
   double meanZ = 0.0;
   double meanOffset = 0.0;
   for (const GirdleSample& girdle : girdles) {
      meanX += girdle.x;
      meanZ += girdle.z;
      meanOffset += girdle.offset;
   }
   meanX /= count;
   meanZ /= count;
   meanOffset /= count;

   // The normal equations for the slopes, with x, z and offset measured from their means, which
   // is what makes the plane's offset at the centre the mean offset.
   double xx = s_Ridge;
   double xz = 0.0;
   double zz = s_Ridge;
   double xOffset = 0.0;
   double zOffset = 0.0;
   for (const GirdleSample& girdle : girdles) {
      const double x = girdle.x - meanX;
      const double z = girdle.z - meanZ;
      const double offset = girdle.offset - meanOffset;
      xx += x * x;
      xz += x * z;
      zz += z * z;
      xOffset += x * offset;
      zOffset += z * offset;
   }
   // Cramer's rule for the 2×2 system. The ridge keeps the determinant positive.
   const double determinant = xx * zz - xz * xz;
   return {
      .offset = static_cast<float>(meanOffset),
      .slopeX = static_cast<float>((zz * xOffset - xz * zOffset) / determinant),
      .slopeZ = static_cast<float>((xx * zOffset - xz * xOffset) / determinant),
   };
}


FootPlacementSystem::FootPlacementSystem(JobPool& jobs)
: m_Jobs(jobs) {}


void
FootPlacementSystem::Resolve(Body& body, const FootPlacement& placement, const SkeletonAsset& skeletonAsset, const Id id) {
   const Skeleton& skeleton = skeletonAsset.skeleton;
   const std::span<const uint16_t> parents = skeleton.GetParents();
   for (const FootPlacementLeg& leg : placement.Legs) {
      body.legNames.push_back(leg.Foot);
      body.legNames.push_back(leg.Root);
      body.legNames.push_back(leg.Toe);
      body.boneCounts.push_back(leg.BoneCount);
   }

   std::string problem;
   if (placement.Legs.empty()) {
      problem = "it has no legs";
   }
   std::vector<ResolvedLeg> legs;
   for (const FootPlacementLeg& leg : placement.Legs) {
      const std::optional<uint16_t> foot = skeleton.FindJoint(leg.Foot);
      const std::optional<uint16_t> root = skeleton.FindJoint(leg.Root);
      if (!foot) {
         problem = std::format("The skeleton has no foot joint '{}'", leg.Foot);
         break;
      }
      if (!root) {
         problem = std::format("The skeleton has no root joint '{}'", leg.Root);
         break;
      }
      std::optional<uint16_t> toe;
      if (!leg.Toe.empty()) {
         toe = skeleton.FindJoint(leg.Toe);
         if (!toe) {
            problem = std::format("The skeleton has no toe joint '{}'", leg.Toe);
            break;
         }
         if (!IsAncestor(parents, *foot, *toe)) {
            problem = std::format("The toe '{}' is not below the foot '{}'", leg.Toe, leg.Foot);
            break;
         }
      }
      const uint32_t boneCount = std::max(leg.BoneCount, 2u);
      uint16_t top = *foot;
      for (uint32_t bone = 0; bone < boneCount && top != NoParent; ++bone) {
         top = parents[top];
      }
      if (top == NoParent) {
         problem = std::format("The foot '{}' has fewer than {} bones above it", leg.Foot, boneCount);
         break;
      }
      if (top != *root && !IsAncestor(parents, *root, top)) {
         problem = std::format("The root '{}' is not above the leg ending at '{}'", leg.Root, leg.Foot);
         break;
      }

      // Two bones are a Two-Bone IK node's chain, rest bend axis and all; more, a FABRIK node's,
      // from the leg's top joint to its foot.
      const bool isTwoBone = boneCount == 2;
      const AnimationIK ik = isTwoBone ? AnimationIK{.joints = {leg.Foot}} : AnimationIK{.solver = IKSolverKind::Fabrik, .joints = {skeleton.GetJointNames()[top], leg.Foot}};
      ResolvedIKChain chain = std::move(ResolveIKChains({&ik, 1}, skeleton)[0]);
      if (!chain.problem.empty()) {
         problem = chain.problem;
         break;
      }

      // Legs naming the same root are one girdle.
      const auto girdle = std::ranges::find(body.girdles, *root);
      const std::size_t girdleIndex = static_cast<std::size_t>(girdle - body.girdles.begin());
      if (girdle == body.girdles.end()) {
         body.girdles.push_back(*root);
      }
      const std::span<const rtm::vqvf> rest = skeleton.GetModelRestPose();
      legs.push_back({.chain = std::move(chain), .toe = toe, .restFoot = rest[*foot].translation, .restToe = rest[toe.value_or(*foot)].translation, .girdle = girdleIndex, .isTwoBone = isTwoBone});
   }

   // The body joint: the lowest joint at or above every girdle's root, found by climbing from the
   // first until each of the others hangs from it.
   if (problem.empty()) {
      uint16_t bodyJoint = body.girdles[0];
      for (const uint16_t girdle : body.girdles) {
         while (bodyJoint != NoParent && bodyJoint != girdle && !IsAncestor(parents, bodyJoint, girdle)) {
            bodyJoint = parents[bodyJoint];
         }
      }
      if (bodyJoint == NoParent) {
         problem = "Its legs' roots have no joint in common above them";
      } else {
         body.bodyJoint = bodyJoint;
      }
   }

   if (!problem.empty()) {
      body.girdles.clear();
      if (m_Reported.insert(id).second) {
         PKZL_CORE_LOG_WARN("FootPlacement of entity {} places no feet on skeleton '{}': {}", id, skeletonAsset.name, problem);
      }
      return;
   }
   body.legs = std::move(legs);
   body.rays.resize(body.legs.size());
   body.offsets.resize(body.legs.size());
   body.normals.resize(body.legs.size());
   body.toeRays.resize(body.legs.size());
   body.toeOffsets.resize(body.legs.size());
   body.animatedToes.resize(body.legs.size());
   body.girdleSamples.resize(body.girdles.size());
   body.girdleCentres.resize(body.girdles.size());
   body.animatedFeet.resize(body.legs.size());
}


bool
FootPlacementSystem::Update(Scene& scene, AnimationSystem& animation, const RagdollSystem& ragdolls, const PhysicsWorld& physics, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   ++m_UpdateCount;
   m_Characters.clear();

   // Gather (serial): resolve each character's legs and cast its rays, as physics queries are made
   // from one thread at a time.
   scene.Each<FootPlacement>([&](const Entity entity, FootPlacement& placement) {
      const Id id = scene.Get<const Id>(entity);
      placement.GroundedLegCount = 0;
      for (FootPlacementLeg& leg : placement.Legs) {
         leg.IsGrounded = false;
         leg.IsToeGrounded = false;
      }
      float weight = std::clamp(placement.Weight, 0.0f, 1.0f);
      float lowering = std::max(placement.BodyLowering, 0.0f);
      // Whatever of the legs is a ragdoll's, physics placed (see "Ragdolls" in FootPlacementSystem.h).
      float simulated = 0.0f;
      for (const FootPlacementLeg& leg : placement.Legs) {
         simulated = std::max(simulated, ragdolls.GetJointWeight(id, leg.Foot));
      }
      weight *= 1.0f - simulated;
      lowering *= 1.0f - simulated;
      if (weight <= 1e-4f) {
         // In the air, or a ragdoll: a foot is not to be found where it stood before.
         for (FootPlacementLeg& leg : placement.Legs) {
            ForgetPlant(leg);
         }
      }
      if (weight <= 1e-4f && lowering <= 1e-4f) {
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

      // The legs, resolved again when the skeleton or the legs change.
      Body& body = m_Bodies[id];
      if (body.skeleton != pose.PoseSkeleton || !IsResolvedFrom(body.legNames, body.boneCounts, placement)) {
         body = {.skeleton = pose.PoseSkeleton};
         Resolve(body, placement, *skeletonAsset, id);
      }
      body.lastUpdate = m_UpdateCount;
      if (body.legs.empty()) {
         return;
      }

      const Transform characterWorld = scene.ComputeWorldTransform(entity);
      Character character{.placement = &placement, .pose = &pose, .body = &body, .parents = skeletonAsset->skeleton.GetParents(), .skeletonWorld = scene.ComputeWorldTransform(skeletonEntity), .origin = characterWorld.Translation, .rotation = characterWorld.Rotation, .weight = weight, .lowering = lowering};
      const rtm::vector4f up = rtm::quat_mul_vector3(s_YAxis, characterWorld.Rotation);
      const uint32_t layerMask = physics.GetCollisionLayers().GetCollisionMask(placement.Layer);
      // Casts a ray down under a point, from RayHeight above it down to RayDepth below the
      // character's feet, not below the point: a foot high in its swing (a run's back kick, over
      // the steps below) must still find the ground under it. A miss would send that foot, and
      // the body following it, back to the flat for a frame, and the next hit back again: visible
      // jerking. Returns the ground's height above the character's feet: how far the point moves.
      const auto castDown = [&](const rtm::vector4f& point, FootPlacementRay& ray) -> std::optional<float> {
         const float height = rtm::vector_dot3(rtm::vector_sub(point, character.origin), up);
         const float rayLength = std::max(placement.RayHeight, 0.0f) + std::max(height + std::max(placement.RayDepth, 0.0f), 0.0f);
         ray.origin = rtm::vector_add(point, rtm::vector_mul(up, std::max(placement.RayHeight, 0.0f)));
         ray.end = rtm::vector_sub(ray.origin, rtm::vector_mul(up, rayLength));
         ray.normal = up;
         ray.hit.reset();
         // The character's own colliders (its CharacterController) are not ground.
         const std::optional<PhysicsHit> hit = physics.CastRay(ray.origin, rtm::vector_neg(up), rayLength, entity, layerMask);
         if (!hit) {
            return std::nullopt;
         }
         ray.hit = hit->point;
         ray.normal = hit->normal;
         return rtm::vector_dot3(rtm::vector_sub(hit->point, character.origin), up);
      };
      const Animator* animator = scene.TryGet<const Animator>(entity);
      const std::span<const CurveValue> curves = animator != nullptr ? std::span<const CurveValue>(animator->Curves) : std::span<const CurveValue>();
      const float releaseFactor = SmoothingFactor(placement.FootSpeed, deltaTime);
      for (std::size_t leg = 0; leg < body.legs.size(); ++leg) {
         // Under the foot as the animation has it, moved to where it is planted, or as far towards
         // gameplay's target as that is blended in, the toe moving with it.
         FootPlacementLeg& state = placement.Legs[leg];
         const rtm::vector4f animated = ModelToWorldPoint(character.skeletonWorld, pose.ModelPose[body.legs[leg].chain.joints.back()].translation);
         const float targetWeight = std::clamp(state.TargetWeight, 0.0f, 1.0f);
         if (weight > 1e-4f) {
            UpdatePlant(state, curves, animated, up, placement.MaxPlantDistance, releaseFactor);
         }
         const rtm::vector4f shift = rtm::vector_lerp(rtm::vector_mul(state.PlantOffset, weight), rtm::vector_sub(state.TargetPosition, animated), targetWeight);
         body.offsets[leg] = castDown(rtm::vector_add(animated, shift), body.rays[leg]);
         body.normals[leg] = body.offsets[leg] ? body.rays[leg].normal : up;
         // A foot in its swing is not on the ground under it, and tilts to it only as far as it is
         // planted. The tilt is smoothed, like any other change of normal.
         if (const std::optional<float> planted = state.PlantCurve.empty() ? std::nullopt : FindCurveValue(curves, state.PlantCurve)) {
            body.normals[leg] = rtm::vector_normalize3(rtm::vector_lerp(up, body.normals[leg], std::clamp(*planted, 0.0f, 1.0f)));
         }
         if (body.offsets[leg]) {
            placement.Legs[leg].IsGrounded = true;
            ++placement.GroundedLegCount;
         }
         body.toeOffsets[leg].reset();
         if (const std::optional<uint16_t> toe = body.legs[leg].toe) {
            body.toeOffsets[leg] = castDown(rtm::vector_add(ModelToWorldPoint(character.skeletonWorld, pose.ModelPose[*toe].translation), shift), body.toeRays[leg]);
            placement.Legs[leg].IsToeGrounded = body.toeOffsets[leg].has_value();
         }
      }
      m_Characters.push_back(character);
   });

   // Solve (parallel): each character writes only its own FootPlacement, SkeletonPose and Body.
   ParallelFor(m_Jobs, m_Characters.size(), s_CharactersPerRange, [&](const std::size_t begin, const std::size_t end) {
      PKZL_PROFILE_SCOPE("Place feet");
      for (std::size_t i = begin; i < end; ++i) {
         Solve(m_Characters[i], deltaTime);
      }
   });
   const bool isPlaced = !m_Characters.empty();
   m_Characters.clear();

   // Characters not seen this update are gone, or have no FootPlacement any more.
   std::erase_if(m_Bodies, [&](const auto& body) {
      return body.second.lastUpdate != m_UpdateCount;
   });
   return isPlaced;
}


void
FootPlacementSystem::Solve(const Character& character, const float deltaTime) {
   FootPlacement& placement = *character.placement;
   Body& body = *character.body;
   std::vector<rtm::vqvf>& pose = character.pose->ModelPose;
   const Transform& skeletonWorld = character.skeletonWorld;
   const float weight = character.weight;
   const rtm::vector4f up = rtm::quat_mul_vector3(s_YAxis, character.rotation);
   const rtm::vector4f xAxis = rtm::quat_mul_vector3(s_XAxis, character.rotation);
   const rtm::vector4f zAxis = rtm::quat_mul_vector3(s_ZAxis, character.rotation);

   // Smooth each foot's offset and normal towards what its ray found; a foot with no ground under
   // it goes back to where the animation has it.
   const float footFactor = SmoothingFactor(placement.FootSpeed, deltaTime);
   for (std::size_t leg = 0; leg < body.legs.size(); ++leg) {
      FootPlacementLeg& state = placement.Legs[leg];
      state.Offset += (body.offsets[leg].value_or(0.0f) - state.Offset) * footFactor;
      state.ToeOffset += (body.toeOffsets[leg].value_or(body.offsets[leg].value_or(0.0f)) - state.ToeOffset) * footFactor;
      // A normal more than a right angle from the last (the component's default, world up, on a
      // character standing on a ceiling) is taken at once: blending towards its opposite would
      // stall, as the blend shrinks towards nothing rather than turning.
      const rtm::vector4f previous = rtm::vector_load3(state.Normal.data());
      const rtm::vector4f normal = rtm::vector_dot3(previous, body.normals[leg]) < 0.0f ? body.normals[leg] : rtm::vector_lerp(previous, body.normals[leg], footFactor);
      rtm::vector_store3(rtm::vector_normalize3(normal, up), state.Normal.data());
   }

   // Each girdle wants lowering by its lowest foot, so that leg can reach (see FootPlacementSystem.h),
   // measured where its root is across the character. The body follows the plane fitted to them.
   rtm::vector4f centre = rtm::vector_zero();
   for (std::size_t girdle = 0; girdle < body.girdles.size(); ++girdle) {
      const rtm::vector4f root = ModelToWorldPoint(skeletonWorld, pose[body.girdles[girdle]].translation);
      const rtm::vector4f fromOrigin = rtm::vector_sub(root, character.origin);
      body.girdleCentres[girdle] = root;
      body.girdleSamples[girdle] = {.x = rtm::vector_dot3(fromOrigin, xAxis), .z = rtm::vector_dot3(fromOrigin, zAxis), .offset = std::numeric_limits<float>::max()};
      centre = rtm::vector_add(centre, root);
   }
   centre = rtm::vector_div(centre, rtm::vector_set(static_cast<float>(body.girdles.size())));
   for (std::size_t leg = 0; leg < body.legs.size(); ++leg) {
      // A gameplay target wants the body lowered by how far below the animated foot it is.
      const FootPlacementLeg& state = placement.Legs[leg];
      const float targetWeight = std::clamp(state.TargetWeight, 0.0f, 1.0f);
      float legOffset = body.offsets[leg].value_or(0.0f);
      if (targetWeight > 0.0f) {
         const rtm::vector4f animated = ModelToWorldPoint(skeletonWorld, pose[body.legs[leg].chain.joints.back()].translation);
         const float below = rtm::vector_dot3(rtm::vector_sub(state.TargetPosition, animated), up);
         legOffset += (below - legOffset) * targetWeight;
      }
      float& offset = body.girdleSamples[body.legs[leg].girdle].offset;
      offset = std::min(offset, legOffset);
   }
   const BodyPlane plane = FitBodyPlane(body.girdleSamples);
   const float maxTilt = std::max(placement.MaxBodyTilt, 0.0f);
   const float bodyFactor = SmoothingFactor(placement.BodySpeed, deltaTime);
   const float offsetTarget = std::clamp(plane.offset, -std::max(placement.MaxBodyDrop, 0.0f), std::max(placement.MaxBodyRaise, 0.0f));
   placement.BodyOffset += (offsetTarget - placement.BodyOffset) * bodyFactor;
   placement.BodyPitch += (std::clamp(std::atan(plane.slopeZ), -maxTilt, maxTilt) - placement.BodyPitch) * bodyFactor;
   placement.BodyRoll += (std::clamp(std::atan(plane.slopeX), -maxTilt, maxTilt) - placement.BodyRoll) * bodyFactor;

   // Where the animation put each foot, before the body moves it.
   for (std::size_t leg = 0; leg < body.legs.size(); ++leg) {
      body.animatedFeet[leg] = pose[body.legs[leg].chain.joints.back()];
      if (const std::optional<uint16_t> toe = body.legs[leg].toe) {
         body.animatedToes[leg] = pose[*toe];
      }
   }

   // Move the body joint, and everything hanging from it: turned about the girdles' centre onto
   // the plane's normal, (−tan roll, 1, −tan pitch) in the character's axes, and moved along up.
   const rtm::vector4f bodyNormal = rtm::vector_normalize3(rtm::vector_add(up, rtm::vector_add(rtm::vector_mul(xAxis, -std::tan(placement.BodyRoll)), rtm::vector_mul(zAxis, -std::tan(placement.BodyPitch)))), up);
   const rtm::quatf bodyTilt = WorldToModelRotation(skeletonWorld, rtm::quat_normalize(rtm::quat_lerp(rtm::quat_identity(), ShortestArc(up, bodyNormal), weight)));
   const rtm::vector4f pivot = WorldToModelPoint(skeletonWorld, centre);
   // Gameplay's lowering is added after the weight: the feet are held by the IK below whatever
   // the weight, as they are aimed at where the animation put them, moved by weight times the
   // ground's offset.
   const rtm::vector4f bodyShift = WorldToModelVector(skeletonWorld, rtm::vector_mul(up, (placement.BodyOffset * weight) - character.lowering));
   const uint16_t bodyJoint = body.bodyJoint;
   for (std::size_t joint = bodyJoint; joint < pose.size(); ++joint) {
      if (joint == bodyJoint || IsAncestor(character.parents, bodyJoint, static_cast<uint16_t>(joint))) {
         rtm::vqvf& transform = pose[joint];
         transform.translation = rtm::vector_add(rtm::vector_add(pivot, rtm::quat_mul_vector3(rtm::vector_sub(transform.translation, pivot), bodyTilt)), bodyShift);
         transform.rotation = rtm::quat_normalize(rtm::quat_mul(transform.rotation, bodyTilt));
      }
   }

   // Solve each leg in model space.
   const rtm::vector4f restUp = FindRestUp(skeletonWorld, up);
   const auto getRestHeight = [&](const rtm::vector4f& rest) -> float {
      return rtm::vector_dot3(rtm::vector_mul(rest, skeletonWorld.Scale), restUp);
   };
   for (std::size_t leg = 0; leg < body.legs.size(); ++leg) {
      const ResolvedLeg& resolved = body.legs[leg];
      const std::vector<uint16_t>& joints = resolved.chain.joints;
      const FootPlacementLeg& state = placement.Legs[leg];
      // The ground's tilt, in world space, and the foot's height above the sole: h above flat
      // ground is h / cos(tilt) above tilted ground, measured straight down.
      const rtm::quatf tilt = FindTilt(up, rtm::vector_load3(state.Normal.data()), placement.MaxFootAngle);
      const rtm::vector4f animatedWorld = ModelToWorldPoint(skeletonWorld, body.animatedFeet[leg].translation);
      const float animatedHeight = rtm::vector_dot3(rtm::vector_sub(animatedWorld, character.origin), up);
      const float animatedToeHeight = resolved.toe ? static_cast<float>(rtm::vector_dot3(rtm::vector_sub(ModelToWorldPoint(skeletonWorld, body.animatedToes[leg].translation), character.origin), up)) : 0.0f;
      const float targetWeight = std::clamp(state.TargetWeight, 0.0f, 1.0f);
      // How far the foot is lifted to be no lower than at rest (see "The floor limit"). Not for
      // gameplay's target, which is exact.
      float floorLift = std::max(getRestHeight(resolved.restFoot) - animatedHeight, 0.0f);
      if (resolved.toe) {
         floorLift = std::max(floorLift, getRestHeight(resolved.restToe) - animatedToeHeight);
      }
      floorLift *= 1.0f - targetWeight;
      const float height = animatedHeight + (floorLift * weight);
      const float lift = height > 0.0f ? height * (1.0f / std::cos(rtm::quat_get_angle(tilt)) - 1.0f) : 0.0f;
      rtm::vector4f target = WorldToModelPoint(skeletonWorld, rtm::vector_add(animatedWorld, rtm::vector_mul(rtm::vector_add(state.PlantOffset, rtm::vector_mul(up, state.Offset + lift + floorLift)), weight)));
      // The foot keeps its animated rotation, turned by the ground's tilt, by weight.
      const rtm::quatf modelTilt = WorldToModelRotation(skeletonWorld, rtm::quat_lerp(rtm::quat_identity(), tilt, weight));
      rtm::quatf targetRotation = rtm::quat_normalize(rtm::quat_mul(body.animatedFeet[leg].rotation, modelTilt));
      // Gameplay's target, exactly as given, by its weight (see "Gameplay targets").
      if (targetWeight > 0.0f) {
         target = rtm::vector_lerp(target, WorldToModelPoint(skeletonWorld, state.TargetPosition), targetWeight);
         // A world rotation in model space: the target's, then the skeleton's turned back.
         rtm::quatf modelRotation = rtm::quat_normalize(rtm::quat_mul(rtm::quat_normalize(state.TargetRotation), rtm::quat_conjugate(skeletonWorld.Rotation)));
         if (rtm::quat_dot(modelRotation, targetRotation) < 0.0f) {
            modelRotation = rtm::quat_neg(modelRotation);
         }
         targetRotation = rtm::quat_normalize(rtm::quat_lerp(targetRotation, modelRotation, targetWeight));
      }
      if (resolved.toe) {
         // The toe belongs as far above the ground under it as the animation, and the floor limit,
         // had it above the flat, by weight; the heel is where the sole is, straight below the
         // ankle.
         const rtm::vqvf& animatedToe = body.animatedToes[leg];
         const rtm::vector4f toeFromAnkle = rtm::quat_mul_vector3(rtm::vector_sub(animatedToe.translation, body.animatedFeet[leg].translation), rtm::quat_conjugate(body.animatedFeet[leg].rotation));
         KeepToeAbove(skeletonWorld, character.origin, up, toeFromAnkle, std::max(height, 0.0f), animatedToeHeight + ((state.ToeOffset + floorLift) * weight), placement.MaxFootAngle, target, targetRotation);
      }

      body.chainBefore.clear();
      for (const uint16_t joint : joints) {
         body.chainBefore.push_back(pose[joint]);
      }
      body.chainSolved = body.chainBefore;
      if (resolved.isTwoBone) {
         SolveTwoBoneIK(body.chainSolved, {.target = target, .targetRotation = targetRotation, .restBendAxis = resolved.chain.restBendAxis});
      } else {
         SolveFabrik(body.chainSolved, {.target = target});
         body.chainSolved.back().rotation = targetRotation;
      }
      ApplyChainToModelPose(character.parents, joints, body.chainBefore, body.chainSolved, pose);
   }
}


void
FootPlacementSystem::Clear() {
   m_Bodies.clear();
   m_Reported.clear();
}


void
FootPlacementSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   std::erase_if(m_Bodies, [&](const auto& body) {
      if (!std::ranges::contains(ids, body.second.skeleton)) {
         return false;
      }
      // Joints the new skeleton does not have are reported afresh.
      m_Reported.erase(body.first);
      return true;
   });
}


std::vector<FootPlacementRay>
FootPlacementSystem::Inspect(const Scene& scene, const Entity entity) const {
   if (entity.IsNull() || !scene.IsValid(entity)) {
      return {};
   }
   const auto found = m_Bodies.find(scene.Get<const Id>(entity));
   if (found == m_Bodies.end() || found->second.legs.empty()) {
      return {};
   }
   const Body& body = found->second;
   std::vector<FootPlacementRay> rays = body.rays;
   for (std::size_t leg = 0; leg < body.legs.size(); ++leg) {
      if (body.legs[leg].toe) {
         rays.push_back(body.toeRays[leg]);
      }
   }
   return rays;
}

}
