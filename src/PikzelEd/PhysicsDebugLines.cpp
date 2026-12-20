#include "PikzelEd/PhysicsDebugLines.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Physics/CollisionMesh.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/CollisionMeshSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <exception>
#include <numbers>
#include <optional>
#include <ranges>
#include <span>
#include <utility>

namespace Pikzel {

namespace {

// The colors of each kind of collider, linear.
constexpr std::array<float, 4> s_StaticColor = {0.6f, 0.6f, 0.6f, 1.0f};
constexpr std::array<float, 4> s_KinematicColor = {0.3f, 0.6f, 1.0f, 1.0f};
constexpr std::array<float, 4> s_DynamicColor = {1.0f, 0.6f, 0.2f, 1.0f};
constexpr std::array<float, 4> s_CharacterColor = {0.3f, 1.0f, 0.4f, 1.0f};
// Sensors, whatever body they are on: nothing collides with them, so they are told apart from
// the solid shapes around them.
constexpr std::array<float, 4> s_SensorColor = {1.0f, 0.3f, 0.9f, 1.0f};
// The colors of a character's ground probe (see AddGroundProbe).
constexpr std::array<float, 4> s_ProbeGroundedColor = {0.3f, 1.0f, 0.4f, 1.0f};
constexpr std::array<float, 4> s_ProbeSteepColor = {1.0f, 0.25f, 0.2f, 1.0f};
constexpr std::array<float, 4> s_ProbeIdleColor = {0.5f, 0.5f, 0.5f, 1.0f};
constexpr std::array<float, 4> s_ProbeRestColor = {1.0f, 0.9f, 0.2f, 1.0f};
// The colors of joints (see AddJoint): their frame and limits, the line to the body they connect
// to, and a joint that has broken.
constexpr std::array<float, 4> s_JointColor = {1.0f, 0.85f, 0.1f, 1.0f};
constexpr std::array<float, 4> s_JointLimitColor = {0.2f, 0.9f, 1.0f, 1.0f};
constexpr std::array<float, 4> s_JointLinkColor = {0.55f, 0.5f, 0.3f, 1.0f};
constexpr std::array<float, 4> s_JointBrokenColor = {1.0f, 0.2f, 0.2f, 1.0f};
// The size of a joint's drawing in the world, in metres: the length of its axis, and the radius of
// its limit arcs.
constexpr float s_JointSize = 0.3f;

// Line segments in a whole circle.
constexpr int s_CircleSegments = 32;

// The most triangles of a collision mesh drawn. Lines are gathered anew each frame, so a level's
// hundreds of thousands would cost more to draw than the level, and show nothing but color.
constexpr std::size_t s_MaxDrawnTriangles = 20'000;

constexpr float Pi = std::numbers::pi_v<float>;


// Draws in a frame: points are given in the frame's local space, already scaled, and taken to world
// space by its rotation and translation.
struct Frame {
   rtm::vector4f translation;
   rtm::quatf rotation;

