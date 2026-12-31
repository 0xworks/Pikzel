#include "Pikzel/Asset/RagdollFitting.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr float s_Degree = std::numbers::pi_v<float> / 180.0f;

// The share of a body's vertices its capsule's radius takes in, and the share of those its ends
// may leave out at each end: the few furthest.
constexpr float s_RadiusPercentile = 0.9f;
constexpr float s_EndPercentile = 0.02f;
// The fewest vertices a capsule is fitted to; fewer, and the body gets one along its bone.
constexpr std::size_t s_MinVertexCount = 8;
constexpr float s_MinRadius = 0.01f;
constexpr float s_MinHalfLength = 0.005f;
// Vertices further than this from a body's bone, or three quarters of the bone's length if that is
// more, are not fitted to (see FitRagdoll).
constexpr float s_MinNearDistance = 0.25f;

// Hinge ranges from straight to fully bent, and the bend each relaxes to. Box3D's sample measures
// its hinge limits from an already bent pose, so its numbers do not carry over; these are typical
// adult ranges of motion.
constexpr float s_KneeMaxBend = 140.0f * s_Degree;
constexpr float s_ElbowMaxBend = 145.0f * s_Degree;
constexpr float s_KneeRelaxedBend = 50.0f * s_Degree;
constexpr float s_ElbowRelaxedBend = 30.0f * s_Degree;

// The ragdoll-wide friction, spring and soft limit settings a fitted ragdoll starts with: a weak,
// critically damped spring towards the relaxed pose, too little friction to hold a forearm against
// it, and much more friction over the last 30 degrees or so before a limit. Starting points to tune
// by eye.
constexpr float s_JointFriction = 0.5f;
constexpr float s_RelaxedHertz = 0.8f;
constexpr float s_RelaxedDampingRatio = 1.0f;
constexpr float s_LimitFriction = 30.0f;
constexpr float s_SoftLimitAngle = 0.5f;

// A person's mass over the cube of their height (the ponderal index), in kg per cubic metre: 76 kg
// at 1.8 m. The cube, unlike the body mass index's square, keeps densities the same whatever size a
// character is made at, as they are when a ragdoll is scaled.
constexpr float s_PonderalIndex = 13.0f;

// The spine's shares of a person's mass (see GetMassShare): its lower body carries the abdomen and
// its upper one the chest and shoulders, or its only one both.
constexpr float s_AbdomenShare = 0.139f;
constexpr float s_ThoraxShare = 0.216f;

enum class BoneRole {
   Pelvis,
   Spine,
   Neck,
   UpperArm,
   LowerArm,
   UpperLeg,
   LowerLeg,
};

struct ChosenBone {
   uint16_t joint = 0;
   BoneRole role = BoneRole::Pelvis;
   // +1 for the character's left, -1 for its right, 0 for the middle.
   float side = 0.0f;
};

// The character's directions in model space.
struct BodyFrame {
   rtm::vector4f up;
   rtm::vector4f left;
   rtm::vector4f forward;
};


rtm::vector4f
GetPosition(const Skeleton& skeleton, const uint16_t joint) {
   return skeleton.GetModelRestPose()[joint].translation;
}


rtm::vector4f
NormalizeOr(const rtm::vector4f vector, const rtm::vector4f fallback) {
   const float length = rtm::vector_length3(vector);
   return length > 1e-6f ? rtm::vector_div(vector, rtm::vector_set(length)) : fallback;
}


std::array<float, 3>
ToArray(const rtm::vector4f vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
}


bool
IsBelow(const std::span<const uint16_t> parents, uint16_t joint, const uint16_t ancestor) {
   while (joint != NoParent) {
      if (joint == ancestor) {
         return true;
      }
      joint = parents[joint];
   }
   return false;
}


std::optional<uint16_t>
FindFirstChild(const Skeleton& skeleton, const uint16_t joint) {
   const std::span<const uint16_t> parents = skeleton.GetParents();
   for (uint16_t i = joint + 1; i < parents.size(); ++i) {
      if (parents[i] == joint) {
         return i;
      }
   }
   return std::nullopt;
}


