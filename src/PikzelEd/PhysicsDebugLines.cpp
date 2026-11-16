#include "PikzelEd/PhysicsDebugLines.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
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

// Line segments in a whole circle.
constexpr int s_CircleSegments = 32;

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
void AddArc(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const rtm::vector4f u, const rtm::vector4f v, const float radius, const float start, const float sweep, const std::array<float, 4>& color) {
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


void AddBox(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const rtm::vector4f halfExtents, const std::array<float, 4>& color) {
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
void AddRamp(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const rtm::vector4f halfExtents, const std::array<float, 4>& color) {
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


void AddSphere(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const float radius, const std::array<float, 4>& color) {
   AddArc(lines, frame, centre, s_X, s_Y, radius, 0.0f, 2.0f * Pi, color);
   AddArc(lines, frame, centre, s_Y, s_Z, radius, 0.0f, 2.0f * Pi, color);
   AddArc(lines, frame, centre, s_Z, s_X, radius, 0.0f, 2.0f * Pi, color);
}


// A capsule along the frame's Y axis, between the centres of its hemispheres.
void AddCapsule(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f lower, const rtm::vector4f upper, const float radius, const std::array<float, 4>& color) {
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
void AddRoundHull(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const float bottomRadius, const float topRadius, const float height, const rtm::vector4f scale, const std::array<float, 4>& color) {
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
void AddTorus(std::vector<DebugLine>& lines, const Frame& frame, const rtm::vector4f centre, const float radius, const float tubeRadius, const rtm::vector4f scale, const std::array<float, 4>& color) {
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


float GetLargestAxis(const rtm::vector4f scale) {
   return std::max({std::abs(rtm::vector_get_x(scale)), std::abs(rtm::vector_get_y(scale)), std::abs(rtm::vector_get_z(scale))});
}


// A cross of two lines along the ground (the world's X and Z), centred on the point.
void AddGroundCross(std::vector<DebugLine>& lines, const rtm::vector4f centre, const float size, const std::array<float, 4>& color) {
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
void AddGroundProbe(std::vector<DebugLine>& lines, const CharacterGroundProbe& probe, const bool isGrounded, const float radius) {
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


const std::array<float, 4>& GetColor(const RigidBody* body) {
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


void AddPhysicsLines(const Scene& scene, const PhysicsWorld& physics, std::vector<DebugLine>& lines) {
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
}

}