   rtm::vector4f ToWorld(const rtm::vector4f point) const {
      return rtm::vector_add(translation, rtm::quat_mul_vector3(point, rotation));
   }
};


// Adds an arc of radius about centre, in the plane of the unit axes u and v, from angle start
// through sweep (radians, from u towards v).
void
AddArc(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const rtm::vector4f u, const rtm::vector4f v, const float radius, const float start, const float sweep, const std::array<float, 4>& color) {
   const int segments = std::max(static_cast<int>(std::ceil(s_CircleSegments * std::abs(sweep) / (2.0f * Pi))), 1);
   const auto pointAt = [&](const int i) {
      const float angle = start + sweep * static_cast<float>(i) / static_cast<float>(segments);
      const rtm::vector4f offset = rtm::vector_add(rtm::vector_mul(u, radius * std::cos(angle)), rtm::vector_mul(v, radius * std::sin(angle)));
      return frame.ToWorld(rtm::vector_add(centre, offset));
   };
   rtm::vector4f previous = pointAt(0);
   for (int i = 1; i <= segments; ++i) {
      const rtm::vector4f next = pointAt(i);
      lines.push_back({.from = previous, .to = next, .color = color});
      previous = next;
   }
}


const rtm::vector4f s_X = rtm::vector_set(1.0f, 0.0f, 0.0f);
const rtm::vector4f s_Y = rtm::vector_set(0.0f, 1.0f, 0.0f);
const rtm::vector4f s_Z = rtm::vector_set(0.0f, 0.0f, 1.0f);


void
AddBox(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const rtm::vector4f halfExtents, const std::array<float, 4>& color) {
   // Corner i has the positive extent on axis k where bit k of i is set.
   std::array<rtm::vector4f, 8> corners;
   for (int i = 0; i < 8; ++i) {
      const rtm::vector4f sign = rtm::vector_set((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f);
      corners[i] = frame.ToWorld(rtm::vector_add(centre, rtm::vector_mul(halfExtents, sign)));
   }
   // Each edge joins two corners that differ in one bit.
   for (int i = 0; i < 8; ++i) {
      for (const int bit : {1, 2, 4}) {
         if ((i & bit) == 0) {
            lines.push_back({.from = corners[i], .to = corners[i | bit], .color = color});
         }
      }
   }
}


// A ramp in the box's bounds: its bottom, its upright back, and the slope's edges down each side
// to the front.
void
AddRamp(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const rtm::vector4f halfExtents, const std::array<float, 4>& color) {
   const auto corner = [&](const float x, const float y, const float z) {
      return frame.ToWorld(rtm::vector_add(centre, rtm::vector_mul(halfExtents, rtm::vector_set(x, y, z))));
   };
   const std::array<std::array<rtm::vector4f, 2>, 9> edges = {{
      {corner(-1, -1, -1), corner(1, -1, -1)},
      {corner(1, -1, -1), corner(1, -1, 1)},
      {corner(1, -1, 1), corner(-1, -1, 1)},
      {corner(-1, -1, 1), corner(-1, -1, -1)},
      {corner(-1, -1, -1), corner(-1, 1, -1)},
      {corner(1, -1, -1), corner(1, 1, -1)},
      {corner(-1, 1, -1), corner(1, 1, -1)},
      {corner(-1, 1, -1), corner(-1, -1, 1)},
      {corner(1, 1, -1), corner(1, -1, 1)},
   }};
   for (const auto& [from, to] : edges) {
      lines.push_back({.from = from, .to = to, .color = color});
   }
}


void
AddSphere(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const float radius, const std::array<float, 4>& color) {
   AddArc(lines, frame, centre, s_X, s_Y, radius, 0.0f, 2.0f * Pi, color);
   AddArc(lines, frame, centre, s_Y, s_Z, radius, 0.0f, 2.0f * Pi, color);
   AddArc(lines, frame, centre, s_Z, s_X, radius, 0.0f, 2.0f * Pi, color);
}


// A capsule along the frame's Y axis, between the centres of its hemispheres.
void
AddCapsule(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f lower, const rtm::vector4f upper, const float radius, const std::array<float, 4>& color) {
   AddArc(lines, frame, lower, s_X, s_Z, radius, 0.0f, 2.0f * Pi, color);
   AddArc(lines, frame, upper, s_X, s_Z, radius, 0.0f, 2.0f * Pi, color);
   for (const rtm::vector4f side : {s_X, s_Z}) {
      AddArc(lines, frame, upper, side, s_Y, radius, 0.0f, Pi, color);
      AddArc(lines, frame, lower, side, s_Y, radius, Pi, Pi, color);
      for (const float sign : {-1.0f, 1.0f}) {
         const rtm::vector4f offset = rtm::vector_mul(side, sign * radius);
         lines.push_back({.from = frame.ToWorld(rtm::vector_add(lower, offset)), .to = frame.ToWorld(rtm::vector_add(upper, offset)), .color = color});
      }
   }
}


// A cylinder or cone along the frame's Y axis, centred on centre, as its hull is built: rings
// around the bottom and top (a point at the top for a cone), scaled along each axis, joined by four
// lines down the sides.
void
AddRoundHull(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const float bottomRadius, const float topRadius, const float height, const rtm::vector4f scale, const std::array<float, 4>& color) {
   const rtm::vector4f u = rtm::vector_mul(s_X, scale);
   const rtm::vector4f v = rtm::vector_mul(s_Z, scale);
   const rtm::vector4f along = rtm::vector_mul(s_Y, 0.5f * height * rtm::vector_get_y(scale));
   const rtm::vector4f bottom = rtm::vector_sub(centre, along);
   const rtm::vector4f top = rtm::vector_add(centre, along);
   AddArc(lines, frame, bottom, u, v, bottomRadius, 0.0f, 2.0f * Pi, color);
   if (topRadius > 0.0f) {
      AddArc(lines, frame, top, u, v, topRadius, 0.0f, 2.0f * Pi, color);
   }
   for (const rtm::vector4f side : {u, rtm::vector_neg(u), v, rtm::vector_neg(v)}) {
      lines.push_back({.from = frame.ToWorld(rtm::vector_add(bottom, rtm::vector_mul(side, bottomRadius))), .to = frame.ToWorld(rtm::vector_add(top, rtm::vector_mul(side, topRadius))), .color = color});
   }
}


// A torus in the frame's XZ plane: the circle through the middle of its tube, scaled along each
// axis, traced by four lines around the tube's outside, top, inside and bottom, with the tube's
// cross-section drawn at four places around the ring.
void
AddTorus(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const float radius, const float tubeRadius, const rtm::vector4f scale, const std::array<float, 4>& color) {
   const auto ringPoint = [&](const float angle) {
      return rtm::vector_mul(rtm::vector_add(centre, rtm::vector_set(radius * std::cos(angle), 0.0f, radius * std::sin(angle))), scale);
   };
   // Outwards from the ring's centre, along the ground.
   const auto outward = [&](const rtm::vector4f point) {
      const rtm::vector4f flat = rtm::vector_sub(point, rtm::vector_mul(centre, scale));
      const rtm::vector4f horizontal = rtm::vector_set(rtm::vector_get_x(flat), 0.0f, rtm::vector_get_z(flat));
      const float length = rtm::vector_length3(horizontal);
      return length > 1e-6f ? rtm::vector_div(horizontal, rtm::vector_set(length)) : s_X;
   };
   for (int i = 0; i < s_CircleSegments; ++i) {
      const float a0 = 2.0f * Pi * static_cast<float>(i) / static_cast<float>(s_CircleSegments);
      const float a1 = 2.0f * Pi * static_cast<float>(i + 1) / static_cast<float>(s_CircleSegments);
      const rtm::vector4f p0 = ringPoint(a0);
      const rtm::vector4f p1 = ringPoint(a1);
      const rtm::vector4f o0 = rtm::vector_mul(outward(p0), tubeRadius);
      const rtm::vector4f o1 = rtm::vector_mul(outward(p1), tubeRadius);
      const rtm::vector4f up = rtm::vector_mul(s_Y, tubeRadius);
      for (const auto& [d0, d1] : {std::pair{o0, o1}, std::pair{rtm::vector_neg(o0), rtm::vector_neg(o1)}, std::pair{up, up}, std::pair{rtm::vector_neg(up), rtm::vector_neg(up)}}) {
         lines.push_back({.from = frame.ToWorld(rtm::vector_add(p0, d0)), .to = frame.ToWorld(rtm::vector_add(p1, d1)), .color = color});
      }
   }
   for (int i = 0; i < 4; ++i) {
      const rtm::vector4f point = ringPoint(Pi / 2.0f * static_cast<float>(i));
      AddArc(lines, frame, point, outward(point), s_Y, tubeRadius, 0.0f, 2.0f * Pi, color);
   }
}


float
GetLargestAxis(const rtm::vector4f scale) {
   return std::max({std::abs(rtm::vector_get_x(scale)), std::abs(rtm::vector_get_y(scale)), std::abs(rtm::vector_get_z(scale))});
}


// A cross of two lines along the ground (the world's X and Z), centred on the point.
void
AddGroundCross(std::vector<DebugLine>& lines, const rtm::vector4f centre, const float size, const std::array<float, 4>& color) {
   for (const rtm::vector4f axis : {rtm::vector_set(size, 0.0f, 0.0f), rtm::vector_set(0.0f, 0.0f, size)}) {
      lines.push_back({.from = rtm::vector_sub(centre, axis), .to = rtm::vector_add(centre, axis), .color = color});
   }
}


// Draws a character's ground spring: its ray, down from the capsule's lower hemisphere to where it
// hit, in green if that grounded the character, red if the ground was too steep to stand on, or
// grey if it did not ground it (it hit nothing, or the character is jumping); the rest of its
// reach in grey; and a yellow cross where the ground would be with the spring at rest. The gap
// between the yellow cross and where the ray hit is how far the spring is squashed (hit above the
// cross) or stretched (below), and so which way it is pushing.
void
AddGroundProbe(std::vector<DebugLine>& lines, const CharacterGroundProbe& probe, const bool isGrounded, const float radius) {
   const float crossSize = 0.5f * radius;
   if (probe.hit) {
      const std::array<float, 4>& color = isGrounded ? s_ProbeGroundedColor : (probe.isWalkable ? s_ProbeIdleColor : s_ProbeSteepColor);
      lines.push_back({.from = probe.origin, .to = *probe.hit, .color = color});
      lines.push_back({.from = *probe.hit, .to = probe.end, .color = s_ProbeIdleColor});
      AddGroundCross(lines, *probe.hit, 0.5f * crossSize, color);
   } else {
      lines.push_back({.from = probe.origin, .to = probe.end, .color = s_ProbeIdleColor});
   }
   AddGroundCross(lines, probe.rest, crossSize, s_ProbeRestColor);
}


Frame
ToFrame(const JointFrame& frame) {
   return {.translation = frame.position, .rotation = frame.rotation};
}


// A joint's frames in the world, as the components place them, for when the physics world has
// none: while the scene is edited, or while the joint waits for its bodies. Both frames are on the
// entity, as they are when the joint is built, except a distance joint's second end, which is its
// ConnectedAnchor on the connected entity, or in the world.
template<typename T>
JointPose
ComputeJointPose(const Scene& scene, const Entity entity, const T& joint, const Entity connected) {
   const Transform world = scene.ComputeWorldTransform(entity);
   const JointFrame local = GetJointFrame(joint, world.Scale);
   const JointFrame frame{.position = rtm::vector_add(world.Translation, rtm::quat_mul_vector3(local.position, world.Rotation)), .rotation = rtm::quat_mul(local.rotation, world.Rotation)};
   JointPose pose{.connected = frame, .entity = frame};
   if constexpr (std::same_as<T, DistanceJoint>) {
      pose.connected.position = joint.ConnectedAnchor;
      if (!connected.IsNull()) {
         const Transform connectedWorld = scene.ComputeWorldTransform(connected);
         pose.connected.position = rtm::vector_add(connectedWorld.Translation, rtm::quat_mul_vector3(rtm::vector_mul(joint.ConnectedAnchor, connectedWorld.Scale), connectedWorld.Rotation));
      }
   }
   return pose;
}


// A small cross of the frame's three axes at its origin: the pivot.
void
AddPivot(std::vector<DebugLine>& lines, const Frame& frame, const float size, const std::array<float, 4>& color) {
   for (const rtm::vector4f axis : {s_X, s_Y, s_Z}) {
      lines.push_back({.from = frame.ToWorld(rtm::vector_mul(axis, -size)), .to = frame.ToWorld(rtm::vector_mul(axis, size)), .color = color});
   }
}


// The lines for one kind of joint's limits, in its frames (see JointPose): the range of angles
// or translations is drawn on the connected frame, which the limits are measured from, and the
// entity's frame shows where in it the joint is now.

void
AddJointLimits(std::vector<DebugLine>& lines, const HingeJoint& joint, const Frame& connected, const Frame& entity) {
   // Angles turn about Z, from X towards Y. The line along the entity's X is the hinge's angle.
   lines.push_back({.from = entity.ToWorld(rtm::vector_zero()), .to = entity.ToWorld(rtm::vector_mul(s_X, s_JointSize)), .color = s_JointColor});
   if (joint.IsLimitEnabled) {
      const float lower = std::min(joint.LowerAngle, joint.UpperAngle);
      AddArc(lines, connected, rtm::vector_zero(), s_X, s_Y, s_JointSize, lower, std::abs(joint.UpperAngle - joint.LowerAngle), s_JointLimitColor);
   }
}


void
AddJointLimits(std::vector<DebugLine>& lines, const SliderJoint& joint, const Frame& connected, const Frame&) {
   if (joint.IsLimitEnabled) {
      const rtm::vector4f lower = connected.ToWorld(rtm::vector_mul(s_Z, joint.LowerTranslation));
      const rtm::vector4f upper = connected.ToWorld(rtm::vector_mul(s_Z, joint.UpperTranslation));
      lines.push_back({.from = lower, .to = upper, .color = s_JointLimitColor});
      for (const float end : {joint.LowerTranslation, joint.UpperTranslation}) {
         AddArc(lines, connected, rtm::vector_mul(s_Z, end), s_X, s_Y, 0.25f * s_JointSize, 0.0f, 2.0f * Pi, s_JointLimitColor);
      }
   }
}


void
AddJointLimits(std::vector<DebugLine>& lines, const BallJoint& joint, const Frame& connected, const Frame& entity) {
   // The cone: lines from the pivot at the cone's angle from Z, and the circle they end on.
   if (joint.IsConeLimitEnabled) {
      const float angle = std::clamp(joint.ConeAngle, 0.0f, Pi);
      const rtm::vector4f centre = rtm::vector_mul(s_Z, s_JointSize * std::cos(angle));
      const float radius = s_JointSize * std::sin(angle);
      AddArc(lines, connected, centre, s_X, s_Y, radius, 0.0f, 2.0f * Pi, s_JointLimitColor);
      for (const rtm::vector4f across : {s_X, s_Y, rtm::vector_neg(s_X), rtm::vector_neg(s_Y)}) {
         lines.push_back({.from = connected.ToWorld(rtm::vector_zero()), .to = connected.ToWorld(rtm::vector_add(centre, rtm::vector_mul(across, radius))), .color = s_JointLimitColor});
      }
   }
   // The twist range about the entity's own axis, with its X axis showing the twist now.
   lines.push_back({.from = entity.ToWorld(rtm::vector_zero()), .to = entity.ToWorld(rtm::vector_mul(s_X, 0.5f * s_JointSize)), .color = s_JointColor});
   if (joint.IsTwistLimitEnabled) {
      const float lower = std::min(joint.LowerTwistAngle, joint.UpperTwistAngle);
      AddArc(lines, Frame{.translation = entity.translation, .rotation = connected.rotation}, rtm::vector_zero(), s_X, s_Y, 0.5f * s_JointSize, lower, std::abs(joint.UpperTwistAngle - joint.LowerTwistAngle), s_JointLimitColor);
   }
}


void
AddJointLimits(std::vector<DebugLine>&, const FixedJoint&, const Frame&, const Frame&) {
   // Nothing moves: the pivot is all there is to show.
}


void
AddJointLimits(std::vector<DebugLine>& lines, const DistanceJoint& joint, const Frame& connected, const Frame& entity) {
   // The joint's two ends, joined; with the limit on, a ring around the far end at each length.
   const rtm::vector4f from = entity.ToWorld(rtm::vector_zero());
   const rtm::vector4f to = connected.ToWorld(rtm::vector_zero());
   lines.push_back({.from = from, .to = to, .color = s_JointColor});
   AddPivot(lines, connected, 0.25f * s_JointSize, s_JointColor);
   if (joint.IsLimitEnabled) {
      const rtm::vector4f direction = rtm::vector_normalize3(rtm::vector_sub(from, to), s_Y);
      const rtm::vector4f across = rtm::vector_normalize3(rtm::vector_cross3(direction, std::abs(rtm::vector_get_y(direction)) < 0.9f ? s_Y : s_X));
      const rtm::vector4f other = rtm::vector_cross3(direction, across);
      const Frame world{.translation = to, .rotation = rtm::quat_identity()};
      for (const float length : {joint.MinLength, joint.MaxLength}) {
         AddArc(lines, world, rtm::vector_mul(direction, length), across, other, 0.25f * s_JointSize, 0.0f, 2.0f * Pi, s_JointLimitColor);
      }
   }
}


void
AddJointLimits(std::vector<DebugLine>& lines, const WheelJoint& joint, const Frame& connected, const Frame&) {
   // The suspension slides along the connected frame's X.
   if (joint.IsSuspensionLimitEnabled) {
      lines.push_back({.from = connected.ToWorld(rtm::vector_mul(s_X, joint.LowerSuspension)), .to = connected.ToWorld(rtm::vector_mul(s_X, joint.UpperSuspension)), .color = s_JointLimitColor});
   }
}


// Draws a joint: a cross at its pivot, its axis (the frame's Z) as a line out of it, its limits,
// and a dim line from the pivot to the body it connects to. While the scene plays, the frames are
// the simulation's (PhysicsWorld::InspectJoint), so the limits stay with the connected body and
// the entity's frame turns within them; otherwise they come from the components, as they would be
// built. A broken joint, or one that cannot be built yet, is drawn from its components, in red if
// it is broken.
template<typename T>
void
AddJoint(std::vector<DebugLine>& lines, const Scene& scene, const PhysicsWorld& physics, const Entity entity, const T& joint, const JointType type) {
   const Entity connected = joint.ConnectedBody.Value != 0 ? scene.FindEntity(joint.ConnectedBody) : Entity{};
   const std::optional<JointPose> simulated = physics.InspectJoint(entity, type);
   const JointPose pose = simulated ? *simulated : ComputeJointPose(scene, entity, joint, connected);
   const Frame connectedFrame = ToFrame(pose.connected);
   const Frame entityFrame = ToFrame(pose.entity);
   const std::array<float, 4>& color = joint.IsBroken ? s_JointBrokenColor : s_JointColor;

   AddPivot(lines, entityFrame, 0.25f * s_JointSize, color);
   if constexpr (requires { joint.Axis; }) {
      lines.push_back({.from = entityFrame.ToWorld(rtm::vector_zero()), .to = entityFrame.ToWorld(rtm::vector_mul(s_Z, s_JointSize)), .color = color});
   }
   if (!joint.IsBroken) {
      AddJointLimits(lines, joint, connectedFrame, entityFrame);
   }
   if (!connected.IsNull() && type != JointType::Distance) {
      lines.push_back({.from = entityFrame.ToWorld(rtm::vector_zero()), .to = scene.ComputeWorldTransform(connected).Translation, .color = s_JointLinkColor});
   }
}


// Adds a collision mesh's hull or triangles, scaled as PhysicsWorld scales them.
void
AddCollisionMesh(std::vector<DebugLine>& lines, const Frame& frame, const CollisionMesh& mesh, const bool isHull, const rtm::vector4f scale, const std::array<float, 4>& color) {
   if (!isHull && GetTriangleCount(mesh) > s_MaxDrawnTriangles) {
      const rtm::vector4f boundsMin = rtm::vector_load3(mesh.boundsMin.data());
      const rtm::vector4f boundsMax = rtm::vector_load3(mesh.boundsMax.data());
      const rtm::vector4f halfScale = rtm::vector_mul(scale, 0.5f);
      AddBox(lines, frame, rtm::vector_mul(rtm::vector_add(boundsMin, boundsMax), halfScale), rtm::vector_mul(rtm::vector_sub(boundsMax, boundsMin), halfScale), color);
      return;
   }
   std::vector<CollisionMeshEdge> edges;
   if (isHull) {
      ListHullEdges(mesh, edges);
   } else {
      ListTriangleEdges(mesh, edges);
   }
   const auto place = [&](const std::array<float, 3>& point) {
      return frame.ToWorld(rtm::vector_mul(rtm::vector_load3(point.data()), scale));
   };
   for (const CollisionMeshEdge& edge : edges) {
      lines.push_back({.from = place(edge.from), .to = place(edge.to), .color = color});
   }
}


template<typename T>
void
AddJointsOf(std::vector<DebugLine>& lines, const Scene& scene, const PhysicsWorld& physics, const JointType type) {
   scene.Each<const T>([&](const Entity entity, const T& joint) {
      AddJoint(lines, scene, physics, entity, joint, type);
   });
}


const std::array<float, 4>&
GetColor(const RigidBody* body) {
   if (body == nullptr) {
      return s_StaticColor;
   }
   switch (body->Type) {
      case BodyType::Static:
         return s_StaticColor;
      case BodyType::Kinematic:
         return s_KinematicColor;
      case BodyType::Dynamic:
         return s_DynamicColor;
   }
   return s_StaticColor;
}

}


void
AddPhysicsLines(const Scene& scene, const PhysicsWorld& physics, CollisionMeshSystem& meshes, std::vector<DebugLine>& lines) {
   // Sized as PhysicsWorld sizes the shapes it builds (see Collider): the box scales along each
   // axis, and spheres and capsules stay round.
   scene.Each<const Collider>([&](const Entity entity, const Collider& collider) {
      const Transform world = scene.ComputeWorldTransform(entity);
      const Frame frame{.translation = world.Translation, .rotation = world.Rotation};
      const rtm::vector4f centre = rtm::vector_mul(collider.Center, world.Scale);
      const std::array<float, 4>& color = collider.IsSensor ? s_SensorColor : GetColor(scene.TryGet<RigidBody>(entity));
      const float radius = collider.Radius * GetLargestAxis(world.Scale);
      switch (collider.Shape) {
         case ColliderShape::Box:
            AddBox(lines, frame, centre, rtm::vector_abs(rtm::vector_mul(collider.HalfExtents, world.Scale)), color);
            break;
         case ColliderShape::Ramp:
            // Signed, as PhysicsWorld builds it: a mirrored ramp faces the other way.
            AddRamp(lines, frame, centre, rtm::vector_mul(collider.HalfExtents, world.Scale), color);
            break;
         case ColliderShape::Sphere:
            AddSphere(lines, frame, centre, radius, color);
            break;
         case ColliderShape::Capsule: {
            const float halfLength = std::max(0.5f * collider.Height * std::abs(rtm::vector_get_y(world.Scale)) - radius, 0.0f);
            const rtm::vector4f along = rtm::vector_mul(s_Y, halfLength);
            AddCapsule(lines, frame, rtm::vector_sub(centre, along), rtm::vector_add(centre, along), radius, color);
            break;
         }
         case ColliderShape::Cylinder:
         case ColliderShape::Cone: {
            const rtm::vector4f hullScale = rtm::vector_max(rtm::vector_abs(world.Scale), rtm::vector_set(0.001f));
            const float topRadius = collider.Shape == ColliderShape::Cylinder ? collider.Radius : 0.0f;
            AddRoundHull(lines, frame, centre, collider.Radius, topRadius, collider.Height, hullScale, color);
            break;
         }
         case ColliderShape::Torus:
            AddTorus(lines, frame, collider.Center, collider.Radius, collider.TubeRadius * GetLargestAxis(world.Scale), world.Scale, color);
            break;
         case ColliderShape::ConvexHull:
         case ColliderShape::Mesh:
            if (const CollisionMesh* mesh = meshes.Find(collider.Mesh)) {
               // A mesh on a body that moves collides as its hull.
               const RigidBody* body = scene.TryGet<RigidBody>(entity);
               const bool isHull = collider.Shape == ColliderShape::ConvexHull || (body != nullptr && body->Type != BodyType::Static);
               AddCollisionMesh(lines, frame, *mesh, isHull, world.Scale, color);
            }
            break;
      }
   });

   // A character's capsule stays upright whichever way it faces, and is not scaled.
   scene.Each<const CharacterController>([&](const Entity entity, const CharacterController& controller) {
      const Frame frame{.translation = scene.ComputeWorldTransform(entity).Translation, .rotation = rtm::quat_identity()};
      const CharacterCapsule capsule = GetCharacterCapsule(controller);
      AddCapsule(lines, frame, rtm::vector_mul(s_Y, capsule.lowerCenter), rtm::vector_mul(s_Y, capsule.upperCenter), capsule.radius, s_CharacterColor);
      // Only while the scene plays: the probe is cast by the physics world as the character moves.
      if (const std::optional<CharacterGroundProbe> probe = physics.InspectGroundProbe(entity)) {
         AddGroundProbe(lines, *probe, controller.IsGrounded, capsule.radius);
      }
   });

   AddJointsOf<HingeJoint>(lines, scene, physics, JointType::Hinge);
   AddJointsOf<SliderJoint>(lines, scene, physics, JointType::Slider);
   AddJointsOf<BallJoint>(lines, scene, physics, JointType::Ball);
   AddJointsOf<FixedJoint>(lines, scene, physics, JointType::Fixed);
   AddJointsOf<DistanceJoint>(lines, scene, physics, JointType::Distance);
   AddJointsOf<WheelJoint>(lines, scene, physics, JointType::Wheel);
}

namespace {

// A ragdoll's shapes, and the selected bone's.
constexpr std::array<float, 4> s_RagdollColor = {1.0f, 0.45f, 0.45f, 1.0f};
constexpr std::array<float, 4> s_RagdollSelectedColor = {1.0f, 1.0f, 1.0f, 1.0f};
// The size of a ragdoll joint's drawing, in metres before the character's scale: smaller than
// other joints' (s_JointSize), to fit between the limbs.
constexpr float s_RagdollJointSize = 0.1f;


rtm::vector4f
ToVector(const std::array<float, 3>& value) {
   return rtm::vector_set(value[0], value[1], value[2]);
}


rtm::quatf
ToQuat(const std::array<float, 4>& value) {
   return rtm::quat_normalize(rtm::quat_set(value[0], value[1], value[2], value[3]));
}


// The shortest rotation from unit vector from to unit vector to, exactly as Box3D's
// b3ComputeQuatBetweenUnitVectors finds it, including its choice of axis for opposite vectors, so
// that joint frames are drawn as PhysicsWorld builds them.
rtm::quatf
RotationBetween(const rtm::vector4f from, const rtm::vector4f to) {
   const rtm::vector4f middle = rtm::vector_mul(rtm::vector_add(from, to), 0.5f);
   if (rtm::vector_length_squared3(middle) > 1e-10f) {
      const rtm::vector4f axis = rtm::vector_cross3(from, middle);
      return rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), rtm::vector_dot3(from, middle)));
   }
   const float x = rtm::vector_get_x(from);
   const float y = rtm::vector_get_y(from);
   const float z = rtm::vector_get_z(from);
   return std::abs(x) > 0.5f ? rtm::quat_normalize(rtm::quat_set(y, -x, 0.0f, 0.0f)) : rtm::quat_normalize(rtm::quat_set(0.0f, z, -y, 0.0f));
}