// Step 1: the joints that get bodies, in joint order, which is parents first.
std::vector<ChosenBone>
ChooseBones(const Skeleton& skeleton) {
   const std::vector<std::string> names = NormalizeJointNames(skeleton);
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const auto hips = std::ranges::find(names, "hips");
   if (hips == names.end()) {
      throw std::runtime_error("a ragdoll is fitted from a skeleton's hips (or pelvis), and this skeleton has no joint of that name");
   }
   const auto hipsJoint = static_cast<uint16_t>(hips - names.begin());

   // The joints below the hips with the normalised name, in joint order: from the body outwards,
   // as a chain's joints are parents first.
   const auto findChain = [&](const std::string_view name) {
      std::vector<uint16_t> chain;
      for (uint16_t i = hipsJoint + 1; i < names.size(); ++i) {
         if (names[i] == name && IsBelow(parents, i, hipsJoint)) {
            chain.push_back(i);
         }
      }
      return chain;
   };

   std::vector<ChosenBone> chosen = {{.joint = hipsJoint, .role = BoneRole::Pelvis}};
   if (const std::vector<uint16_t> spine = findChain("spine"); !spine.empty()) {
      chosen.push_back({.joint = spine.front(), .role = BoneRole::Spine});
      if (spine.size() >= 2) {
         chosen.push_back({.joint = spine.back(), .role = BoneRole::Spine});
      }
   }
   // The neck's body carries the head, as in Box3D's sample, so that the head turns about the
   // base of the neck. A rig with no neck joint gets a body on its head.
   if (const std::vector<uint16_t> neck = findChain("neck"); !neck.empty()) {
      chosen.push_back({.joint = neck.front(), .role = BoneRole::Neck});
   } else if (const std::vector<uint16_t> head = findChain("head"); !head.empty()) {
      chosen.push_back({.joint = head.front(), .role = BoneRole::Neck});
   }
   for (const auto& [suffix, side] : {std::pair{std::string_view(" left"), 1.0f}, std::pair{std::string_view(" right"), -1.0f}}) {
      for (const auto& [limb, upper, lower] : {std::tuple{std::string_view("arm"), BoneRole::UpperArm, BoneRole::LowerArm}, std::tuple{std::string_view("leg"), BoneRole::UpperLeg, BoneRole::LowerLeg}}) {
         const std::vector<uint16_t> chain = findChain(std::string(limb) + std::string(suffix));
         if (!chain.empty()) {
            chosen.push_back({.joint = chain[0], .role = upper, .side = side});
         }
         if (chain.size() >= 2) {
            chosen.push_back({.joint = chain[1], .role = lower, .side = side});
         }
      }
   }
   std::ranges::sort(chosen, {}, &ChosenBone::joint);
   return chosen;
}


const ChosenBone*
FindRole(const std::span<const ChosenBone> chosen, const BoneRole role, const float side = 0.0f) {
   const auto found = std::ranges::find_if(chosen, [&](const ChosenBone& bone) {
      return bone.role == role && bone.side == side;
   });
   return found != chosen.end() ? &*found : nullptr;
}


BodyFrame
FindBodyFrame(const Skeleton& skeleton, const std::span<const ChosenBone> chosen) {
   const rtm::vector4f hips = GetPosition(skeleton, chosen.front().joint);
   rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);
   // The neck, or failing that the highest spine joint: the last, as joints are parents first.
   const ChosenBone* top = FindRole(chosen, BoneRole::Neck);
   if (top == nullptr) {
      for (const ChosenBone& bone : chosen) {
         if (bone.role == BoneRole::Spine) {
            top = &bone;
         }
      }
   }
   if (top != nullptr) {
      up = NormalizeOr(rtm::vector_sub(GetPosition(skeleton, top->joint), hips), up);
   }

   rtm::vector4f left = rtm::vector_set(1.0f, 0.0f, 0.0f);
   for (const BoneRole role : {BoneRole::UpperLeg, BoneRole::UpperArm}) {
      const ChosenBone* leftLimb = FindRole(chosen, role, 1.0f);
      const ChosenBone* rightLimb = FindRole(chosen, role, -1.0f);
      if (leftLimb != nullptr && rightLimb != nullptr) {
         left = rtm::vector_sub(GetPosition(skeleton, leftLimb->joint), GetPosition(skeleton, rightLimb->joint));
         break;
      }
   }
   // Square to up, so the three directions are a frame.
   left = rtm::vector_sub(left, rtm::vector_mul(up, rtm::vector_dot3(left, up)));
   left = NormalizeOr(left, rtm::vector_cross3(up, rtm::vector_set(0.0f, 0.0f, 1.0f)));
   return {.up = up, .left = left, .forward = rtm::vector_cross3(left, up)};
}