void
AddRagdollShape(std::vector<DebugLine>& lines, const Frame& bone, const RagdollShape& shape, const float scale, const std::array<float, 4>& color) {
   const rtm::vector4f centre = rtm::vector_mul(ToVector(shape.center), scale);
   switch (shape.type) {
      case RagdollShapeType::Capsule: {
         // AddCapsule draws along Y, so Y is turned onto the capsule's axis.
         const Frame frame{.translation = bone.ToWorld(centre), .rotation = rtm::quat_mul(RotationBetween(s_Y, rtm::vector_normalize3(ToVector(shape.axis), s_Y)), bone.rotation)};
         const rtm::vector4f along = rtm::vector_mul(s_Y, scale * shape.halfLength);
         AddCapsule(lines, frame, rtm::vector_neg(along), along, scale * shape.radius, color);
         break;
      }
      case RagdollShapeType::Sphere:
         AddSphere(lines, bone, centre, scale * shape.radius, color);
         break;
      case RagdollShapeType::Box: {
         const Frame frame{.translation = bone.ToWorld(centre), .rotation = rtm::quat_mul(ToQuat(shape.rotation), bone.rotation)};
         AddBox(lines, frame, rtm::vector_zero(), rtm::vector_abs(rtm::vector_mul(ToVector(shape.halfExtents), scale)), color);
         break;
      }
   }
}