// Each vertex of the meshes, in model space in the bind pose, listed under the body that moves it
// most: the body of the joint with its largest weight.
std::vector<std::vector<rtm::vector4f>>
GatherVertices(const Skeleton& skeleton, const std::span<const MeshAsset* const> meshes, const std::span<const int32_t> bodyOfJoint, const std::size_t bodyCount) {
   std::vector<std::vector<rtm::vector4f>> vertices(bodyCount);
   const std::span<const rtm::vqvf> modelRest = skeleton.GetModelRestPose();
   for (const MeshAsset* mesh : meshes) {
      if (mesh == nullptr || !mesh->skin) {
         continue;
      }
      const MeshSkin& skin = *mesh->skin;
      const std::size_t count = std::min(mesh->vertices.size(), skin.vertices.size());
      for (std::size_t i = 0; i < count; ++i) {
         const SkinVertex& skinVertex = skin.vertices[i];
         const auto heaviest = static_cast<std::size_t>(std::ranges::max_element(skinVertex.weights) - skinVertex.weights.begin());
         const uint16_t meshJoint = skinVertex.joints[heaviest];
         if (skinVertex.weights[heaviest] <= 0.0f || meshJoint >= skin.joints.size() || meshJoint >= skin.inverseBindMatrices.size()) {
            continue;
         }
         const uint16_t joint = skin.joints[meshJoint];
         if (joint >= bodyOfJoint.size() || bodyOfJoint[joint] < 0) {
            continue;
         }
         // Into the joint's space by the inverse bind matrix, then out to model space by the
         // joint's rest pose, which for an imported character is the pose it was bound in. This
         // needs no transform of the node placing the mesh.
         const rtm::vector4f position = rtm::vector_load3(mesh->vertices[i].position.data());
         const rtm::vector4f inJoint = rtm::matrix_mul_point3(position, skin.inverseBindMatrices[meshJoint]);
         vertices[static_cast<std::size_t>(bodyOfJoint[joint])].push_back(rtm::vqv_mul_point3(inJoint, modelRest[joint]));
      }
   }
   return vertices;
}


float
Percentile(std::vector<float>& values, const float fraction) {
   const auto index = static_cast<std::size_t>(fraction * static_cast<float>(values.size() - 1) + 0.5f);
   std::ranges::nth_element(values, values.begin() + static_cast<std::ptrdiff_t>(index));
   return values[index];
}


struct Capsule {
   rtm::vector4f center;
   rtm::vector4f axis;
   float radius = 0.0f;
   float halfLength = 0.0f;
};