// A ragdoll joint, framed as PhysicsWorld::CreateRagdollJoint frames it: on the parent's side,
// the bind pose's rotation of the bone from its parent, turned towards coneAxis, then turned so
// that Z is the joint's axis; on the bone's side, only the last turn. Both are at the bone's
// joint. As for the other joints, the limits are drawn on the parent's frame, and the bone's frame
// (its axis, and its X for the twist or hinge angle) shows where in them the bone is now.
void
AddRagdollJoint(std::vector<DebugLine>& lines, const RagdollJoint& joint, const rtm::quatf bindRotation, const Frame& parent, const Frame& bone, const float size, const std::array<float, 4>& color) {
   const rtm::vector4f axis = rtm::vector_normalize3(ToVector(joint.axis), s_Y);
   const rtm::quatf axisRotation = RotationBetween(s_Z, axis);
   const rtm::quatf coneTurn = joint.type == RagdollJointType::Ball && joint.coneAxis ? RotationBetween(axis, rtm::vector_normalize3(ToVector(*joint.coneAxis), axis)) : rtm::quat_identity();
   // Box3D's parent * bind * coneTurn * axisRotation: rtm::quat_mul applies its first argument
   // first, so the order is reversed.
   const Frame onParent{.translation = bone.translation, .rotation = rtm::quat_mul(axisRotation, rtm::quat_mul(coneTurn, rtm::quat_mul(bindRotation, parent.rotation)))};
   const Frame onBone{.translation = bone.translation, .rotation = rtm::quat_mul(axisRotation, bone.rotation)};

   lines.push_back({.from = onBone.ToWorld(rtm::vector_zero()), .to = onBone.ToWorld(rtm::vector_mul(s_Z, size)), .color = color});
   lines.push_back({.from = onBone.ToWorld(rtm::vector_zero()), .to = onBone.ToWorld(rtm::vector_mul(s_X, 0.5f * size)), .color = color});
   switch (joint.type) {
      case RagdollJointType::Ball: {
         const float angle = std::clamp(joint.coneAngle, 0.0f, Pi);
         const rtm::vector4f centre = rtm::vector_mul(s_Z, size * std::cos(angle));
         const float radius = size * std::sin(angle);
         AddArc(lines, onParent, centre, s_X, s_Y, radius, 0.0f, 2.0f * Pi, s_JointLimitColor);
         for (const rtm::vector4f across : {s_X, s_Y, rtm::vector_neg(s_X), rtm::vector_neg(s_Y)}) {
            lines.push_back({.from = onParent.ToWorld(rtm::vector_zero()), .to = onParent.ToWorld(rtm::vector_add(centre, rtm::vector_mul(across, radius))), .color = s_JointLimitColor});
         }
         const float lower = std::min(joint.lowerTwistAngle, joint.upperTwistAngle);
         AddArc(lines, onParent, rtm::vector_zero(), s_X, s_Y, 0.5f * size, lower, std::abs(joint.upperTwistAngle - joint.lowerTwistAngle), s_JointLimitColor);
         break;
      }
      case RagdollJointType::Hinge: {
         const float lower = std::min(joint.lowerAngle, joint.upperAngle);
         AddArc(lines, onParent, rtm::vector_zero(), s_X, s_Y, size, lower, std::abs(joint.upperAngle - joint.lowerAngle), s_JointLimitColor);
         break;
      }
   }
}