// Step 2: a capsule along direction from origin, around points. fallbackLength is the bone's
// length, for a body with too few points to fit to.
Capsule
FitCapsule(const std::span<const rtm::vector4f> points, const rtm::vector4f origin, const rtm::vector4f direction, const float fallbackLength) {
   if (points.size() < s_MinVertexCount) {
      const float length = std::max(fallbackLength, 4.0f * s_MinRadius);
      const float radius = std::max(0.15f * length, s_MinRadius);
      return {
         .center = rtm::vector_add(origin, rtm::vector_mul(direction, 0.5f * length)),
         .axis = direction,
         .radius = radius,
         .halfLength = std::max(0.5f * length - radius, s_MinHalfLength),
      };
   }

   // How far along the line each point is, and its offset across it. The line is then moved to
   // the points' mean offset, so a capsule sits in the middle of its vertices, not on the bone.
   std::vector<float> along;
   std::vector<rtm::vector4f> across;
   along.reserve(points.size());
   across.reserve(points.size());
   rtm::vector4f meanAcross = rtm::vector_zero();
   for (const rtm::vector4f point : points) {
      const rtm::vector4f offset = rtm::vector_sub(point, origin);
      const float distance = rtm::vector_dot3(offset, direction);
      along.push_back(distance);
      across.push_back(rtm::vector_sub(offset, rtm::vector_mul(direction, distance)));
      meanAcross = rtm::vector_add(meanAcross, across.back());
   }
   meanAcross = rtm::vector_mul(meanAcross, 1.0f / static_cast<float>(points.size()));
   std::vector<float> radial;
   radial.reserve(points.size());
   for (const rtm::vector4f offset : across) {
      radial.push_back(rtm::vector_length3(rtm::vector_sub(offset, meanAcross)));
   }

   std::vector<float> sortedRadial = radial;
   const float radius = std::max(Percentile(sortedRadial, s_RadiusPercentile), s_MinRadius);

   // The segment's ends. A point a distance d from the line, inside the radius, is inside the
   // capsule if the segment reaches within sqrt(r^2 - d^2) of it along the line: a point on the
   // capsule's surface needs the segment to reach right up to it, one on the line only to within a
   // radius. So each point says how far in each end may be, and the ends take in all but the
   // furthest few. Stopping a radius short of the furthest vertices instead would cut off the
   // corners of a limb's end, where its round cap does not reach.
   std::vector<float> starts;
   std::vector<float> ends;
   for (std::size_t i = 0; i < along.size(); ++i) {
      if (radial[i] <= radius) {
         // r^2 - d^2, factorised. Written as two squares it can come out just below 0 where d is r, and
         // its root NaN, if the compiler uses a fused multiply-add, which rounds only one of them.
         const float reach = std::sqrt((radius - radial[i]) * (radius + radial[i]));
         starts.push_back(along[i] + reach);
         ends.push_back(along[i] - reach);
      }
   }
   float start = Percentile(starts, s_EndPercentile);
   float end = Percentile(ends, 1.0f - s_EndPercentile);
   if (end < start) {
      start = end = 0.5f * (start + end);
   }
   return {
      .center = rtm::vector_add(rtm::vector_add(origin, meanAcross), rtm::vector_mul(direction, 0.5f * (start + end))),
      .axis = direction,
      .radius = radius,
      .halfLength = std::max(0.5f * (end - start), s_MinHalfLength),
   };
}


// The points within maxDistance of the segment from start to end.
std::vector<rtm::vector4f>
KeepNear(const std::span<const rtm::vector4f> points, const rtm::vector4f start, const rtm::vector4f end, const float maxDistance) {
   const rtm::vector4f segment = rtm::vector_sub(end, start);
   const float lengthSquared = rtm::vector_length_squared3(segment);
   std::vector<rtm::vector4f> kept;
   kept.reserve(points.size());
   for (const rtm::vector4f point : points) {
      const rtm::vector4f offset = rtm::vector_sub(point, start);
      const float projection = lengthSquared > 0.0f ? rtm::vector_dot3(offset, segment) / lengthSquared : 0.0f;
      const rtm::vector4f nearest = rtm::vector_add(start, rtm::vector_mul(segment, std::clamp(projection, 0.0f, 1.0f)));
      if (rtm::vector_length3(rtm::vector_sub(point, nearest)) <= maxDistance) {
         kept.push_back(point);
      }
   }
   return kept;
}


// Aims a ball joint's cone at center (in model space), so long as the bind pose, where the bone's
// axis is, stays inside it: on a rig whose limb rests far from where the fit expects, the cone is
// widened to take in the bind pose, or, past Box3D's widest cone, left centred on the bone's axis.
void
AimCone(RagdollJoint& joint, const rtm::vector4f axis, const rtm::vector4f center, const std::array<float, 3>& centerInJoint) {
   constexpr float s_Margin = 5.0f * s_Degree;
   const float cosine = rtm::vector_dot3(axis, center);
   const float bindSwing = std::acos(std::clamp(cosine, -1.0f, 1.0f));
   if (bindSwing + s_Margin > MaxRagdollConeAngle) {
      return;
   }
   joint.coneAngle = std::max(joint.coneAngle, bindSwing + s_Margin);
   joint.coneAxis = centerInJoint;
}


// The signed angle from a to b about axis, all unit vectors, with a and b square to axis or near it.
float
SignedAngle(const rtm::vector4f a, const rtm::vector4f b, const rtm::vector4f axis) {
   return std::atan2(rtm::vector_dot3(rtm::vector_cross3(a, b), axis), rtm::vector_dot3(a, b));
}


// Each part's share of a person's mass, from Winter's "Biomechanics and Motor Control of Human
// Movement", with what rides with each body added to it: the head to the neck, the hand to the
// forearm and the foot to the shin. The shares of a whole body (one pelvis, spine and neck, and
// two of each limb) add up to 1. The spine's is for all its bodies together.
float
GetMassShare(const BoneRole role) {
   switch (role) {
      case BoneRole::Pelvis:
         return 0.142f;
      case BoneRole::Spine:
         return s_AbdomenShare + s_ThoraxShare;
      case BoneRole::Neck:
         return 0.081f;
      case BoneRole::UpperArm:
         return 0.028f;
      case BoneRole::LowerArm:
         return 0.022f;
      case BoneRole::UpperLeg:
         return 0.1f;
      case BoneRole::LowerLeg:
         return 0.061f;
   }
   return 0.0f;
}


// Step 5: densities that give the bodies a real person's masses. capsules are the fitted ones, in
// model space, by body, and boneEnds the furthest each body's joints reach along its bone.
void
SetDensities(const std::span<const ChosenBone> chosen, const std::span<const Capsule> capsules, const std::span<const rtm::vector4f> boneEnds, const rtm::vector4f up, RagdollDefinition& ragdoll) {
   const auto count = [&](const BoneRole role) {
      return std::ranges::count(chosen, role, &ChosenBone::role);
   };
   const auto spineCount = count(BoneRole::Spine);
   const bool isWhole = spineCount > 0 && count(BoneRole::Neck) == 1 && std::ranges::all_of(std::array{BoneRole::UpperArm, BoneRole::LowerArm, BoneRole::UpperLeg, BoneRole::LowerLeg}, [&](const BoneRole role) {
      return count(role) == 2;
   });
   if (!isWhole) {
      return;
   }

   // The height, from the soles to the top of the head. Not the arms, which may be raised. The
   // joints count as well as the capsules, which without vertices stop at the ankles and neck.
   float bottom = std::numeric_limits<float>::max();
   float top = std::numeric_limits<float>::lowest();
   for (std::size_t body = 0; body < chosen.size(); ++body) {
      if (chosen[body].role == BoneRole::UpperArm || chosen[body].role == BoneRole::LowerArm) {
         continue;
      }
      const Capsule& capsule = capsules[body];
      const float middle = rtm::vector_dot3(capsule.center, up);
      const float slope = rtm::vector_dot3(capsule.axis, up);
      const float extent = capsule.halfLength * std::abs(slope) + capsule.radius;
      const float boneEnd = rtm::vector_dot3(boneEnds[body], up);
      bottom = std::min({bottom, middle - extent, boneEnd});
      top = std::max({top, middle + extent, boneEnd});
   }
   const float height = top - bottom;
   const float mass = s_PonderalIndex * height * height * height;

   bool isLowerSpine = spineCount == 2;
   for (std::size_t body = 0; body < chosen.size(); ++body) {
      float share = GetMassShare(chosen[body].role);
      if (chosen[body].role == BoneRole::Spine && spineCount == 2) {
         // Parents come first, so the lower spine does.
         share = isLowerSpine ? s_AbdomenShare : s_ThoraxShare;
         isLowerSpine = false;
      }
      const float radius = capsules[body].radius;
      const float volume = std::numbers::pi_v<float> * radius * radius * (4.0f / 3.0f * radius + 2.0f * capsules[body].halfLength);
      ragdoll.bones[body].shape.density = share * mass / volume;
   }
}

}