// Draws one character's ragdoll, from its skeleton entity's pose.
void
AddRagdoll(std::vector<DebugLine>& lines, const Scene& scene, RagdollSystem& ragdolls, const Entity skeletonEntity, const RagdollDefinition& definition) {
   const SkeletonPose& pose = scene.Get<const SkeletonPose>(skeletonEntity);
   // The pose is in PoseSkeleton's joints once animation has run, and is Skeleton's rest pose
   // before it has.
   const bool isPosed = !pose.ModelPose.empty() && !pose.PoseSkeleton.IsNull();
   const SkeletonAsset* skeletonAsset = ragdolls.FindSkeleton(isPosed ? pose.PoseSkeleton : pose.Skeleton);
   if (skeletonAsset == nullptr) {
      return;
   }
   const Skeleton& skeleton = skeletonAsset->skeleton;
   const std::span<const rtm::vqvf> model = isPosed ? std::span<const rtm::vqvf>(pose.ModelPose) : skeleton.GetModelRestPose();
   if (const std::optional<PlacedRagdoll> placed = PlaceRagdoll(definition, skeleton, model, scene.ComputeWorldTransform(skeletonEntity))) {
      AddRagdollLines(definition, *placed, std::nullopt, lines);
   }
}

}


std::optional<PlacedRagdoll>
PlaceRagdoll(const RagdollDefinition& definition, const Skeleton& skeleton, const std::span<const rtm::vqvf> modelPose, const Transform& skeletonWorld) {
   if (definition.bones.empty() || modelPose.size() != skeleton.GetJointCount()) {
      return std::nullopt;
   }
   RagdollBinding binding;
   try {
      binding = BindRagdoll(definition, skeleton);
   } catch (const std::exception&) {
      return std::nullopt;
   }
   PlacedRagdoll placed{.bones = std::vector<Transform>(definition.bones.size()), .bindRotations = std::move(binding.bindRotations), .scale = GetLargestAxis(skeletonWorld.Scale)};
   for (size_t i = 0; i < placed.bones.size(); ++i) {
      // As the RagdollSystem places a bone's body: the joint's model transform carried through the
      // skeleton's world transform, leaving out scale.
      const rtm::vqvf& joint = modelPose[binding.joints[i]];
      placed.bones[i].Translation = rtm::vector_add(skeletonWorld.Translation, rtm::quat_mul_vector3(rtm::vector_mul(joint.translation, skeletonWorld.Scale), skeletonWorld.Rotation));
      placed.bones[i].Rotation = rtm::quat_normalize(rtm::quat_mul(joint.rotation, skeletonWorld.Rotation));
   }
   return placed;
}


void
AddRagdollLines(const RagdollDefinition& definition, const PlacedRagdoll& placed, const std::optional<uint32_t> selectedBone, std::vector<DebugLine>& lines) {
   const float scale = placed.scale;
   std::vector<Frame> bones(placed.bones.size());
   for (size_t i = 0; i < bones.size(); ++i) {
      bones[i] = {.translation = placed.bones[i].Translation, .rotation = placed.bones[i].Rotation};
   }
   for (size_t i = 0; i < bones.size(); ++i) {
      const RagdollBone& bone = definition.bones[i];
      const bool isSelected = selectedBone == i;
      AddRagdollShape(lines, bones[i], bone.shape, scale, isSelected ? s_RagdollSelectedColor : s_RagdollColor);
      if (bone.parent.empty()) {
         continue;
      }
      // A definition being edited may name a parent that is not (yet) a bone.
      const auto parent = std::ranges::find(definition.bones, bone.parent, &RagdollBone::joint);
      if (parent == definition.bones.end()) {
         continue;
      }
      const auto parentIndex = static_cast<size_t>(parent - definition.bones.begin());
      AddRagdollJoint(lines, bone.constraint, placed.bindRotations[i], bones[parentIndex], bones[i], (isSelected ? 2.0f : 1.0f) * s_RagdollJointSize * scale, isSelected ? s_RagdollSelectedColor : s_JointColor);
   }
}


void
AddRagdollLines(const Scene& scene, RagdollSystem& ragdolls, std::vector<DebugLine>& lines) {
   scene.Each<const Ragdoll>([&](const Entity entity, const Ragdoll& ragdoll) {
      const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
      if (skeletonEntity.IsNull()) {
         return;
      }
      if (const RagdollAsset* asset = ragdolls.FindRagdoll(ragdoll.Asset)) {
         AddRagdoll(lines, scene, ragdolls, skeletonEntity, asset->ragdoll);
      }
   });
}

}