RagdollDefinition
FitRagdoll(const Skeleton& skeleton, const std::span<const MeshAsset* const> meshes) {
   const std::vector<ChosenBone> chosen = ChooseBones(skeleton);
   const BodyFrame frame = FindBodyFrame(skeleton, chosen);
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const std::span<const rtm::vqvf> modelRest = skeleton.GetModelRestPose();

   // The body each joint rides with: its own if it has one, else its parent's. Joints above or
   // beside the hips ride with none. Parents come first, so one pass does it.
   std::vector<int32_t> bodyOfJoint(skeleton.GetJointCount(), -1);
   for (std::size_t body = 0; body < chosen.size(); ++body) {
      bodyOfJoint[chosen[body].joint] = static_cast<int32_t>(body);
   }
   for (uint16_t joint = chosen.front().joint + 1; joint < bodyOfJoint.size(); ++joint) {
      if (bodyOfJoint[joint] < 0 && parents[joint] != NoParent) {
         bodyOfJoint[joint] = bodyOfJoint[parents[joint]];
      }
   }
   const std::vector<std::vector<rtm::vector4f>> vertices = GatherVertices(skeleton, meshes, bodyOfJoint, chosen.size());

   // Each body's parent body: the body its joint's parent rides with. And the next body along from
   // each: down the limb from an upper arm or leg, and up the torso from the pelvis and spine.
   std::vector<int32_t> parentBody(chosen.size(), -1);
   std::vector<int32_t> nextBody(chosen.size(), -1);
   for (std::size_t body = 1; body < chosen.size(); ++body) {
      parentBody[body] = bodyOfJoint[parents[chosen[body].joint]];
      const ChosenBone& parent = chosen[static_cast<std::size_t>(parentBody[body])];
      const BoneRole role = chosen[body].role;
      const bool isNextAlongLimb = (parent.role == BoneRole::UpperArm && role == BoneRole::LowerArm) || (parent.role == BoneRole::UpperLeg && role == BoneRole::LowerLeg);
      const bool isNextUpTorso = (parent.role == BoneRole::Pelvis || parent.role == BoneRole::Spine) && (role == BoneRole::Spine || role == BoneRole::Neck);
      if ((isNextAlongLimb || isNextUpTorso) && nextBody[static_cast<std::size_t>(parentBody[body])] < 0) {
         nextBody[static_cast<std::size_t>(parentBody[body])] = static_cast<int32_t>(body);
      }
   }

   // A direction in model space, in the joint's frame: its rotation, not its scale.
   const auto toJointDirection = [&](const uint16_t joint, const rtm::vector4f direction) {
      return rtm::vector_normalize3(rtm::quat_mul_vector3(direction, rtm::quat_conjugate(modelRest[joint].rotation)));
   };
   const auto toJointPoint = [&](const uint16_t joint, const rtm::vector4f point) {
      return rtm::quat_mul_vector3(rtm::vector_sub(point, modelRest[joint].translation), rtm::quat_conjugate(modelRest[joint].rotation));
   };

   RagdollDefinition ragdoll{
      .jointFriction = s_JointFriction,
      .relaxedHertz = s_RelaxedHertz,
      .relaxedDampingRatio = s_RelaxedDampingRatio,
      .limitFriction = s_LimitFriction,
      .softLimitAngle = s_SoftLimitAngle,
   };
   std::vector<Capsule> capsules;
   std::vector<rtm::vector4f> boneEnds;
   for (std::size_t body = 0; body < chosen.size(); ++body) {
      const ChosenBone& bone = chosen[body];
      const rtm::vector4f position = GetPosition(skeleton, bone.joint);
      // The direction of the joint's bone, and how far the body reaches along it: to the next body
      // along, or for the last body of a limb or the neck, to the furthest joint riding with it (a
      // fingertip, a toe, the top of the head). A torso joint with no next body points up.
      const bool isTorso = bone.role == BoneRole::Pelvis || bone.role == BoneRole::Spine;
      const float boneLength = skeleton.GetJointLengths()[bone.joint];
      rtm::vector4f boneDirection = frame.up;
      float reach = boneLength;
      if (nextBody[body] >= 0) {
         const rtm::vector4f toNext = rtm::vector_sub(GetPosition(skeleton, chosen[static_cast<std::size_t>(nextBody[body])].joint), position);
         boneDirection = NormalizeOr(toNext, boneDirection);
         reach = rtm::vector_length3(toNext);
      } else if (!isTorso) {
         if (const std::optional<uint16_t> child = FindFirstChild(skeleton, bone.joint)) {
            boneDirection = NormalizeOr(rtm::vector_sub(GetPosition(skeleton, *child), position), boneDirection);
         } else if (parents[bone.joint] != NoParent) {
            boneDirection = NormalizeOr(rtm::vector_sub(position, GetPosition(skeleton, parents[bone.joint])), boneDirection);
         }
         for (uint16_t joint = bone.joint + 1; joint < bodyOfJoint.size(); ++joint) {
            if (bodyOfJoint[joint] == static_cast<int32_t>(body)) {
               reach = std::max(reach, static_cast<float>(rtm::vector_dot3(rtm::vector_sub(GetPosition(skeleton, joint), position), boneDirection)));
            }
         }
      }

      // Vertices far from the bone are left out: a cloak or a strap skinned to the chest that hangs
      // to the floor, or a weapon slung across the back, belong to the body only loosely, and would
      // make its capsule enormous. "Far" is a good deal more than a limb or torso is thick.
      const rtm::vector4f boneEnd = rtm::vector_add(position, rtm::vector_mul(boneDirection, reach));
      const std::vector<rtm::vector4f> nearVertices = KeepNear(vertices[body], position, boneEnd, std::max(s_MinNearDistance, 0.75f * reach));

      const rtm::vector4f capsuleDirection = isTorso ? frame.left : boneDirection;
      // A torso capsule with nothing to fit spans the hips, about twice its bone's length wide.
      const Capsule capsule = FitCapsule(nearVertices, isTorso ? rtm::vector_sub(position, rtm::vector_mul(frame.left, boneLength)) : position, capsuleDirection, isTorso ? 2.0f * boneLength : boneLength);
      capsules.push_back(capsule);
      boneEnds.push_back(boneEnd);

      RagdollBone& added = ragdoll.bones.emplace_back();
      added.joint = skeleton.GetJointNames()[bone.joint];
      added.shape = {
         .type = RagdollShapeType::Capsule,
         .center = ToArray(toJointPoint(bone.joint, capsule.center)),
         .axis = ToArray(toJointDirection(bone.joint, capsule.axis)),
         .radius = capsule.radius,
         .halfLength = capsule.halfLength,
      };
      if (bone.role == BoneRole::Pelvis) {
         continue;
      }
      // The parent is the nearest joint above with a body. Every chosen joint but the hips is below
      // the hips, so there is always one.
      const uint16_t parent = chosen[static_cast<std::size_t>(parentBody[body])].joint;
      added.parent = skeleton.GetJointNames()[parent];

      // Step 3: limits by role. Ball joints twist about the bone.
      RagdollJoint& joint = added.constraint;
      joint.axis = ToArray(toJointDirection(bone.joint, boneDirection));
      switch (bone.role) {
         case BoneRole::Spine:
            // Box3D's sample: 35 degrees of swing, 17.5 of twist either way.
            joint.coneAngle = 35.0f * s_Degree;
            joint.lowerTwistAngle = -17.5f * s_Degree;
            joint.upperTwistAngle = 17.5f * s_Degree;
            break;
         case BoneRole::Neck:
            joint.coneAngle = 30.0f * s_Degree;
            joint.lowerTwistAngle = -17.5f * s_Degree;
            joint.upperTwistAngle = 17.5f * s_Degree;
            break;
         case BoneRole::UpperArm: {
            // The arm reaches from hanging down to above the shoulder, and from across the chest to
            // a little behind the back: more than 90 degrees from its bind direction in some
            // directions. A cone aimed out, forwards and slightly down, nearly as wide as Box3D
            // allows, lets the arm hang straight down and reach forwards and up, at the cost of
            // reaching fully overhead and far behind.
            const rtm::vector4f out = rtm::vector_mul(frame.left, bone.side);
            const rtm::vector4f center = rtm::vector_normalize3(rtm::vector_add(rtm::vector_add(out, frame.forward), rtm::vector_mul(frame.up, -0.3f)));
            joint.coneAngle = 85.0f * s_Degree;
            AimCone(joint, boneDirection, center, ToArray(toJointDirection(bone.joint, center)));
            // Box3D's sample.
            joint.lowerTwistAngle = -20.0f * s_Degree;
            joint.upperTwistAngle = 20.0f * s_Degree;
            break;
         }
         case BoneRole::UpperLeg: {
            // The thigh swings far forwards and only a little back, so its cone is aimed down and
            // forwards, halfway between.
            const rtm::vector4f center = rtm::vector_normalize3(rtm::vector_sub(frame.forward, frame.up));
            joint.coneAngle = 60.0f * s_Degree;
            AimCone(joint, boneDirection, center, ToArray(toJointDirection(bone.joint, center)));
            // Box3D's sample.
            joint.lowerTwistAngle = -10.0f * s_Degree;
            joint.upperTwistAngle = 10.0f * s_Degree;
            break;
         }
         case BoneRole::LowerArm:
         case BoneRole::LowerLeg: {
            // A hinge about the axle across the limb, signed so that bending (a forearm towards the
            // front, a shin towards the back) is a positive angle: the axle is the cross product of
            // the upper limb's direction and the way the limb bends.
            const bool isKnee = bone.role == BoneRole::LowerLeg;
            const rtm::vector4f upperDirection = NormalizeOr(rtm::vector_sub(position, GetPosition(skeleton, parent)), boneDirection);
            const rtm::vector4f bendDirection = isKnee ? rtm::vector_neg(frame.forward) : frame.forward;
            const rtm::vector4f axle = NormalizeOr(rtm::vector_cross3(upperDirection, bendDirection), rtm::vector_mul(frame.left, isKnee ? 1.0f : -bone.side));
            // How bent the limb is in the bind pose: the limits run from straight to fully bent,
            // measured from there.
            const float bindBend = SignedAngle(upperDirection, boneDirection, axle);
            const float maxBend = isKnee ? s_KneeMaxBend : s_ElbowMaxBend;
            joint.type = RagdollJointType::Hinge;
            joint.axis = ToArray(toJointDirection(bone.joint, axle));
            joint.lowerAngle = std::clamp(-bindBend, -MaxRagdollJointAngle, 0.0f);
            joint.upperAngle = std::clamp(maxBend - bindBend, joint.lowerAngle, MaxRagdollJointAngle);
            // Step 4: the relaxed bend, as a turn about the axle from the bind pose.
            const float relaxed = std::clamp((isKnee ? s_KneeRelaxedBend : s_ElbowRelaxedBend) - bindBend, joint.lowerAngle, joint.upperAngle);
            const rtm::quatf relaxedRotation = rtm::quat_from_axis_angle(rtm::vector_load3(joint.axis.data()), relaxed);
            added.relaxedRotation = {rtm::quat_get_x(relaxedRotation), rtm::quat_get_y(relaxedRotation), rtm::quat_get_z(relaxedRotation), rtm::quat_get_w(relaxedRotation)};
            break;
         }
         case BoneRole::Pelvis:
            break;
      }
   }
   SetDensities(chosen, capsules, boneEnds, frame.up, ragdoll);
   CheckRagdollDefinition(ragdoll);
   return ragdoll;
}

}
