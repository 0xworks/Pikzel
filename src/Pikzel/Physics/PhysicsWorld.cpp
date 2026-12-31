#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Core/JobGroup.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Physics/Box3DConversions.h"
#include "Pikzel/Physics/Box3DJoints.h"
#include "Pikzel/Physics/CollisionFilters.h"
#include "Pikzel/Physics/CollisionMesh.h"
#include "Pikzel/Physics/KinematicCharacterMover.h"
#include "Pikzel/Physics/DynamicCharacterMover.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <box3d/box3d.h>
#include <box3d/collision.h>
#include <box3d/constants.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstring>
#include <format>
#include <memory>
#include <numbers>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace Pikzel {

using namespace Box3D;

namespace {

// The settings a body was built from. When any of them changes, the body is rebuilt: Box3D can
// change some of them in place, but rebuilding handles every change the same way, and edits are
// rare (a designer adjusting a collider while the game runs).
struct BodySettings {
   rtm::vector4f scale = rtm::vector_set(1.0f);
   Collider collider;
   std::optional<RigidBody> body;
   // The collider's layer as Box3D's filter bits, which also change when the project's collision
   // layers do (see SetCollisionLayers).
   b3Filter filter = b3DefaultFilter();
   // The collider's collision mesh, if it uses one. Held here as Box3D does not copy a mesh's
   // triangles, so they must outlive the body's shape.
   std::shared_ptr<const CollisionMesh> mesh;
};


bool
AreEqual(const rtm::vector4f a, const rtm::vector4f b) {
   return rtm::vector_all_equal3(a, b);
}


bool
AreEqual(const Collider& a, const Collider& b) {
   return a.Shape == b.Shape && a.Mesh == b.Mesh && AreEqual(a.Center, b.Center) && AreEqual(a.HalfExtents, b.HalfExtents) && a.Radius == b.Radius && a.Height == b.Height && a.TubeRadius == b.TubeRadius && a.Density == b.Density && a.Friction == b.Friction && a.Restitution == b.Restitution && a.Layer == b.Layer && a.IsSensor == b.IsSensor;
}


bool
AreEqual(const b3Filter& a, const b3Filter& b) {
   return a.categoryBits == b.categoryBits && a.maskBits == b.maskBits && a.groupIndex == b.groupIndex;
}


bool
AreEqual(const RigidBody& a, const RigidBody& b) {
   return a.Type == b.Type && a.LinearDamping == b.LinearDamping && a.AngularDamping == b.AngularDamping && a.GravityScale == b.GravityScale && a.CanSleep == b.CanSleep;
}


bool
AreEqual(const BodySettings& a, const BodySettings& b) {
   if (!AreEqual(a.collider, b.collider) || !AreEqual(a.scale, b.scale) || !AreEqual(a.filter, b.filter) || a.mesh != b.mesh || a.body.has_value() != b.body.has_value()) {
      return false;
   }
   return !a.body || AreEqual(*a.body, *b.body);
}


// Whether two Transforms place an entity the same. Scale is left out: a change of scale changes
// the body's shape, which BodySettings catches.
bool
IsSamePlacement(const Transform& a, const Transform& b) {
   return AreEqual(a.Translation, b.Translation) && rtm::vector_all_equal(rtm::quat_to_vector(a.Rotation), rtm::quat_to_vector(b.Rotation));
}


BodyType
GetSettingsBodyType(const BodySettings& settings) {
   // A Collider without a RigidBody is scenery.
   return settings.body ? settings.body->Type : BodyType::Static;
}


b3BodyType
ToB3BodyType(const BodyType type) {
   switch (type) {
      case BodyType::Static:
         return b3_staticBody;
      case BodyType::Kinematic:
         return b3_kinematicBody;
      case BodyType::Dynamic:
         return b3_dynamicBody;
   }
   return b3_staticBody;
}


float
GetLargestAxis(const rtm::vector4f scale) {
   return std::max({std::abs(rtm::vector_get_x(scale)), std::abs(rtm::vector_get_y(scale)), std::abs(rtm::vector_get_z(scale))});
}


// Adds a convex hull of points to body. Box3D works out the hull's faces and edges itself
// (b3CreateHull, a quickhull), and the shape keeps its own copy, so the hull is freed once the
// shape has been made.
void
CreateHullShape(const b3BodyId body, const b3ShapeDef& shapeDef, const std::vector<b3Vec3>& points) {
   const int count = static_cast<int>(points.size());
   b3HullData* hull = b3CreateHull(points.data(), count, count);
   if (hull == nullptr) {
      PKZL_CORE_LOG_ERROR("Cannot build a convex hull from {} points for a collider", count);
      return;
   }
   b3CreateHullShape(body, &shapeDef, hull);
   b3DestroyHull(hull);
}


// The points of a cylinder's or cone's hull: a ring of ColliderHullSides points around the bottom,
// of radius bottomRadius, and the same around the top, or a single point if topRadius is zero.
// The points are scaled along each axis and then moved to centre, so the hull scales as a box
// does: a cylinder scaled more along X than Z has an oval cross-section.
std::vector<b3Vec3>
MakeRoundHullPoints(const float bottomRadius, const float topRadius, const float height, const rtm::vector4f scale, const rtm::vector4f center) {
   const auto place = [&](const float x, const float y, const float z) {
      return ToB3Vector(rtm::vector_add(center, rtm::vector_mul(rtm::vector_set(x, y, z), scale)));
   };
   std::vector<b3Vec3> points;
   const float half = 0.5f * height;
   for (int i = 0; i < ColliderHullSides; ++i) {
      const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(ColliderHullSides);
      const float cosine = std::cos(angle);
      const float sine = std::sin(angle);
      points.push_back(place(bottomRadius * cosine, -half, bottomRadius * sine));
      if (topRadius > 0.0f) {
         points.push_back(place(topRadius * cosine, half, topRadius * sine));
      }
   }
   if (topRadius <= 0.0f) {
      points.push_back(place(0.0f, half, 0.0f));
   }
   return points;
}


// The settings every shape the world makes starts from: its user data (the PhysicsBody it belongs
// to, which is how a query's hit becomes an entity), its collision filter, and which events it
// reports (see "Events" in PhysicsWorld.h).
//
//  - Solid shapes report contacts and hits. Box3D reports a contact if either shape asks, and
//    only where a dynamic or kinematic body is involved, so asking on every shape costs nothing
//    for static scenery against static scenery.
//  - A sensor must have sensor events enabled to look for anything at all, and every shape that
//    should be noticed by sensors (a visitor) must too. Static shapes are not visitors: they do
//    not move, so they cannot enter or leave a sensor, and a trigger placed on the floor would
//    otherwise report the floor.
b3ShapeDef
MakeShapeDef(void* userData, const b3Filter& filter, const bool isSensor, const bool isStatic) {
   b3ShapeDef shapeDef = b3DefaultShapeDef();
   shapeDef.userData = userData;
   shapeDef.filter = filter;
   shapeDef.isSensor = isSensor;
   shapeDef.enableSensorEvents = isSensor || !isStatic;
   shapeDef.enableContactEvents = !isSensor;
   shapeDef.enableHitEvents = !isSensor;
   return shapeDef;
}


// Adds the shape of a ConvexHull or Mesh collider to body, from its collision mesh.
void
CreateCollisionMeshShape(const b3BodyId body, const BodySettings& settings, const b3ShapeDef& shapeDef) {
   const Collider& collider = settings.collider;
   if (!settings.mesh) {
      PKZL_CORE_LOG_WARN("A {} collider has no collision mesh, so nothing collides with it", collider.Shape == ColliderShape::Mesh ? "mesh" : "convex hull");
      return;
   }
   // Box3D mirrors the shape for a negative scale, and cannot use one near zero.
   const b3Vec3 scale = b3SafeScale(ToB3Vector(settings.scale));
   if (collider.Shape == ColliderShape::Mesh && GetSettingsBodyType(settings) == BodyType::Static) {
      if (settings.mesh->triangles.empty()) {
         PKZL_CORE_LOG_WARN("Collision mesh {} has no triangles big enough to collide with", collider.Mesh);
         return;
      }
      b3CreateMeshShape(body, &shapeDef, reinterpret_cast<const b3MeshData*>(settings.mesh->triangles.data()), scale);
      return;
   }
   if (collider.Shape == ColliderShape::Mesh) {
      PKZL_CORE_LOG_WARN("Collision mesh {} is on a body that moves, where triangles cannot be used, so its convex hull is used instead", collider.Mesh);
   }
   if (settings.mesh->hull.empty()) {
      PKZL_CORE_LOG_WARN("Collision mesh {} is flat, so it has no convex hull to collide with", collider.Mesh);
      return;
   }
   b3CreateTransformedHullShape(body, &shapeDef, reinterpret_cast<const b3HullData*>(settings.mesh->hull.data()), b3Transform_identity, scale);
}


// Adds the collider's shape to body, sized by the entity's world scale (see Collider), starting
// from shapeDef (see MakeShapeDef).
void
CreateShape(const b3BodyId body, const BodySettings& settings, b3ShapeDef shapeDef) {
   const Collider& collider = settings.collider;
   const rtm::vector4f scale = settings.scale;
   shapeDef.density = collider.Density;
   shapeDef.baseMaterial.friction = collider.Friction;
   shapeDef.baseMaterial.restitution = collider.Restitution;

   const b3Vec3 center = ToB3Vector(rtm::vector_mul(collider.Center, scale));
   switch (collider.Shape) {
      case ColliderShape::Box: {
         // A box is a convex hull with eight corners. b3MakeOffsetBoxHull builds one without
         // allocating, which Box3D then copies into the shape.
         const rtm::vector4f halfExtents = rtm::vector_max(rtm::vector_abs(rtm::vector_mul(collider.HalfExtents, scale)), rtm::vector_set(0.001f));
         const b3BoxHull box = b3MakeOffsetBoxHull(rtm::vector_get_x(halfExtents), rtm::vector_get_y(halfExtents), rtm::vector_get_z(halfExtents), center);
         b3CreateHullShape(body, &shapeDef, &box.base);
         break;
      }
      case ColliderShape::Ramp: {
         // The box's corners, without its top front edge: the four bottom corners, and the two at
         // the top of the back. Unlike a box's, the signs of the scale are kept: a ramp is not
         // symmetrical, and mirroring its entity along Z turns it round, as it does its mesh.
         const rtm::vector4f halfExtents = rtm::vector_mul(collider.HalfExtents, scale);
         const auto keepApart = [](const float extent) {
            return std::copysign(std::max(std::abs(extent), 0.001f), extent);
         };
         const float hx = keepApart(rtm::vector_get_x(halfExtents));
         const float hy = keepApart(rtm::vector_get_y(halfExtents));
         const float hz = keepApart(rtm::vector_get_z(halfExtents));
         std::vector<b3Vec3> points;
         for (const auto& [x, y, z] : {std::array{-hx, -hy, -hz}, std::array{hx, -hy, -hz}, std::array{-hx, -hy, hz}, std::array{hx, -hy, hz}, std::array{-hx, hy, -hz}, std::array{hx, hy, -hz}}) {
            points.push_back(b3Add(center, {x, y, z}));
         }
         CreateHullShape(body, shapeDef, points);
         break;
      }
      case ColliderShape::Sphere: {
         const b3Sphere sphere{.center = center, .radius = std::max(collider.Radius * GetLargestAxis(scale), 0.001f)};
         b3CreateSphereShape(body, &shapeDef, &sphere);
         break;
      }
      case ColliderShape::Capsule: {
         // Only the scale along Y stretches the capsule's length; its radius takes the largest
         // axis, so that it stays round (see Collider).
         const float radius = std::max(collider.Radius * GetLargestAxis(scale), 0.001f);
         const float halfLength = std::max(0.5f * collider.Height * std::abs(rtm::vector_get_y(scale)) - radius, 0.0f);
         const b3Capsule capsule{.center1 = b3Sub(center, {0.0f, halfLength, 0.0f}), .center2 = b3Add(center, {0.0f, halfLength, 0.0f}), .radius = radius};
         b3CreateCapsuleShape(body, &shapeDef, &capsule);
         break;
      }
      case ColliderShape::Cylinder:
      case ColliderShape::Cone: {
         // Very small scales are kept from flattening the hull to nothing, as for a box.
         const rtm::vector4f hullScale = rtm::vector_max(rtm::vector_abs(scale), rtm::vector_set(0.001f));
         const float radius = std::max(collider.Radius, 0.001f);
         const float topRadius = collider.Shape == ColliderShape::Cylinder ? radius : 0.0f;
         CreateHullShape(body, shapeDef, MakeRoundHullPoints(radius, topRadius, std::max(collider.Height, 0.001f), hullScale, rtm::vector_mul(collider.Center, scale)));
         break;
      }
      case ColliderShape::Torus: {
         // A ring of capsules, each joining two neighbouring points on the circle through the
         // middle of the tube. A body with several shapes is a compound: Box3D sums their masses
         // and collides each on its own. The capsules' straight sides cut the corners of the ring
         // slightly, by Radius * (1 - cos(pi / ColliderTorusSegments)), 2% of it with 16.
         const float tubeRadius = std::max(collider.TubeRadius * GetLargestAxis(scale), 0.001f);
         const auto ringPoint = [&](const int i) {
            const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(ColliderTorusSegments);
            const rtm::vector4f local = rtm::vector_set(collider.Radius * std::cos(angle), 0.0f, collider.Radius * std::sin(angle));
            return ToB3Vector(rtm::vector_mul(rtm::vector_add(collider.Center, local), scale));
         };
         for (int i = 0; i < ColliderTorusSegments; ++i) {
            const b3Capsule capsule{.center1 = ringPoint(i), .center2 = ringPoint(i + 1), .radius = tubeRadius};
            b3CreateCapsuleShape(body, &shapeDef, &capsule);
         }
         break;
      }
      case ColliderShape::ConvexHull:
      case ColliderShape::Mesh:
         CreateCollisionMeshShape(body, settings, shapeDef);
         break;
   }
}


// A Box3D body, and the entity it belongs to. Every shape's user data points at its PhysicsBody,
// which is how a query's hit is turned back into an entity. The map holding them is node based, so
// they stay where they are as others are added and removed.
struct PhysicsBody {
   Entity entity;
   b3BodyId id = b3_nullBodyId;
   BodySettings settings;
   BodyType type = BodyType::Static;
   // How a change of place is noticed. A dynamic body's local Transform as the simulation last
   // wrote it: when the Transform differs, something else has set it. A static or kinematic body's
   // world transform as it was last placed at: when its world transform differs, it, or an
   // ancestor, has moved, and the body follows.
   Transform lastTransform;
   Transform lastWorld;
   // A dynamic body's pose at the last two steps, in world space, which it is drawn between.
   b3WorldTransform previousPose;
   b3WorldTransform currentPose;
   // The force and torque gameplay has applied since the last Update, in world space, applied at
   // each of the next Update's steps (see PhysicsWorld::ApplyForce). Box3D forgets its own after
   // every step.
   b3Vec3 force = {0.0f, 0.0f, 0.0f};
   b3Vec3 torque = {0.0f, 0.0f, 0.0f};
   // For a ragdoll's body, which bone of its entity's ragdoll it is (see Ragdoll).
   std::optional<uint32_t> ragdollBone;
};


b3Vec3
ToB3Vector(const std::array<float, 3>& vector) {
   return {vector[0], vector[1], vector[2]};
}


b3Quat
ToB3Quat(const std::array<float, 4>& rotation) {
   return b3NormalizeQuat({{rotation[0], rotation[1], rotation[2]}, rotation[3]});
}


bool
AreEqual(const b3Quat& a, const b3Quat& b) {
   return a.v.x == b.v.x && a.v.y == b.v.y && a.v.z == b.v.z && a.s == b.s;
}


bool
AreEqual(const b3WorldTransform& a, const b3WorldTransform& b) {
   return a.p.x == b.p.x && a.p.y == b.p.y && a.p.z == b.p.z && AreEqual(a.q, b.q);
}


// Adds a ragdoll bone's shape to its body, whose frame is the bone's joint frame, as the shape's
// is (see RagdollShape), with its sizes multiplied by scale.
void
CreateRagdollShape(const b3BodyId body, const RagdollShape& shape, const float scale, b3ShapeDef shapeDef) {
   shapeDef.density = shape.density;
   const b3Vec3 center = b3MulSV(scale, ToB3Vector(shape.center));
   switch (shape.type) {
      case RagdollShapeType::Capsule: {
         const b3Vec3 offset = b3MulSV(scale * shape.halfLength, ToB3Vector(shape.axis));
         const b3Capsule capsule{.center1 = b3Sub(center, offset), .center2 = b3Add(center, offset), .radius = scale * shape.radius};
         b3CreateCapsuleShape(body, &shapeDef, &capsule);
         break;
      }
      case RagdollShapeType::Sphere: {
         const b3Sphere sphere{.center = center, .radius = scale * shape.radius};
         b3CreateSphereShape(body, &shapeDef, &sphere);
         break;
      }
      case RagdollShapeType::Box: {
         const b3Vec3 halfExtents = b3MulSV(scale, ToB3Vector(shape.halfExtents));
         const b3BoxHull box = b3MakeTransformedBoxHull(halfExtents.x, halfExtents.y, halfExtents.z, {.p = center, .q = ToB3Quat(shape.rotation)});
         b3CreateHullShape(body, &shapeDef, &box.base);
         break;
      }
   }
}


// A ragdoll bone's joint to its parent bone (see "Ragdolls" in PhysicsWorld.h).
struct RagdollJointRecord {
   // The aligned members come first, so that no padding is needed between the fields.
   // The joint's frame in the bone's frame, Z along RagdollJoint::axis, and the turn from axis to
   // coneAxis that the parent's side of a ball joint has as well. Kept to turn spring targets from
   // the bind pose convention (see SetRagdollJointTarget) into Box3D's.
   b3Quat axisRotation = b3Quat_identity;
   b3Quat coneTurn = b3Quat_identity;
   // The spring's target as last given, in the bind pose convention, and its other settings and
   // the friction as last set, so that setting the same again each step does nothing, and does
   // not keep the ragdoll from sleeping.
   b3Quat target = b3Quat_identity;
   float hertz = 0.0f;
   float dampingRatio = 1.0f;
   float friction = 0.0f;
   // Null for the root bone.
   b3JointId id = b3_nullJointId;
   RagdollJointType type = RagdollJointType::Ball;

   // A rotation of the bone from its bind pose, in its frame, as Box3D's spring target: joint
   // frame B relative to frame A. With frame A (on the parent) bind * turn * axis and frame B (on
   // the bone) bind * rotation * axis, both in the parent's frame:
   //
   //    target = inverse(turn * axis) * rotation * axis
   b3Quat ToB3Target(const b3Quat rotation) const {
      return b3InvMulQuat(b3MulQuat(coneTurn, axisRotation), b3MulQuat(rotation, axisRotation));
   }
};


// The bodies and joints of an entity's ragdoll, a body and a joint for each bone of its
// definition, in the definition's order. The bones' PhysicsBodies are what their shapes' user data
// points at, so bones is filled once, when the ragdoll is built, and never grows after.
struct Ragdoll {
   std::vector<PhysicsBody> bones;
   std::vector<RagdollJointRecord> joints;
   // Where the bodies are to be at the end of the next steps while kinematic (see
   // PhysicsWorld::SetRagdollTargets). Each bone is kinematic or dynamic on its own (its
   // PhysicsBody's type), so that a powered ragdoll can simulate some bones and animate others.
   std::vector<b3WorldTransform> targets;
   // Whether the targets have changed since they were last followed: while paused, the bodies
   // are teleported to new targets.
   bool hasNewTargets = false;
};


// The entity a shape belongs to. Only for a shape that is still alive, as a query's hits are:
// Box3D's events can name destroyed shapes, which the world looks up in its own map instead (see
// Impl::shapeEntities).
Entity
GetEntity(const b3ShapeId shape) {
   return static_cast<const PhysicsBody*>(b3Shape_GetUserData(shape))->entity;
}


bool
IsKinematic(const CharacterController& controller) {
   return controller.Movement == CharacterMovement::Kinematic;
}


// Whether a dynamic character's body must be rebuilt for a change of settings: its capsule, mass
// or gravity. The others are read by the mover at every step.
bool
IsSameBuild(const CharacterController& a, const CharacterController& b) {
   return a.Radius == b.Radius && a.Height == b.Height && a.StepHeight == b.StepHeight && a.Mass == b.Mass && a.GravityScale == b.GravityScale;
}


// A character with dynamic movement (see DynamicCharacterMover.h). Its body is described by a
// PhysicsBody, like any other, which its shape's user data points at: queries then find the
// character, and the velocity and impulse functions work on it.
struct DynamicCharacter {
   // body.lastWorld is the character's world transform as physics last wrote it, which a move is
   // measured from.
   PhysicsBody body;
   DynamicCharacterMover mover;
   // The settings the body was built with, and its collision filter.
   CharacterController built;
   b3Filter builtFilter = b3DefaultFilter();
   // The horizontal velocity gameplay asked for this frame, from how far it moved the Transform.
   b3Vec3 desiredVelocity = {0.0f, 0.0f, 0.0f};
   // The VerticalSpeed physics last wrote to the controller. When the controller's differs,
   // gameplay has set it (to jump), and the body is given it.
   float writtenVerticalSpeed = 0.0f;
};


// A character with kinematic movement. It has no body, so Box3D knows nothing of what it touches
// or which sensors it is in: the world works that out from its queries once a frame (see
// UpdateKinematicEvents), and remembers it here to report changes.
// A character taken out of the world (see PhysicsWorld::SetCharacterSuspended), and how its
// Transform moves while it is out: whatever moves it then (root motion, a ragdoll) moves the
// character, and the character is put back moving the same way.
//
// float3fs rather than vector4fs, which would pad the struct to their 16-byte alignment.
struct SuspendedCharacter {
   // Where its Transform was at the last Update, if one has seen it suspended.
   rtm::float3f translation = {0.0f, 0.0f, 0.0f};
   bool isTracked = false;
   // How fast its Transform moved over the last frame it was suspended in.
   rtm::float3f velocity = {0.0f, 0.0f, 0.0f};
};


struct KinematicCharacter {
   KinematicCharacterMoverState mover;
   // How fast its last move went, in world space, in metres per second.
   b3Vec3 velocity = {0.0f, 0.0f, 0.0f};
   // The entities the capsule touched, and the sensors it was inside, as of its last move.
   std::vector<Entity> touching;
   std::vector<Entity> sensors;
};


// Reports what has changed between the entities in previous and those in current, as an End for
// each that has gone and a Begin for each that is new, and makes previous current.
template<typename Report>
void
ReportChanges(std::vector<Entity>& previous, const std::vector<Entity>& current, const Report& report) {
   for (const Entity entity : previous) {
      if (!std::ranges::contains(current, entity)) {
         report(entity, TouchPhase::End);
      }
   }
   for (const Entity entity : current) {
      if (!std::ranges::contains(previous, entity)) {
         report(entity, TouchPhase::Begin);
      }
   }
   previous = current;
}


// Which JointType each joint component is.
constexpr JointType
GetJointType(const HingeJoint&) {
   return JointType::Hinge;
}


constexpr JointType
GetJointType(const SliderJoint&) {
   return JointType::Slider;
}


constexpr JointType
GetJointType(const BallJoint&) {
   return JointType::Ball;
}


constexpr JointType
GetJointType(const FixedJoint&) {
   return JointType::Fixed;
}


constexpr JointType
GetJointType(const DistanceJoint&) {
   return JointType::Distance;
}


constexpr JointType
GetJointType(const WheelJoint&) {
   return JointType::Wheel;
}


bool
HasJointComponent(const Scene& scene, const Entity entity, const JointType type) {
   switch (type) {
      case JointType::Hinge:
         return scene.Has<HingeJoint>(entity);
      case JointType::Slider:
         return scene.Has<SliderJoint>(entity);
      case JointType::Ball:
         return scene.Has<BallJoint>(entity);
      case JointType::Fixed:
         return scene.Has<FixedJoint>(entity);
      case JointType::Distance:
         return scene.Has<DistanceJoint>(entity);
      case JointType::Wheel:
         return scene.Has<WheelJoint>(entity);
   }
   return false;
}


// Whether two versions of a joint component put the joint in the same place on the same bodies
// (see Box3DJoints.h): its anchors and axes, what it connects to, and whether those collide. The
// kinds of joint have different axes, so each is compared if the kind has it.
template<typename T>
bool
IsSameFrame(const T& a, const T& b) {
   bool isSame = AreEqual(a.Anchor, b.Anchor) && a.ConnectedBody == b.ConnectedBody && a.CollideConnected == b.CollideConnected;
   if constexpr (requires { a.Axis; }) {
      isSame = isSame && AreEqual(a.Axis, b.Axis);
   }
   if constexpr (requires { a.SuspensionAxis; }) {
      isSame = isSame && AreEqual(a.SuspensionAxis, b.SuspensionAxis);
   }
   if constexpr (requires { a.ConnectedAnchor; }) {
      isSame = isSame && AreEqual(a.ConnectedAnchor, b.ConnectedAnchor);
   }
   return isSame;
}


// An entity has at most one joint of each kind, so the two together name a joint.
struct JointKey {
   Entity entity;
   JointType type = JointType::Hinge;

   bool operator==(const JointKey&) const = default;
};


struct JointKeyHash {
   size_t operator()(const JointKey& key) const noexcept {
      return std::hash<Entity>{}(key.entity) * 8 + static_cast<size_t>(key.type);
   }
};


// A Box3D joint, and the component it was built from (see "Joints" in PhysicsWorld.h). The Box3D
// joint's user data points at its PhysicsJoint, which is how a break event is turned back into an
// entity; the map holding them is node based, so they stay where they are.
struct PhysicsJoint {
   // The aligned members come first, so that no padding is needed between the fields.
   // The component as the joint was last built or changed from.
   std::variant<HingeJoint, SliderJoint, BallJoint, FixedJoint, DistanceJoint, WheelJoint> settings;
   // The two entities' world scales when the joint's frames were worked out.
   rtm::vector4f scale = rtm::vector_set(1.0f);
   rtm::vector4f connectedScale = rtm::vector_set(1.0f);
   // Where the joint is on each body.
   JointFrames frames;
   Entity entity;
   // The entity the joint connects to, or null for the world, as of when its frames were found.
   Entity connected;
   // Null while the joint waits for its bodies, is broken, or cannot be built.
   b3JointId id = b3_nullJointId;
   JointType type = JointType::Hinge;
   bool hasFrames = false;
   // Set when the joint breaks in a step, until the component's IsBroken has been set to match.
   bool isBreaking = false;
   // Whether the log has been told why the joint cannot be built, so that it is told once rather
   // than every frame.
   bool isWarned = false;
};


// The most threads Box3D splits a step across. A step is a sequence of stages, and each stage
// waits for its slowest thread before the next starts, so beyond a point more threads add more
// waiting than work. Measured on 4,000 toppling boxes (the hidden test "Physics stepping speed
// with and without workers"), a step took 2.4 times less time on 8 threads than on one, and
// longer again on 16 or 32, much as Box3D's own scheduler did, on a CPU with 8 performance cores
// and 16 efficiency cores. Box3D's samples use a similar number.
constexpr uint32_t MaxStepWorkerCount = 8;


// Box3D's tasks, run as jobs (see "Threading" in PhysicsWorld.h).
struct PhysicsTasks {
   explicit PhysicsTasks(JobPool& jobPool)
   : jobs(jobPool) {}

   JobPool& jobs;
   // A group for each task Box3D enqueues in a step, so that each can be waited for on its own.
   // Made as they are first needed, and used again in every step: Box3D finishes every task it
   // enqueues before b3World_Step returns, and enqueues at most B3_MAX_TASKS in a step.
   std::vector<std::unique_ptr<JobGroup>> groups;
   std::size_t usedCount = 0;
};


// Box3D's enqueueTask callback: runs task(taskContext) as a job, and returns the group to wait on.
void*
EnqueueTask(b3TaskCallback* task, void* taskContext, void* userContext, const char* taskName) {
   PhysicsTasks& tasks = *static_cast<PhysicsTasks*>(userContext);
   if (tasks.usedCount == tasks.groups.size()) {
      tasks.groups.push_back(std::make_unique<JobGroup>(tasks.jobs));
   }
   JobGroup& group = *tasks.groups[tasks.usedCount++];
   // The name, for the profiler, may be a buffer on Box3D's stack ("solve[2]"), gone by the time
   // the job runs, so it is copied.
   std::array<char, 32> name{};
   std::copy_n(taskName, std::min(std::strlen(taskName), name.size() - 1), name.data());
   group.Run([task, taskContext, name] {
      PKZL_PROFILE_SCOPE("Physics task");
      PKZL_PROFILE_ZONE_TEXT("{}", name.data());
      // Used only by the profiling macros, which may expand to nothing.
      static_cast<void>(name);
      task(taskContext);
   });
   return &group;
}


// Box3D's finishTask callback: returns once the task has run, running other jobs meanwhile.
void
FinishTask(void* userTask, void* /*userContext*/) {
   static_cast<JobGroup*>(userTask)->Wait();
}


CharacterGroundProbe
ToCharacterGroundProbe(const GroundProbe& probe) {
   const rtm::vector4f origin = FromB3Pos(probe.origin);
   const auto below = [&](const float distance) {
      return rtm::vector_sub(origin, rtm::vector_set(0.0f, distance, 0.0f));
   };
   return CharacterGroundProbe{
      .origin = origin,
      .end = below(probe.reach),
      .rest = below(probe.restLength),
      .normal = FromB3Vector(probe.normal),
      .hit = probe.isHit ? std::optional(below(probe.fraction * probe.reach)) : std::nullopt,
      .isWalkable = probe.isWalkable,
   };
}

}


struct PhysicsWorld::Impl {
   b3WorldId worldId = b3_nullWorldId;
   // A static body with no shapes at the world's origin, which joints to the world are joined to.
   b3BodyId groundId = b3_nullBodyId;
   // Settings, not runtime state: kept when the simulation is thrown away.
   CollisionLayers layers = CollisionLayers::MakeDefault();
   // See PhysicsWorld::SetCollisionMesh.
   std::unordered_map<AssetId, std::shared_ptr<const CollisionMesh>> collisionMeshes;
   std::unordered_map<Entity, PhysicsBody> bodies;
   std::unordered_map<Entity, KinematicCharacter> characters;
   // Node based, as bodies is: each shape's user data points at its character's PhysicsBody.
   std::unordered_map<Entity, DynamicCharacter> dynamicCharacters;
   std::unordered_map<JointKey, PhysicsJoint, JointKeyHash> joints;
   // Node based, as bodies is: each bone's shapes' user data points at its PhysicsBody.
   std::unordered_map<Entity, Ragdoll> ragdolls;
   // The Box3D group index of the last ragdoll built: each ragdoll's is one less (see "Ragdolls" in
   // PhysicsWorld.h).
   int lastRagdollGroup = 0;
   // Characters taken out of the world (see PhysicsWorld::SetCharacterSuspended).
   std::unordered_map<Entity, SuspendedCharacter> suspendedCharacters;
   // Characters put back since the last Update, with how they were moving, for the Update to
   // build them again moving that way.
   std::unordered_map<Entity, SuspendedCharacter> resumedCharacters;
   // Simulated time not yet stepped, in seconds: less than one step.
   float accumulator = 0.0f;

   // The entity each shape belongs to, by its id (b3StoreShapeId). A shape's user data would do,
   // but Box3D's end events name shapes that may have been destroyed (that is often why they
   // ended), whose user data can no longer be read. An id includes a generation, which Box3D
   // increases when it reuses a destroyed shape's slot, so an old id never finds a new shape.
   std::unordered_map<uint64_t, Entity> shapeEntities;
   // Room for a sensor's visitors, kept from call to call so that GetSensorOverlaps, which
   // scripts may call every frame, does not allocate once it has grown to fit.
   std::vector<b3ShapeId> sensorVisitors;
   // Shapes destroyed since the last step. Box3D reports their end events after the next step, so
   // they stay in shapeEntities until then.
   std::vector<uint64_t> retiredShapes;
   // This frame's events (see PhysicsEvents.h).
   PhysicsEvents events;
   // Velocities set for entities that have no body yet (see "Bodies made this frame" in
   // PhysicsWorld.h), given to their bodies when SyncBodies builds them, and forgotten at the end
   // of it for any that did not get one.
   struct PendingVelocity {
      std::optional<b3Vec3> linear;
      std::optional<b3Vec3> angular;
   };
   std::unordered_map<Entity, PendingVelocity> pendingVelocities;
   // Where Box3D's tasks run. Box3D refers to it, so the world is destroyed first (see Destroy).
   PhysicsTasks tasks;

   explicit Impl(JobPool& jobs)
   : tasks(jobs) {}
   Impl(const Impl&) = delete;
   Impl& operator=(const Impl&) = delete;

   ~Impl() {
      Destroy();
   }

   void Create() {
      b3WorldDef worldDef = b3DefaultWorldDef();
      worldDef.gravity = {0.0f, -Gravity, 0.0f};
      worldDef.hitEventThreshold = HitSpeedThreshold;
      // Without workers there is nothing to hand tasks to, and Box3D, left with one worker and no
      // callbacks, steps on the calling thread.
      if (tasks.jobs.GetThreadCount() > 0) {
         worldDef.workerCount = std::min({tasks.jobs.GetConcurrency(), MaxStepWorkerCount, static_cast<uint32_t>(B3_MAX_WORKERS)});
         worldDef.enqueueTask = EnqueueTask;
         worldDef.finishTask = FinishTask;
         worldDef.userTaskContext = &tasks;
      }
      worldId = b3CreateWorld(&worldDef);
      b3BodyDef groundDef = b3DefaultBodyDef();
      groundDef.type = b3_staticBody;
      groundId = b3CreateBody(worldId, &groundDef);
   }

   void Destroy() {
      // Destroying the world destroys its bodies and shapes with it.
      if (B3_IS_NON_NULL(worldId)) {
         b3DestroyWorld(worldId);
      }
      worldId = b3_nullWorldId;
      groundId = b3_nullBodyId;
      bodies.clear();
      collisionMeshes.clear();
      joints.clear();
      characters.clear();
      dynamicCharacters.clear();
      ragdolls.clear();
      lastRagdollGroup = 0;
      suspendedCharacters.clear();
      resumedCharacters.clear();
      accumulator = 0.0f;
      shapeEntities.clear();
      retiredShapes.clear();
      events.Clear();
      pendingVelocities.clear();
   }

   static std::vector<b3ShapeId> GetShapes(const b3BodyId body) {
      std::vector<b3ShapeId> shapes(static_cast<size_t>(b3Body_GetShapeCount(body)));
      const int count = b3Body_GetShapes(body, shapes.data(), static_cast<int>(shapes.size()));
      shapes.resize(static_cast<size_t>(count));
      return shapes;
   }

   // Records which entity the body's shapes belong to, once they have been made.
   void RegisterShapes(const b3BodyId body, const Entity entity) {
      for (const b3ShapeId shape : GetShapes(body)) {
         shapeEntities[b3StoreShapeId(shape)] = entity;
      }
   }

   // Marks the body's shapes as about to be destroyed, keeping their entities until their end
   // events have been read (see ReadEvents).
   void RetireShapes(const b3BodyId body) {
      for (const b3ShapeId shape : GetShapes(body)) {
         retiredShapes.push_back(b3StoreShapeId(shape));
      }
   }

   void DestroyBody(const b3BodyId body) {
      RetireShapes(body);
      b3DestroyBody(body);
   }

   Entity FindShapeEntity(const b3ShapeId shape) const {
      const auto found = shapeEntities.find(b3StoreShapeId(shape));
      return found != shapeEntities.end() ? found->second : Entity{};
   }

   void CreateBody(PhysicsBody& body, const Transform& placement) {
      b3BodyDef bodyDef = b3DefaultBodyDef();
      bodyDef.type = ToB3BodyType(body.type);
      bodyDef.position = ToB3Pos(placement.Translation);
      bodyDef.rotation = ToB3Quat(rtm::quat_normalize(placement.Rotation));
      if (const std::optional<RigidBody>& rigidBody = body.settings.body) {
         bodyDef.linearDamping = rigidBody->LinearDamping;
         bodyDef.angularDamping = rigidBody->AngularDamping;
         bodyDef.gravityScale = rigidBody->GravityScale;
         bodyDef.enableSleep = rigidBody->CanSleep;
      }
      bodyDef.userData = &body;
      body.id = b3CreateBody(worldId, &bodyDef);
      const Collider& collider = body.settings.collider;
      CreateShape(body.id, body.settings, MakeShapeDef(&body, body.settings.filter, collider.IsSensor, body.type == BodyType::Static));
      RegisterShapes(body.id, body.entity);
      body.currentPose = b3Body_GetTransform(body.id);
      body.previousPose = body.currentPose;
   }

   // Builds, rebuilds and removes bodies to match the scene, and moves those something else has
   // moved (see "Runtime state" in PhysicsWorld.h). With isAdvancing false (paused), kinematic
   // bodies are teleported too, rather than swept.
   void SyncBodies(Scene& scene, const bool isAdvancing) {
      std::erase_if(bodies, [&](auto& entry) {
         PhysicsBody& body = entry.second;
         if (scene.IsValid(body.entity) && scene.Has<Collider>(body.entity)) {
            return false;
         }
         DestroyBody(body.id);
         return true;
      });

      scene.Each<const Collider, const Transform>([&](const Entity entity, const Collider& collider, const Transform& transform) {
         const Transform world = scene.ComputeWorldTransform(entity);
         const RigidBody* rigidBody = scene.TryGet<RigidBody>(entity);
         BodySettings settings{.scale = world.Scale, .collider = collider, .body = rigidBody ? std::optional(*rigidBody) : std::nullopt, .filter = MakeShapeFilter(layers, collider.Layer, collider.IsSensor)};
         if (UsesCollisionMesh(collider)) {
            if (const auto mesh = collisionMeshes.find(collider.Mesh); mesh != collisionMeshes.end()) {
               settings.mesh = mesh->second;
            }
         }

         auto [found, isNew] = bodies.try_emplace(entity);
         PhysicsBody& body = found->second;
         if (!isNew && !AreEqual(body.settings, settings)) {
            DestroyBody(body.id);
            isNew = true;
         }
         if (isNew) {
            body.entity = entity;
            body.settings = std::move(settings);
            body.type = GetSettingsBodyType(body.settings);
            body.lastTransform = transform;
            body.lastWorld = world;
            CreateBody(body, world);
            if (const auto pending = pendingVelocities.find(entity); pending != pendingVelocities.end() && body.type == BodyType::Dynamic) {
               if (pending->second.linear) {
                  b3Body_SetLinearVelocity(body.id, *pending->second.linear);
               }
               if (pending->second.angular) {
                  b3Body_SetAngularVelocity(body.id, *pending->second.angular);
               }
            }
            return;
         }

         if (body.type == BodyType::Dynamic) {
            if (IsSamePlacement(transform, body.lastTransform)) {
               return;
            }
            body.lastTransform = transform;
         } else {
            // Kinematic bodies sweep to their new place as the simulation steps (see Step). Static
            // bodies, and kinematic bodies while paused, are teleported.
            if (IsSamePlacement(world, body.lastWorld) || (body.type == BodyType::Kinematic && isAdvancing)) {
               return;
            }
            body.lastWorld = world;
         }
         b3Body_SetTransform(body.id, ToB3Pos(world.Translation), ToB3Quat(rtm::quat_normalize(world.Rotation)));
         body.currentPose = b3Body_GetTransform(body.id);
         body.previousPose = body.currentPose;
      });
      // Any left were for entities that did not get a body: nothing to give them to.
      pendingVelocities.clear();
   }

   // Follows the Transforms of suspended characters, so that GroundVelocity says how they move
   // while out of the world, and so that they can be put back moving that way. Nothing else of the
   // controller is written: its other state is as it was when suspended.
   void TrackSuspendedCharacters(Scene& scene, const float deltaTime) {
      for (auto& [entity, suspended] : suspendedCharacters) {
         CharacterController* controller = scene.TryGet<CharacterController>(entity);
         if (controller == nullptr) {
            continue;
         }
         const rtm::vector4f translation = scene.ComputeWorldTransform(entity).Translation;
         if (suspended.isTracked && deltaTime > 0.0f) {
            const rtm::vector4f velocity = rtm::vector_div(rtm::vector_sub(translation, rtm::vector_load3(&suspended.translation)), rtm::vector_set(deltaTime));
            rtm::vector_store3(velocity, &suspended.velocity);
            controller->GroundVelocity = suspended.velocity;
         }
         rtm::vector_store3(translation, &suspended.translation);
         suspended.isTracked = true;
      }
   }

   // How fast a character put back since the last Update is moving across the ground: as its
   // Transform was while it was suspended. Not up or down: it is put back at rest on whatever is
   // under it, as a move it was suspended for (a step up, a vault) ends standing on something.
   std::optional<rtm::float3f> FindResumedVelocity(const Entity entity) const {
      const auto found = resumedCharacters.find(entity);
      if (found == resumedCharacters.end() || !found->second.isTracked) {
         return std::nullopt;
      }
      const rtm::float3f& velocity = found->second.velocity;
      return rtm::float3f{velocity.x, 0.0f, velocity.z};
   }

   // Builds, rebuilds and removes dynamic characters' bodies to match the scene, and takes from
   // each character's Transform and controller what gameplay asked of it this frame: the move,
   // as a velocity to aim for, and a jump. While paused (deltaTime zero), a character whose
   // Transform has been moved is teleported there.
   void SyncDynamicCharacters(Scene& scene, const float deltaTime) {
      std::erase_if(dynamicCharacters, [&](auto& entry) {
         const CharacterController* controller = scene.IsValid(entry.first) ? scene.TryGet<CharacterController>(entry.first) : nullptr;
         if (controller != nullptr && !IsKinematic(*controller) && !suspendedCharacters.contains(entry.first)) {
            return false;
         }
         RetireShapes(entry.second.body.id);
         entry.second.mover.Destroy();
         return true;
      });

      scene.Each<CharacterController, const Transform>([&](const Entity entity, CharacterController& controller, const Transform&) {
         if (IsKinematic(controller) || suspendedCharacters.contains(entity)) {
            return;
         }
         const Transform world = scene.ComputeWorldTransform(entity);
         auto [found, isNew] = dynamicCharacters.try_emplace(entity);
         DynamicCharacter& character = found->second;
         const b3Filter filter = MakeShapeFilter(layers, controller.Layer, false);
         if (!isNew && (!IsSameBuild(character.built, controller) || !AreEqual(character.builtFilter, filter))) {
            RetireShapes(character.body.id);
            character.mover.Destroy();
            isNew = true;
         }

         const auto placeAt = [&](const Transform& placed) {
            character.body.lastWorld = placed;
            character.body.currentPose = b3Body_GetTransform(character.body.id);
            character.body.previousPose = character.body.currentPose;
            character.desiredVelocity = {0.0f, 0.0f, 0.0f};
         };
         if (isNew) {
            character.body.entity = entity;
            character.body.type = BodyType::Dynamic;
            character.built = controller;
            character.builtFilter = filter;
            const b3ShapeDef shapeDef = MakeShapeDef(&character.body, filter, false, false);
            character.mover.Create(worldId, controller, ToB3Pos(world.Translation), shapeDef, MakeCharacterQueryFilter(layers, controller.Layer));
            character.body.id = character.mover.GetBodyId();
            RegisterShapes(character.body.id, entity);
            character.writtenVerticalSpeed = controller.VerticalSpeed;
            placeAt(world);
            // Put back after being suspended, it goes on as it was moving, rather than from rest,
            // and aims to keep going so until this frame's move is measured, the next.
            if (const std::optional<rtm::float3f> velocity = FindResumedVelocity(entity)) {
               b3Body_SetLinearVelocity(character.body.id, {velocity->x, velocity->y, velocity->z});
               character.desiredVelocity = {velocity->x, velocity->y, velocity->z};
               controller.GroundVelocity = *velocity;
            }
            return;
         }

         if (deltaTime <= 0.0f) {
            if (!AreEqual(world.Translation, character.body.lastWorld.Translation)) {
               character.mover.Teleport(ToB3Pos(world.Translation));
               placeAt(world);
               controller.GroundVelocity = {0.0f, 0.0f, 0.0f};
            }
            return;
         }

         // Whatever moved the Transform this frame (root motion, gameplay) asks the character to
         // go at the speed of that move. Its vertical part is dropped: the pogo and gravity own
         // the character's height.
         const rtm::vector4f move = rtm::vector_sub(world.Translation, character.body.lastWorld.Translation);
         character.desiredVelocity = {rtm::vector_get_x(move) / deltaTime, 0.0f, rtm::vector_get_z(move) / deltaTime};
         if (controller.VerticalSpeed != character.writtenVerticalSpeed) {
            character.mover.SetVerticalSpeed(controller.VerticalSpeed);
         }
      });
   }

   // Builds, rebuilds, changes and removes joints to match the scene (see "Joints" in
   // PhysicsWorld.h). After the bodies, so that a joint finds the bodies it joins.
   void SyncJoints(Scene& scene) {
      std::erase_if(joints, [&](auto& entry) {
         const JointKey& key = entry.first;
         if (scene.IsValid(key.entity) && HasJointComponent(scene, key.entity, key.type)) {
            return false;
         }
         DestroyJoint(entry.second);
         return true;
      });
      SyncJointsOf<HingeJoint>(scene);
      SyncJointsOf<SliderJoint>(scene);
      SyncJointsOf<BallJoint>(scene);
      SyncJointsOf<FixedJoint>(scene);
      SyncJointsOf<DistanceJoint>(scene);
      SyncJointsOf<WheelJoint>(scene);
   }

   template<typename T>
   void SyncJointsOf(Scene& scene) {
      scene.Each<const T>([&](const Entity entity, const T& joint) {
         SyncJoint(scene, entity, joint);
      });
   }

   // Destroys the joint's Box3D joint, if it has one. One whose body was destroyed has already
   // gone with it, which the id's generation tells.
   static void DestroyJoint(PhysicsJoint& record) {
      if (b3Joint_IsValid(record.id)) {
         b3DestroyJoint(record.id, true);
      }
      record.id = b3_nullJointId;
   }

   // Logs why a joint cannot be built, once.
   static void WarnJoint(PhysicsJoint& record, const std::string_view reason) {
      if (!record.isWarned) {
         PKZL_CORE_LOG_WARN("The joint on entity {} is not built: {}", record.entity, reason);
         record.isWarned = true;
      }
   }

   template<typename T>
   void SyncJoint(Scene& scene, const Entity entity, const T& joint) {
      PhysicsJoint& record = joints.try_emplace(JointKey{entity, GetJointType(joint)}).first->second;
      record.entity = entity;
      record.type = GetJointType(joint);
      if (joint.IsBroken) {
         DestroyJoint(record);
         return;
      }

      // Both bodies must exist, unless the joint is to the world. A connected entity that is
      // missing may be yet to gain its collider, or have been destroyed: either way, the joint
      // waits.
      const bool isToWorld = joint.ConnectedBody.Value == 0;
      const Entity connected = isToWorld ? Entity{} : scene.FindEntity(joint.ConnectedBody);
      const PhysicsBody* body = FindBody(entity);
      const PhysicsBody* connectedBody = connected.IsNull() ? nullptr : FindBody(connected);
      if (body == nullptr || (!isToWorld && connectedBody == nullptr)) {
         DestroyJoint(record);
         return;
      }
      if (connected == entity) {
         DestroyJoint(record);
         WarnJoint(record, "it is connected to its own entity");
         return;
      }
      // Box3D cannot join two bodies that never move, and there would be nothing to hold.
      const bool isConnectedStatic = connectedBody == nullptr || connectedBody->type == BodyType::Static;
      if (body->type == BodyType::Static && isConnectedStatic) {
         DestroyJoint(record);
         WarnJoint(record, "both of its bodies are static");
         return;
      }
      record.isWarned = false;

      const rtm::vector4f scale = scene.ComputeWorldTransform(entity).Scale;
      const rtm::vector4f connectedScale = connected.IsNull() ? rtm::vector_set(1.0f) : scene.ComputeWorldTransform(connected).Scale;
      const T* built = std::get_if<T>(&record.settings);
      const bool isSameFrame = record.hasFrames && IsSameFrame(*built, joint) && record.connected == connected && AreEqual(record.scale, scale) && AreEqual(record.connectedScale, connectedScale);
      if (!isSameFrame) {
         DestroyJoint(record);
         record.hasFrames = false;
      }

      const b3BodyId bodyA = connectedBody != nullptr ? connectedBody->id : groundId;
      if (!b3Joint_IsValid(record.id)) {
         // New, moved, mended, or destroyed by Box3D along with a body that was rebuilt, which
         // keeps its frames.
         if (!record.hasFrames) {
            record.frames = FindJointFrames(joint, bodyA, body->id, scale, connectedScale);
            record.hasFrames = true;
            record.connected = connected;
            record.scale = scale;
            record.connectedScale = connectedScale;
         }
         record.id = CreateJoint(worldId, bodyA, body->id, record.frames, joint, &record);
         record.settings = joint;
         return;
      }
      if (!IsSameDrive(*built, joint)) {
         ApplyDrive(record.id, joint);
         b3Joint_WakeBodies(record.id);
         record.settings = joint;
      }
   }

   // Where a joint goes on each of its bodies. Its frame on the entity's body (bodyB) is the
   // component's, scaled with the entity; its frame on the connected body (bodyA) is the same
   // place in the world, as the two bodies are now:
   //
   //    world = poseB * onB,   so   onA = inverse(poseA) * world
   //
   // A distance joint is the exception: its two ends are separate points, the second given by
   // its ConnectedAnchor on the connected body (or in the world, where the ground body is at the
   // origin, unturned).
   template<typename T>
   static JointFrames FindJointFrames(const T& joint, const b3BodyId bodyA, const b3BodyId bodyB, const rtm::vector4f scale, const rtm::vector4f connectedScale) {
      const b3Transform onB = ToB3JointFrame(GetJointType(joint), GetJointFrame(joint, scale));
      if constexpr (std::same_as<T, DistanceJoint>) {
         const b3Transform onA{.p = ToB3Vector(rtm::vector_mul(joint.ConnectedAnchor, connectedScale)), .q = b3Quat_identity};
         return {.onA = onA, .onB = onB};
      } else {
         const b3WorldTransform world = b3MulWorldTransforms(b3Body_GetTransform(bodyB), onB);
         return {.onA = b3InvMulWorldTransforms(b3Body_GetTransform(bodyA), world), .onB = onB};
      }
   }

   // Breaks the joints Box3D reports as having reached their thresholds in the step just taken
   // (see "Joints" in PhysicsWorld.h). Box3D reports a joint every step its force stays over the
   // threshold, but it is destroyed at the first.
   void ReadJointEvents() {
      const b3JointEvents jointEvents = b3World_GetJointEvents(worldId);
      for (const b3JointEvent& event : std::span(jointEvents.jointEvents, static_cast<size_t>(jointEvents.count))) {
         // Ragdoll joints have no user data, and no break thresholds, so should not be reported.
         if (!b3Joint_IsValid(event.jointId) || event.userData == nullptr) {
            continue;
         }
         PhysicsJoint& record = *static_cast<PhysicsJoint*>(event.userData);
         DestroyJoint(record);
         record.isBreaking = true;
         events.jointBreaks.push_back({.entity = record.entity, .connectedBody = record.connected, .type = record.type});
      }
   }

   // Writes each joint's state to its component: IsBroken for the joints that broke in this
   // frame's steps, and the readings (angle, translation, length) of those that are whole.
   void WriteJoints(Scene& scene) {
      for (PhysicsJoint& record : joints | std::views::values) {
         switch (record.type) {
            case JointType::Hinge:
               WriteJoint(scene.Get<HingeJoint>(record.entity), record);
               break;
            case JointType::Slider:
               WriteJoint(scene.Get<SliderJoint>(record.entity), record);
               break;
            case JointType::Ball:
               WriteJoint(scene.Get<BallJoint>(record.entity), record);
               break;
            case JointType::Fixed:
               WriteJoint(scene.Get<FixedJoint>(record.entity), record);
               break;
            case JointType::Distance:
               WriteJoint(scene.Get<DistanceJoint>(record.entity), record);
               break;
            case JointType::Wheel:
               WriteJoint(scene.Get<WheelJoint>(record.entity), record);
               break;
         }
      }
   }

   template<typename T>
   static void WriteJoint(T& joint, PhysicsJoint& record) {
      if (record.isBreaking) {
         joint.IsBroken = true;
         record.isBreaking = false;
      }
      if (b3Joint_IsValid(record.id)) {
         ReadState(record.id, joint);
      }
   }

   const PhysicsJoint* FindJoint(const Entity entity, const JointType type) const {
      const auto found = joints.find(JointKey{entity, type});
      return found != joints.end() && b3Joint_IsValid(found->second.id) ? &found->second : nullptr;
   }

   // Moves every kinematic character by how far its Transform moved since the last frame, or,
   // while paused (deltaTime zero), teleports it there.
   void MoveCharacters(Scene& scene, const float deltaTime) {
      std::erase_if(characters, [&](auto& entry) {
         const CharacterController* controller = scene.IsValid(entry.first) ? scene.TryGet<CharacterController>(entry.first) : nullptr;
         if (controller != nullptr && IsKinematic(*controller) && !suspendedCharacters.contains(entry.first)) {
            return false;
         }
         // Whatever it touched and was inside, it no longer is.
         UpdateKinematicEvents(entry.first, entry.second, {}, {});
         return true;
      });

      scene.Each<CharacterController, Transform>([&](const Entity entity, CharacterController& controller, Transform& transform) {
         if (!IsKinematic(controller) || suspendedCharacters.contains(entity)) {
            return;
         }
         const Transform world = scene.ComputeWorldTransform(entity);
         auto [found, isNew] = characters.try_emplace(entity);
         KinematicCharacter& character = found->second;
         KinematicCharacterMoverState& state = character.mover;
         if (isNew || deltaTime <= 0.0f) {
            // A character placed somewhere new has not looked for ground there yet. One that has
            // not moved (the world is paused) keeps its last probe, to be inspected.
            const b3Pos position = ToB3Pos(world.Translation);
            if (isNew || b3LengthSquared(b3SubPos(position, state.position)) > 0.0f) {
               state.probe.reset();
            }
            state.position = position;
            // Put back after being suspended, it was moving: the next frame measures its own move
            // again, and until then this is the best there is. Left as it was, GroundVelocity
            // would say how fast it moved before it was suspended.
            if (const std::optional<rtm::float3f> velocity = FindResumedVelocity(entity)) {
               controller.GroundVelocity = *velocity;
               character.velocity = {velocity->x, velocity->y, velocity->z};
            }
            return;
         }

         // Whatever moved the Transform this frame (root motion, gameplay) says where the
         // character would like to go: the move is from where physics last put it to there.
         const b3Pos start = state.position;
         const b3Vec3 move = b3SubPos(ToB3Pos(world.Translation), start);
         MoveKinematicCharacter(worldId, controller, state, move, MakeCharacterQueryFilter(layers, controller.Layer), -Gravity, deltaTime);
         const b3Vec3 velocity = b3MulSV(1.0f / deltaTime, b3SubPos(state.position, start));
         character.velocity = velocity;
         const b3Vec3 groundVelocity = b3Sub(velocity, state.groundVelocity);
         controller.GroundVelocity = {groundVelocity.x, groundVelocity.y, groundVelocity.z};

         // Where the capsule ended up becomes the character's place, relative to its parent.
         Transform placed = world;
         placed.Translation = FromB3Pos(state.position);
         transform = RelativeTransform(placed, scene.ComputeParentWorldTransform(entity), transform);

         std::vector<Entity> touching;
         for (const b3ShapeId shape : state.touching) {
            if (const Entity touched = GetEntity(shape); !std::ranges::contains(touching, touched)) {
               touching.push_back(touched);
            }
         }
         UpdateKinematicEvents(entity, character, touching, FindSensorsAround(controller, state.position));
      });
   }

   // The sensors a kinematic character, with its feet at position, is inside. Box3D's sensors only
   // notice shapes, and the character has none, so the world asks instead: an overlap query whose
   // filter finds only the sensors that accept the character's layer (see CollisionFilters.h). The
   // query's capsule reaches down to the feet, as a dynamic character's sensor visitor does, so a
   // thin sensor on the floor notices the character.
   std::vector<Entity> FindSensorsAround(const CharacterController& controller, const b3Pos position) const {
      const b3Capsule capsule = MakeCharacterSensorCapsule(controller);
      const std::array<b3Vec3, 2> points = {capsule.center1, capsule.center2};
      const b3ShapeProxy proxy{.points = points.data(), .count = 2, .radius = capsule.radius};
      std::vector<Entity> sensors;
      b3World_OverlapShape(
         worldId, position, &proxy, MakeSensorQueryFilter(layers, controller.Layer), [](const b3ShapeId shape, void* context) {
            auto& found = *static_cast<std::vector<Entity>*>(context);
            if (const Entity entity = GetEntity(shape); !std::ranges::contains(found, entity)) {
               found.push_back(entity);
            }
            return true;
         },
         &sensors
      );
      return sensors;
   }

   // Reports what a kinematic character has started and stopped touching, and the sensors it has
   // entered and left, since its last move, and remembers them for the next.
   void UpdateKinematicEvents(const Entity entity, KinematicCharacter& character, const std::vector<Entity>& touching, const std::vector<Entity>& sensors) {
      ReportChanges(character.touching, touching, [&](const Entity touched, const TouchPhase phase) {
         events.contacts.push_back({.entityA = entity, .entityB = touched, .phase = phase});
      });
      ReportChanges(character.sensors, sensors, [&](const Entity sensor, const TouchPhase phase) {
         events.sensors.push_back({.sensor = sensor, .visitor = entity, .phase = phase});
      });
   }

   // Turns Box3D's events from the step just taken into the engine's, and then forgets the
   // shapes destroyed before it, whose end events those were.
   //
   // Box3D keeps each kind of event in two arrays, begins and ends, valid until the next step. A
   // step cannot begin and end the same pair, but an end can come from a shape destroyed before
   // the step (a body rebuilt with new settings ends its old shape's contacts and begins its new
   // one's), so ends are read first, to keep the order things happened in.
   void ReadEvents() {
      const auto addSensorEvent = [&](const b3ShapeId sensorShape, const b3ShapeId visitorShape, const TouchPhase phase) {
         const Entity sensor = FindShapeEntity(sensorShape);
         const Entity visitor = FindShapeEntity(visitorShape);
         if (!sensor.IsNull() && !visitor.IsNull()) {
            events.sensors.push_back({.sensor = sensor, .visitor = visitor, .phase = phase});
         }
      };
      const b3SensorEvents sensorEvents = b3World_GetSensorEvents(worldId);
      for (const b3SensorEndTouchEvent& event : std::span(sensorEvents.endEvents, static_cast<size_t>(sensorEvents.endCount))) {
         addSensorEvent(event.sensorShapeId, event.visitorShapeId, TouchPhase::End);
      }
      for (const b3SensorBeginTouchEvent& event : std::span(sensorEvents.beginEvents, static_cast<size_t>(sensorEvents.beginCount))) {
         addSensorEvent(event.sensorShapeId, event.visitorShapeId, TouchPhase::Begin);
      }

      const auto addContactEvent = [&](const b3ShapeId shapeA, const b3ShapeId shapeB, const TouchPhase phase) {
         const Entity entityA = FindShapeEntity(shapeA);
         const Entity entityB = FindShapeEntity(shapeB);
         // A ragdoll touching itself is not news to the game.
         if (!entityA.IsNull() && !entityB.IsNull() && entityA != entityB) {
            events.contacts.push_back({.entityA = entityA, .entityB = entityB, .phase = phase});
         }
      };
      const b3ContactEvents contactEvents = b3World_GetContactEvents(worldId);
      for (const b3ContactEndTouchEvent& event : std::span(contactEvents.endEvents, static_cast<size_t>(contactEvents.endCount))) {
         addContactEvent(event.shapeIdA, event.shapeIdB, TouchPhase::End);
      }
      for (const b3ContactBeginTouchEvent& event : std::span(contactEvents.beginEvents, static_cast<size_t>(contactEvents.beginCount))) {
         addContactEvent(event.shapeIdA, event.shapeIdB, TouchPhase::Begin);
      }
      for (const b3ContactHitEvent& event : std::span(contactEvents.hitEvents, static_cast<size_t>(contactEvents.hitCount))) {
         const Entity entityA = FindShapeEntity(event.shapeIdA);
         const Entity entityB = FindShapeEntity(event.shapeIdB);
         if (!entityA.IsNull() && !entityB.IsNull() && entityA != entityB) {
            events.hits.push_back({.point = FromB3Pos(event.point), .normal = FromB3Vector(event.normal), .entityA = entityA, .entityB = entityB, .approachSpeed = event.approachSpeed});
         }
      }

      for (const uint64_t shape : retiredShapes) {
         shapeEntities.erase(shape);
      }
      retiredShapes.clear();
   }

   // Takes as many fixed steps as the accumulated time allows (see "The fixed time step" in
   // PhysicsWorld.h).
   void Step(Scene& scene, const float deltaTime) {
      accumulator += deltaTime;
      const int stepCount = static_cast<int>(accumulator / FixedDeltaTime);
      accumulator -= static_cast<float>(stepCount) * FixedDeltaTime;
      if (stepCount == 0) {
         return;
      }

      // Kinematic bodies are given the velocity that carries them to their Transform by the end
      // of this frame's steps. Box3D moves them by it, and contacts push dynamic bodies out of
      // their way as they go. A body that has not moved is given zero velocity, and is not woken.
      for (PhysicsBody& body : bodies | std::views::values) {
         if (body.type != BodyType::Kinematic) {
            continue;
         }
         const Transform world = scene.ComputeWorldTransform(body.entity);
         const bool isMoving = !IsSamePlacement(world, body.lastWorld);
         body.lastWorld = world;
         const b3WorldTransform target{.p = ToB3Pos(world.Translation), .q = ToB3Quat(rtm::quat_normalize(world.Rotation))};
         b3Body_SetTargetTransform(body.id, target, static_cast<float>(stepCount) * FixedDeltaTime, isMoving);
      }
      FollowRagdollTargets(static_cast<float>(stepCount) * FixedDeltaTime);

      for (int i = 0; i < stepCount; ++i) {
         for (PhysicsBody& body : bodies | std::views::values) {
            body.previousPose = body.currentPose;
            ApplyForces(body);
         }
         // Dynamic characters steer their joints before every step, as Box3D's sample does: the
         // ground under them, and so the pogo and the friction, changes from step to step.
         for (DynamicCharacter& character : dynamicCharacters | std::views::values) {
            character.body.previousPose = character.body.currentPose;
            ApplyForces(character.body);
            character.mover.Step(scene.Get<CharacterController>(character.body.entity), character.desiredVelocity, FixedDeltaTime);
         }
         for (Ragdoll& ragdoll : ragdolls | std::views::values) {
            for (PhysicsBody& bone : ragdoll.bones) {
               bone.previousPose = bone.currentPose;
            }
         }
         b3World_Step(worldId, FixedDeltaTime, SubStepCount);
         tasks.usedCount = 0;
         // Box3D's event buffers last only until the next step, so each step's are read now.
         ReadEvents();
         ReadJointEvents();
         for (PhysicsBody& body : bodies | std::views::values) {
            if (body.type == BodyType::Dynamic) {
               body.currentPose = b3Body_GetTransform(body.id);
            }
         }
         for (DynamicCharacter& character : dynamicCharacters | std::views::values) {
            character.body.currentPose = b3Body_GetTransform(character.body.id);
         }
         // Kinematic ragdolls too: they are read back, not written to Transforms, and where Box3D
         // has moved them is where they are.
         for (Ragdoll& ragdoll : ragdolls | std::views::values) {
            for (PhysicsBody& bone : ragdoll.bones) {
               bone.currentPose = b3Body_GetTransform(bone.id);
            }
         }
      }
   }

   // Gives a body the force and torque gathered for this Update's steps (see
   // PhysicsWorld::ApplyForce). Box3D clears them after each step, so this is done before each.
   static void ApplyForces(const PhysicsBody& body) {
      if (body.type != BodyType::Dynamic) {
         return;
      }
      if (b3LengthSquared(body.force) > 0.0f) {
         b3Body_ApplyForceToCenter(body.id, body.force, true);
      }
      if (b3LengthSquared(body.torque) > 0.0f) {
         b3Body_ApplyTorque(body.id, body.torque, true);
      }
   }

   // Forgets the forces gathered for the Update just finished.
   void ClearForces() {
      for (PhysicsBody& body : bodies | std::views::values) {
         body.force = {0.0f, 0.0f, 0.0f};
         body.torque = {0.0f, 0.0f, 0.0f};
      }
      for (DynamicCharacter& character : dynamicCharacters | std::views::values) {
         character.body.force = {0.0f, 0.0f, 0.0f};
         character.body.torque = {0.0f, 0.0f, 0.0f};
      }
   }

   // Writes each dynamic character's position to its Transform, interpolated as dynamic bodies
   // are, and its state to its controller. Only the position: the body cannot turn, and the
   // character faces whichever way gameplay turned its Transform.
   void WriteDynamicCharacters(Scene& scene) {
      const float alpha = accumulator / FixedDeltaTime;
      for (DynamicCharacter& character : dynamicCharacters | std::views::values) {
         const Entity entity = character.body.entity;
         Transform world = scene.ComputeWorldTransform(entity);
         world.Translation = rtm::vector_lerp(FromB3Pos(character.body.previousPose.p), FromB3Pos(character.body.currentPose.p), alpha);
         Transform& transform = scene.Get<Transform>(entity);
         transform = RelativeTransform(world, scene.ComputeParentWorldTransform(entity), transform);
         character.body.lastWorld = world;

         CharacterController& controller = scene.Get<CharacterController>(entity);
         controller.IsGrounded = character.mover.IsGrounded();
         controller.VerticalSpeed = b3Body_GetLinearVelocity(character.body.id).y;
         const b3Vec3 groundVelocity = character.mover.GetGroundVelocity();
         controller.GroundVelocity = {groundVelocity.x, groundVelocity.y, groundVelocity.z};
         character.writtenVerticalSpeed = controller.VerticalSpeed;
      }
   }

   // Writes each dynamic body's pose to its Transform, interpolated between its last two steps
   // by how far the accumulator is into the next one.
   void WriteDynamicTransforms(Scene& scene) {
      const float alpha = accumulator / FixedDeltaTime;
      for (PhysicsBody& body : bodies | std::views::values) {
         if (body.type != BodyType::Dynamic) {
            continue;
         }
         Transform world = scene.ComputeWorldTransform(body.entity);
         // Rotation is interpolated by normalised linear interpolation (nlerp), which is close
         // enough to a true slerp for the small rotation a body makes in one step.
         const rtm::vector4f previous = FromB3Pos(body.previousPose.p);
         world.Translation = rtm::vector_lerp(previous, FromB3Pos(body.currentPose.p), alpha);
         world.Rotation = rtm::quat_lerp(FromB3Quat(body.previousPose.q), FromB3Quat(body.currentPose.q), alpha);

         Transform& transform = scene.Get<Transform>(body.entity);
         transform = RelativeTransform(world, scene.ComputeParentWorldTransform(body.entity), transform);
         body.lastTransform = transform;
      }
   }

   // Builds entity's ragdoll (see PhysicsWorld::CreateRagdoll), which has been checked.
   void CreateRagdoll(const Entity entity, const RagdollDefinition& definition, const std::span<const RagdollBonePlacement> placements, const RagdollSettings& settings) {
      if (const auto found = ragdolls.find(entity); found != ragdolls.end()) {
         DestroyRagdoll(found->second);
         ragdolls.erase(found);
      }
      Ragdoll& ragdoll = ragdolls[entity];
      const size_t boneCount = definition.bones.size();
      ragdoll.bones.resize(boneCount);
      ragdoll.joints.resize(boneCount);
      ragdoll.targets.resize(boneCount);

      b3Filter filter = MakeShapeFilter(layers, settings.layer, false);
      filter.groupIndex = --lastRagdollGroup;
      const BodyType type = settings.isKinematic ? BodyType::Kinematic : BodyType::Dynamic;
      for (size_t i = 0; i < boneCount; ++i) {
         const RagdollBone& definitionBone = definition.bones[i];
         const RagdollBonePlacement& placement = placements[i];
         PhysicsBody& bone = ragdoll.bones[i];
         bone.entity = entity;
         bone.type = type;
         bone.ragdollBone = static_cast<uint32_t>(i);

         b3BodyDef bodyDef = b3DefaultBodyDef();
         bodyDef.type = ToB3BodyType(type);
         bodyDef.position = ToB3Pos(placement.pose.position);
         bodyDef.rotation = ToB3Quat(rtm::quat_normalize(placement.pose.rotation));
         bodyDef.linearVelocity = ToB3Vector(placement.linearVelocity);
         bodyDef.angularVelocity = ToB3Vector(placement.angularVelocity);
         bodyDef.userData = &bone;
         bone.id = b3CreateBody(worldId, &bodyDef);
         // Out of the group, a bone collides with the other bones as with anything else on their
         // layer. Box3D still keeps it from the bones it is joined to.
         b3Filter boneFilter = filter;
         if (definitionBone.isSelfColliding) {
            boneFilter.groupIndex = 0;
         }
         CreateRagdollShape(bone.id, definitionBone.shape, settings.scale, MakeShapeDef(&bone, boneFilter, false, false));
         RegisterShapes(bone.id, entity);
         bone.currentPose = b3Body_GetTransform(bone.id);
         bone.previousPose = bone.currentPose;
         ragdoll.targets[i] = bone.currentPose;

         if (i > 0) {
            // A checked definition declares every parent before its children.
            const auto parent = std::ranges::find(definition.bones, definitionBone.parent, &RagdollBone::joint);
            const PhysicsBody& parentBone = ragdoll.bones[static_cast<size_t>(parent - definition.bones.begin())];
            ragdoll.joints[i] = CreateRagdollJoint(definition, definitionBone, placement, parentBone.id, bone.id);
         }
      }

      if (settings.poseLeadTime > 0.0f) {
         // Start the bodies early enough that they are drawn in the pose at the end of this Update.
         // Bodies are drawn one step (FixedDeltaTime) behind the clock (see GetRagdollBonePose).
         // The clock ends this Update accumulator + poseLeadTime after the time the bodies start
         // at, so what is drawn then is where they are timeBefore seconds after they start. That is
         // negative in an Update too short to take a step, and the bodies then start ahead of the
         // pose.
         const float timeBefore = accumulator + settings.poseLeadTime - FixedDeltaTime;
         const std::vector<RagdollBonePose> start = MoveBack(definition, placements, settings.scale, timeBefore);
         const std::vector<RagdollBonePose> stepBefore = MoveBack(definition, placements, settings.scale, timeBefore + FixedDeltaTime);
         for (size_t i = 0; i < boneCount; ++i) {
            PhysicsBody& bone = ragdoll.bones[i];
            b3Body_SetTransform(bone.id, ToB3Pos(start[i].position), ToB3Quat(start[i].rotation));
            bone.currentPose = b3Body_GetTransform(bone.id);
            bone.previousPose = {.p = ToB3Pos(stepBefore[i].position), .q = ToB3Quat(stepBefore[i].rotation)};
            ragdoll.targets[i] = bone.currentPose;
         }
      }
   }

   // Estimates the pose the ragdoll had time seconds ago, by running its current velocities
   // backwards. A negative time gives the pose it will have.
   //
   // The root bone is moved and rotated back. Every other bone is only rotated back: its position
   // comes from its parent, so that the two still meet at their joint. If each bone were moved back
   // on its own, in a straight line, the joints would come apart, more so the larger time is.
   static std::vector<RagdollBonePose> MoveBack(const RagdollDefinition& definition, const std::span<const RagdollBonePlacement> placements, const float scale, const float time) {
      std::vector<RagdollBonePose> poses(placements.size());
      for (size_t i = 0; i < placements.size(); ++i) {
         const RagdollBonePlacement& placement = placements[i];
         const rtm::quatf rotation = rtm::quat_normalize(placement.pose.rotation);
         const float speed = rtm::vector_length3(placement.angularVelocity);
         constexpr float minSpeed = 1e-6f;
         const rtm::quatf turn = speed > minSpeed ? rtm::quat_from_axis_angle(rtm::vector_mul(placement.angularVelocity, 1.0f / speed), -speed * time) : rtm::quat_identity();
         // rtm::quat_mul applies its first argument first.
         poses[i].rotation = rtm::quat_normalize(rtm::quat_mul(rotation, turn));
         if (i == 0) {
            const rtm::vector4f center = rtm::vector_mul(rtm::vector_load3(definition.bones[i].shape.center.data()), scale);
            const rtm::vector4f centerBefore = rtm::vector_sub(rtm::vector_add(placement.pose.position, rtm::quat_mul_vector3(center, rotation)), rtm::vector_mul(placement.linearVelocity, time));
            poses[i].position = rtm::vector_sub(centerBefore, rtm::quat_mul_vector3(center, poses[i].rotation));
            continue;
         }
         // A checked definition declares every parent before its children.
         const auto parent = static_cast<size_t>(std::ranges::find(definition.bones, definition.bones[i].parent, &RagdollBone::joint) - definition.bones.begin());
         const rtm::vector4f fromParent = rtm::vector_sub(placement.pose.position, placements[parent].pose.position);
         const rtm::vector4f inParent = rtm::quat_mul_vector3(fromParent, rtm::quat_conjugate(rtm::quat_normalize(placements[parent].pose.rotation)));
         poses[i].position = rtm::vector_add(poses[parent].position, rtm::quat_mul_vector3(inParent, poses[parent].rotation));
      }
      return poses;
   }

   // The joint holding a bone (bodyB) to its parent bone (bodyA), as the definition starts it (see
   // "Ragdolls" in PhysicsWorld.h). Its frame on the bone has Z along the joint's axis, at the
   // bone's origin, its joint; its frame on the parent is that frame as it is in the parent in the
   // bind pose, turned towards coneAxis, at the same point in the world as the bones are now:
   //
   //    onB = axis,   onA.q = bind * turn * axis,   onA.p = inverse(poseA) * poseB.p
   //
   // so that in the bind pose, frame B is frame A turned only by the swing from coneAxis to axis.
   RagdollJointRecord CreateRagdollJoint(const RagdollDefinition& definition, const RagdollBone& bone, const RagdollBonePlacement& placement, const b3BodyId bodyA, const b3BodyId bodyB) const {
      const RagdollJoint& joint = bone.constraint;
      RagdollJointRecord record;
      record.type = joint.type;
      const b3Vec3 axis = b3Normalize(ToB3Vector(joint.axis));
      record.axisRotation = b3NormalizeQuat(b3ComputeQuatBetweenUnitVectors(b3Vec3_axisZ, axis));
      if (joint.type == RagdollJointType::Ball && joint.coneAxis) {
         record.coneTurn = b3NormalizeQuat(b3ComputeQuatBetweenUnitVectors(axis, b3Normalize(ToB3Vector(*joint.coneAxis))));
      }
      record.target = ToB3Quat(bone.relaxedRotation);
      record.hertz = std::max(definition.relaxedHertz, 0.0f);
      record.dampingRatio = std::max(definition.relaxedDampingRatio, 0.0f);
      record.friction = std::max(definition.jointFriction, 0.0f);

      const b3Quat bind = ToB3Quat(rtm::quat_normalize(placement.bindRotation));
      const b3Transform onA{.p = b3InvMulWorldTransforms(b3Body_GetTransform(bodyA), b3Body_GetTransform(bodyB)).p, .q = b3MulQuat(bind, b3MulQuat(record.coneTurn, record.axisRotation))};
      const b3Transform onB{.p = {0.0f, 0.0f, 0.0f}, .q = record.axisRotation};
      const b3Quat target = record.ToB3Target(record.target);

      const auto setBase = [&](b3JointDef& base) {
         base.bodyIdA = bodyA;
         base.bodyIdB = bodyB;
         base.localFrameA = onA;
         base.localFrameB = onB;
      };
      switch (joint.type) {
         case RagdollJointType::Ball: {
            b3SphericalJointDef def = b3DefaultSphericalJointDef();
            setBase(def.base);
            def.enableConeLimit = true;
            def.coneAngle = joint.coneAngle;
            def.enableTwistLimit = true;
            def.lowerTwistAngle = joint.lowerTwistAngle;
            def.upperTwistAngle = joint.upperTwistAngle;
            def.enableSpring = record.hertz > 0.0f;
            def.hertz = record.hertz;
            def.dampingRatio = record.dampingRatio;
            def.targetRotation = target;
            // Friction is a motor that tries to hold the joint still, with only so much torque.
            def.enableMotor = true;
            def.motorVelocity = {0.0f, 0.0f, 0.0f};
            def.maxMotorTorque = record.friction;
            record.id = b3CreateSphericalJoint(worldId, &def);
            break;
         }
         case RagdollJointType::Hinge: {
            b3RevoluteJointDef def = b3DefaultRevoluteJointDef();
            setBase(def.base);
            def.enableLimit = true;
            def.lowerAngle = joint.lowerAngle;
            def.upperAngle = joint.upperAngle;
            def.enableSpring = record.hertz > 0.0f;
            def.hertz = record.hertz;
            def.dampingRatio = record.dampingRatio;
            def.targetAngle = b3GetTwistAngle(target);
            def.enableMotor = true;
            def.motorSpeed = 0.0f;
            def.maxMotorTorque = record.friction;
            record.id = b3CreateRevoluteJoint(worldId, &def);
            break;
         }
      }
      return record;
   }

   // Destroys a ragdoll's bodies, and so its joints, which Box3D destroys with them.
   // Makes one of a ragdoll's bones kinematic or dynamic, keeping its velocity, as Box3D does when
   // a body's type changes. A bone made kinematic holds where it is until given a target.
   static void SetBoneKinematic(Ragdoll& ragdoll, const size_t bone, const bool isKinematic) {
      PhysicsBody& body = ragdoll.bones[bone];
      const BodyType type = isKinematic ? BodyType::Kinematic : BodyType::Dynamic;
      if (body.type == type) {
         return;
      }
      body.type = type;
      b3Body_SetType(body.id, ToB3BodyType(type));
      if (isKinematic) {
         ragdoll.targets[bone] = b3Body_GetTransform(body.id);
      }
   }

   void DestroyRagdoll(Ragdoll& ragdoll) {
      for (PhysicsBody& bone : ragdoll.bones) {
         DestroyBody(bone.id);
      }
      ragdoll.bones.clear();
      ragdoll.joints.clear();
   }

   // Destroys the ragdolls of entities that have been destroyed, and, while paused (isAdvancing
   // false), teleports kinematic ragdolls to their new targets.
   void SyncRagdolls(const Scene& scene, const bool isAdvancing) {
      std::erase_if(ragdolls, [&](auto& entry) {
         if (scene.IsValid(entry.first)) {
            return false;
         }
         DestroyRagdoll(entry.second);
         return true;
      });
      if (isAdvancing) {
         return;
      }
      for (Ragdoll& ragdoll : ragdolls | std::views::values) {
         if (!ragdoll.hasNewTargets) {
            continue;
         }
         for (size_t i = 0; i < ragdoll.bones.size(); ++i) {
            PhysicsBody& bone = ragdoll.bones[i];
            if (bone.type != BodyType::Kinematic) {
               continue;
            }
            b3Body_SetTransform(bone.id, ragdoll.targets[i].p, ragdoll.targets[i].q);
            bone.currentPose = b3Body_GetTransform(bone.id);
            bone.previousPose = bone.currentPose;
         }
         ragdoll.hasNewTargets = false;
      }
   }

   // Gives each kinematic ragdoll bone's body the velocity that carries it to its target by the
   // end of this frame's steps, as for kinematic bodies (see Step).
   void FollowRagdollTargets(const float duration) {
      for (Ragdoll& ragdoll : ragdolls | std::views::values) {
         for (size_t i = 0; i < ragdoll.bones.size(); ++i) {
            if (ragdoll.bones[i].type != BodyType::Kinematic) {
               continue;
            }
            const b3BodyId body = ragdoll.bones[i].id;
            const bool isMoving = !AreEqual(b3Body_GetTransform(body), ragdoll.targets[i]);
            b3Body_SetTargetTransform(body, ragdoll.targets[i], duration, isMoving);
         }
         ragdoll.hasNewTargets = false;
      }
   }

   Ragdoll* FindRagdoll(const Entity entity) {
      const auto found = ragdolls.find(entity);
      return found != ragdolls.end() ? &found->second : nullptr;
   }

   const Ragdoll* FindRagdoll(const Entity entity) const {
      const auto found = ragdolls.find(entity);
      return found != ragdolls.end() ? &found->second : nullptr;
   }

   const PhysicsBody* FindRagdollBone(const Entity entity, const uint32_t bone) const {
      const Ragdoll* ragdoll = FindRagdoll(entity);
      return ragdoll != nullptr && bone < ragdoll->bones.size() ? &ragdoll->bones[bone] : nullptr;
   }

   const PhysicsBody* FindDynamicRagdollBone(const Entity entity, const uint32_t bone) const {
      const PhysicsBody* body = FindRagdollBone(entity, bone);
      return body != nullptr && body->type == BodyType::Dynamic ? body : nullptr;
   }

   // A bone's joint, if it has one: every bone but the root.
   RagdollJointRecord* FindRagdollJoint(const Entity entity, const uint32_t bone) {
      Ragdoll* ragdoll = FindRagdoll(entity);
      if (ragdoll == nullptr || bone >= ragdoll->joints.size() || B3_IS_NULL(ragdoll->joints[bone].id)) {
         return nullptr;
      }
      return &ragdoll->joints[bone];
   }

   const RagdollJointRecord* FindRagdollJoint(const Entity entity, const uint32_t bone) const {
      return const_cast<Impl*>(this)->FindRagdollJoint(entity, bone);
   }

   const PhysicsBody* FindBody(const Entity entity) const {
      if (const auto found = bodies.find(entity); found != bodies.end()) {
         return &found->second;
      }
      const auto found = dynamicCharacters.find(entity);
      return found != dynamicCharacters.end() ? &found->second.body : nullptr;
   }

   DynamicCharacter* FindDynamicCharacter(const Entity entity) {
      const auto found = dynamicCharacters.find(entity);
      return found != dynamicCharacters.end() ? &found->second : nullptr;
   }

   const PhysicsBody* FindDynamicBody(const Entity entity) const {
      const PhysicsBody* body = FindBody(entity);
      return body != nullptr && body->type == BodyType::Dynamic ? body : nullptr;
   }

   PhysicsBody* FindDynamicBody(const Entity entity) {
      return const_cast<PhysicsBody*>(std::as_const(*this).FindDynamicBody(entity));
   }
};


namespace {

// Finds the closest hit of a ray or shape cast, passing over the ignored entity's colliders.
struct ClosestHit {
   Entity ignored;
   std::optional<PhysicsHit> hit;
   float fraction = 1.0f;
};


float
FindClosest(const b3ShapeId shape, const b3Pos point, const b3Vec3 normal, const float fraction, uint64_t, int, int, void* context) {
   ClosestHit& closest = *static_cast<ClosestHit*>(context);
   const Entity entity = GetEntity(shape);
   if (entity == closest.ignored) {
      // Ignore this shape, and carry on.
      return -1.0f;
   }
   if (fraction < closest.fraction) {
      closest.fraction = fraction;
      const auto& body = *static_cast<const PhysicsBody*>(b3Shape_GetUserData(shape));
      closest.hit = PhysicsHit{.point = FromB3Pos(point), .normal = FromB3Vector(normal), .entity = entity, .bone = body.ragdollBone};
   }
   // Clip the cast here: only closer hits are wanted from now on.
   return fraction;
}


// Sweeps a shape, and returns the first collider it touches. A shape to cast is a "proxy": a few
// points, relative to origin, rounded by a radius. One point is a sphere, and two are a capsule.
std::optional<PhysicsHit>
CastProxy(const b3WorldId worldId, const rtm::vector4f origin, const std::span<const b3Vec3> points, const float radius, const rtm::vector4f direction, const float maxDistance, const Entity ignored, const uint32_t layerMask) {
   if (B3_IS_NULL(worldId) || maxDistance <= 0.0f) {
      return std::nullopt;
   }
   const b3ShapeProxy proxy{.points = points.data(), .count = static_cast<int>(points.size()), .radius = radius};
   ClosestHit closest{.ignored = ignored};
   // Qualified, as this namespace's own ToB3Vector would otherwise hide the one for vector4f.
   b3World_CastShape(worldId, ToB3Pos(origin), &proxy, Pikzel::ToB3Vector(rtm::vector_mul(direction, maxDistance)), MakeQueryFilter(layerMask), FindClosest, &closest);
   if (closest.hit) {
      closest.hit->distance = closest.fraction * maxDistance;
   }
   return closest.hit;
}

}


PhysicsWorld::PhysicsWorld(JobPool& jobs)
: m_Impl(std::make_unique<Impl>(jobs)) {}


PhysicsWorld::~PhysicsWorld() = default;


void
PhysicsWorld::Update(Scene& scene, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   if (B3_IS_NULL(m_Impl->worldId)) {
      m_Impl->Create();
   }
   const bool isAdvancing = deltaTime > 0.0f;
   m_Impl->events.Clear();
   std::erase_if(m_Impl->suspendedCharacters, [&](const auto& entry) {
      return !scene.IsValid(entry.first);
   });
   m_Impl->TrackSuspendedCharacters(scene, deltaTime);
   m_Impl->SyncBodies(scene, isAdvancing);
   m_Impl->SyncDynamicCharacters(scene, deltaTime);
   m_Impl->SyncJoints(scene);
   m_Impl->SyncRagdolls(scene, isAdvancing);
   // Kinematic characters move first, so the impulses they give the bodies they walk into are
   // simulated in this frame's steps.
   m_Impl->MoveCharacters(scene, deltaTime);
   // Those put back have been built again by now, or have no controller to build.
   m_Impl->resumedCharacters.clear();
   if (isAdvancing) {
      m_Impl->Step(scene, deltaTime);
      m_Impl->WriteDynamicTransforms(scene);
      m_Impl->WriteDynamicCharacters(scene);
      m_Impl->WriteJoints(scene);
   }
   // While paused nothing steps, and a force is for the steps of the frame it was applied in, so
   // forces are forgotten either way.
   m_Impl->ClearForces();
}


bool
PhysicsWorld::IsStepDue(const float deltaTime) const {
   // Worked out as Step does, so that rounding cannot make the two disagree.
   return static_cast<int>((m_Impl->accumulator + deltaTime) / FixedDeltaTime) > 0;
}


void
PhysicsWorld::Clear() {
   m_Impl->Destroy();
}


void
PhysicsWorld::SetCollisionMesh(const AssetId id, std::shared_ptr<const CollisionMesh> mesh) {
   m_Impl->collisionMeshes.insert_or_assign(id, std::move(mesh));
}


void
PhysicsWorld::SetCollisionLayers(CollisionLayers layers) {
   // Bodies whose filters this changes are rebuilt by the next Update, as for any change of
   // settings (see SyncBodies).
   m_Impl->layers = std::move(layers);
}


const CollisionLayers&
PhysicsWorld::GetCollisionLayers() const {
   return m_Impl->layers;
}


const PhysicsEvents&
PhysicsWorld::GetEvents() const {
   return m_Impl->events;
}


std::optional<PhysicsHit>
PhysicsWorld::CastRay(const rtm::vector4f origin, const rtm::vector4f direction, const float maxDistance, const Entity ignored, const uint32_t layerMask) const {
   if (B3_IS_NULL(m_Impl->worldId) || maxDistance <= 0.0f) {
      return std::nullopt;
   }
   ClosestHit closest{.ignored = ignored};
   b3World_CastRay(m_Impl->worldId, ToB3Pos(origin), ToB3Vector(rtm::vector_mul(direction, maxDistance)), MakeQueryFilter(layerMask), FindClosest, &closest);
   if (closest.hit) {
      closest.hit->distance = closest.fraction * maxDistance;
   }
   return closest.hit;
}


std::optional<PhysicsHit>
PhysicsWorld::CastSphere(const rtm::vector4f origin, const float radius, const rtm::vector4f direction, const float maxDistance, const Entity ignored, const uint32_t layerMask) const {
   const std::array<b3Vec3, 1> points{b3Vec3{0.0f, 0.0f, 0.0f}};
   return CastProxy(m_Impl->worldId, origin, points, radius, direction, maxDistance, ignored, layerMask);
}


std::optional<PhysicsHit>
PhysicsWorld::CastCapsule(const rtm::vector4f start, const rtm::vector4f end, const float radius, const rtm::vector4f direction, const float maxDistance, const Entity ignored, const uint32_t layerMask) const {
   const std::array<b3Vec3, 2> points{b3Vec3{0.0f, 0.0f, 0.0f}, ToB3Vector(rtm::vector_sub(end, start))};
   return CastProxy(m_Impl->worldId, start, points, radius, direction, maxDistance, ignored, layerMask);
}


std::vector<Entity>
PhysicsWorld::OverlapSphere(const rtm::vector4f center, const float radius, const uint32_t layerMask) const {
   std::vector<Entity> entities;
   OverlapSphere(center, radius, entities, layerMask);
   return entities;
}


void
PhysicsWorld::OverlapSphere(const rtm::vector4f center, const float radius, std::vector<Entity>& entities, const uint32_t layerMask) const {
   entities.clear();
   if (B3_IS_NULL(m_Impl->worldId)) {
      return;
   }
   const b3Vec3 point{0.0f, 0.0f, 0.0f};
   const b3ShapeProxy proxy{.points = &point, .count = 1, .radius = radius};
   b3World_OverlapShape(
      m_Impl->worldId, ToB3Pos(center), &proxy, MakeQueryFilter(layerMask), [](const b3ShapeId shape, void* context) {
         auto& found = *static_cast<std::vector<Entity>*>(context);
         const Entity entity = GetEntity(shape);
         // An entity has one shape today, but a compound collider would report each of its shapes.
         if (!std::ranges::contains(found, entity)) {
            found.push_back(entity);
         }
         return true;
      },
      &entities
   );
}


void
PhysicsWorld::GetSensorOverlaps(const Entity sensor, std::vector<Entity>& visitors) const {
   visitors.clear();
   const auto found = m_Impl->bodies.find(sensor);
   if (found == m_Impl->bodies.end() || B3_IS_NULL(found->second.id)) {
      return;
   }
   const auto add = [&visitors](const Entity visitor) {
      if (!visitor.IsNull() && !std::ranges::contains(visitors, visitor)) {
         visitors.push_back(visitor);
      }
   };
   // Box3D keeps each sensor shape's visitors as of its last step: bodies' shapes, dynamic
   // characters' included. They may name shapes destroyed since, which are passed over.
   std::array<b3ShapeId, 8> shapes;
   const int shapeCount = b3Body_GetShapes(found->second.id, shapes.data(), static_cast<int>(shapes.size()));
   std::vector<b3ShapeId>& shapeVisitors = m_Impl->sensorVisitors;
   for (int i = 0; i < shapeCount; ++i) {
      shapeVisitors.resize(static_cast<size_t>(b3Shape_GetSensorCapacity(shapes[i])));
      const int count = b3Shape_GetSensorData(shapes[i], shapeVisitors.data(), static_cast<int>(shapeVisitors.size()));
      for (int j = 0; j < count; ++j) {
         if (b3Shape_IsValid(shapeVisitors[j])) {
            add(GetEntity(shapeVisitors[j]));
         }
      }
   }
   // A kinematic character has no shape for Box3D's sensors to see; the world finds the sensors
   // it is in itself, after each move (see Impl::FindSensorsAround).
   for (const auto& [entity, character] : m_Impl->characters) {
      if (std::ranges::contains(character.sensors, sensor)) {
         add(entity);
      }
   }
}


std::optional<CharacterGroundProbe>
PhysicsWorld::InspectGroundProbe(const Entity entity) const {
   if (const auto found = m_Impl->dynamicCharacters.find(entity); found != m_Impl->dynamicCharacters.end()) {
      const std::optional<GroundProbe>& probe = found->second.mover.GetProbe();
      return probe ? std::optional(ToCharacterGroundProbe(*probe)) : std::nullopt;
   }
   const auto found = m_Impl->characters.find(entity);
   if (found == m_Impl->characters.end() || !found->second.mover.probe) {
      return std::nullopt;
   }
   return ToCharacterGroundProbe(*found->second.mover.probe);
}


void
PhysicsWorld::SetCharacterSuspended(const Entity entity, const bool isSuspended) {
   // The next Update takes the character out of the world, or builds it again, as it does for a
   // controller removed or added.
   if (isSuspended) {
      m_Impl->suspendedCharacters.try_emplace(entity);
      m_Impl->resumedCharacters.erase(entity);
   } else if (auto suspended = m_Impl->suspendedCharacters.extract(entity)) {
      m_Impl->resumedCharacters.insert_or_assign(entity, suspended.mapped());
   }
}


bool
PhysicsWorld::IsCharacterSuspended(const Entity entity) const {
   return m_Impl->suspendedCharacters.contains(entity);
}


bool
PhysicsWorld::IsRunning() const {
   return B3_IS_NON_NULL(m_Impl->worldId);
}


bool
PhysicsWorld::HasBody(const Entity entity) const {
   return m_Impl->FindBody(entity) != nullptr;
}


bool
PhysicsWorld::HasJoint(const Entity entity, const JointType type) const {
   return m_Impl->FindJoint(entity, type) != nullptr;
}


std::optional<JointPose>
PhysicsWorld::InspectJoint(const Entity entity, const JointType type) const {
   const PhysicsJoint* joint = m_Impl->FindJoint(entity, type);
   if (joint == nullptr) {
      return std::nullopt;
   }
   const auto toWorld = [&](const b3BodyId body, const b3Transform frame) {
      const b3WorldTransform world = b3MulWorldTransforms(b3Body_GetTransform(body), frame);
      return FromB3JointFrame(type, {.p = ToB3Vector(FromB3Pos(world.p)), .q = world.q});
   };
   return JointPose{
      .connected = toWorld(b3Joint_GetBodyA(joint->id), b3Joint_GetLocalFrameA(joint->id)),
      .entity = toWorld(b3Joint_GetBodyB(joint->id), b3Joint_GetLocalFrameB(joint->id)),
   };
}


std::optional<BodyType>
PhysicsWorld::GetBodyType(const Entity entity) const {
   const PhysicsBody* body = m_Impl->FindBody(entity);
   return body != nullptr ? std::optional(body->type) : std::nullopt;
}


float
PhysicsWorld::GetMass(const Entity entity) const {
   const PhysicsBody* body = m_Impl->FindDynamicBody(entity);
   return body != nullptr ? b3Body_GetMass(body->id) : 0.0f;
}


rtm::vector4f
PhysicsWorld::GetAngularVelocity(const Entity entity) const {
   const PhysicsBody* body = m_Impl->FindBody(entity);
   return body != nullptr ? FromB3Vector(b3Body_GetAngularVelocity(body->id)) : rtm::vector_zero();
}


void
PhysicsWorld::SetAngularVelocity(const Entity entity, const rtm::vector4f velocity) {
   // A dynamic character's body cannot turn (its rotation is locked), so there is nothing to set.
   if (m_Impl->FindDynamicCharacter(entity) != nullptr) {
      return;
   }
   if (const PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      b3Body_SetAngularVelocity(body->id, ToB3Vector(velocity));
      b3Body_SetAwake(body->id, true);
   } else if (m_Impl->FindBody(entity) == nullptr && !m_Impl->characters.contains(entity)) {
      m_Impl->pendingVelocities[entity].angular = ToB3Vector(velocity);
   }
}


rtm::vector4f
PhysicsWorld::GetLinearVelocity(const Entity entity) const {
   if (const PhysicsBody* body = m_Impl->FindBody(entity)) {
      return FromB3Vector(b3Body_GetLinearVelocity(body->id));
   }
   // Kinematic and suspended characters have no body.
   if (const auto found = m_Impl->suspendedCharacters.find(entity); found != m_Impl->suspendedCharacters.end()) {
      return rtm::vector_load3(&found->second.velocity);
   }
   const auto found = m_Impl->characters.find(entity);
   return found != m_Impl->characters.end() ? FromB3Vector(found->second.velocity) : rtm::vector_zero();
}


void
PhysicsWorld::SetLinearVelocity(const Entity entity, const rtm::vector4f velocity) {
   if (const PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      b3Body_SetLinearVelocity(body->id, ToB3Vector(velocity));
      b3Body_SetAwake(body->id, true);
   } else if (m_Impl->FindBody(entity) == nullptr && !m_Impl->characters.contains(entity)) {
      m_Impl->pendingVelocities[entity].linear = ToB3Vector(velocity);
   }
   // A dynamic character sent upwards leaves the ground, rather than its pogo pulling it back.
   if (DynamicCharacter* character = m_Impl->FindDynamicCharacter(entity); character != nullptr && rtm::vector_get_y(velocity) > 0.0f) {
      character->mover.Launch();
   }
}


void
PhysicsWorld::Teleport(Scene& scene, const Entity entity, const rtm::vector4f position) {
   if (!scene.IsValid(entity)) {
      return;
   }
   Transform world = scene.ComputeWorldTransform(entity);
   world.Translation = position;
   Transform& transform = scene.Get<Transform>(entity);
   transform = RelativeTransform(world, scene.ComputeParentWorldTransform(entity), transform);

   // Each kind of body is told where it now is, so that the next Update sees no move to sweep.
   if (const auto found = m_Impl->characters.find(entity); found != m_Impl->characters.end()) {
      found->second.mover.position = ToB3Pos(position);
      found->second.mover.springSpeed = 0.0f;
      found->second.mover.probe.reset();
      found->second.velocity = {0.0f, 0.0f, 0.0f};
   }
   if (DynamicCharacter* character = m_Impl->FindDynamicCharacter(entity)) {
      character->mover.Teleport(ToB3Pos(position));
      character->body.lastWorld = world;
      character->body.currentPose = b3Body_GetTransform(character->body.id);
      character->body.previousPose = character->body.currentPose;
      character->desiredVelocity = {0.0f, 0.0f, 0.0f};
   }
   if (CharacterController* controller = scene.TryGet<CharacterController>(entity)) {
      controller->VerticalSpeed = 0.0f;
      controller->GroundVelocity = {0.0f, 0.0f, 0.0f};
      if (DynamicCharacter* character = m_Impl->FindDynamicCharacter(entity)) {
         character->writtenVerticalSpeed = 0.0f;
      }
   }
   if (const auto found = m_Impl->bodies.find(entity); found != m_Impl->bodies.end()) {
      PhysicsBody& body = found->second;
      b3Body_SetTransform(body.id, ToB3Pos(position), ToB3Quat(rtm::quat_normalize(world.Rotation)));
      b3Body_SetLinearVelocity(body.id, {0.0f, 0.0f, 0.0f});
      b3Body_SetAngularVelocity(body.id, {0.0f, 0.0f, 0.0f});
      // Box3D moves a sleeping body without waking it, which would leave a body that had come to
      // rest hanging wherever it was put, a ball teleported into the air, say, until something
      // touched it.
      if (b3Body_GetType(body.id) == b3_dynamicBody) {
         b3Body_SetAwake(body.id, true);
      }
      body.lastTransform = transform;
      body.lastWorld = world;
      body.currentPose = b3Body_GetTransform(body.id);
      body.previousPose = body.currentPose;
   }
}


void
PhysicsWorld::ApplyImpulse(const Entity entity, const rtm::vector4f impulse) {
   if (const PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      b3Body_ApplyLinearImpulseToCenter(body->id, ToB3Vector(impulse), true);
   }
   if (DynamicCharacter* character = m_Impl->FindDynamicCharacter(entity); character != nullptr && rtm::vector_get_y(impulse) > 0.0f) {
      character->mover.Launch();
   }
}


void
PhysicsWorld::ApplyImpulse(const Entity entity, const rtm::vector4f impulse, const rtm::vector4f point) {
   if (const PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      b3Body_ApplyLinearImpulse(body->id, ToB3Vector(impulse), ToB3Pos(point), true);
   }
   if (DynamicCharacter* character = m_Impl->FindDynamicCharacter(entity); character != nullptr && rtm::vector_get_y(impulse) > 0.0f) {
      character->mover.Launch();
   }
}


void
PhysicsWorld::ApplyAngularImpulse(const Entity entity, const rtm::vector4f impulse) {
   if (m_Impl->FindDynamicCharacter(entity) != nullptr) {
      return;
   }
   if (const PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      b3Body_ApplyAngularImpulse(body->id, ToB3Vector(impulse), true);
   }
}


void
PhysicsWorld::ApplyForce(const Entity entity, const rtm::vector4f force) {
   if (PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      body->force = b3Add(body->force, ToB3Vector(force));
   }
}


void
PhysicsWorld::ApplyForce(const Entity entity, const rtm::vector4f force, const rtm::vector4f point) {
   PhysicsBody* body = m_Impl->FindDynamicBody(entity);
   if (body == nullptr) {
      return;
   }
   const b3Vec3 b3Force = ToB3Vector(force);
   body->force = b3Add(body->force, b3Force);
   // The torque about the centre of mass where it is now. The body moves a little over the
   // frame's steps, which the torque does not follow, as Box3D's own b3Body_ApplyForce does not
   // between its calls.
   if (m_Impl->FindDynamicCharacter(entity) == nullptr) {
      const b3Vec3 arm = b3SubPos(ToB3Pos(point), b3Body_GetWorldCenter(body->id));
      body->torque = b3Add(body->torque, b3Cross(arm, b3Force));
   }
}


void
PhysicsWorld::ApplyTorque(const Entity entity, const rtm::vector4f torque) {
   if (m_Impl->FindDynamicCharacter(entity) != nullptr) {
      return;
   }
   if (PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      body->torque = b3Add(body->torque, ToB3Vector(torque));
   }
}


void
PhysicsWorld::CreateRagdoll(const Entity entity, const RagdollDefinition& definition, const std::span<const RagdollBonePlacement> bones, const RagdollSettings& settings) {
   CheckRagdollDefinition(definition);
   if (bones.size() != definition.bones.size()) {
      throw std::invalid_argument(std::format("A ragdoll of {} bones was given {} bone placements", definition.bones.size(), bones.size()));
   }
   if (settings.scale <= 0.0f) {
      throw std::invalid_argument(std::format("A ragdoll's scale must be positive, not {}", settings.scale));
   }
   // A ragdoll may be created before the first Update, as gameplay may in its first frame.
   if (B3_IS_NULL(m_Impl->worldId)) {
      m_Impl->Create();
   }
   m_Impl->CreateRagdoll(entity, definition, bones, settings);
}


void
PhysicsWorld::DestroyRagdoll(const Entity entity) {
   if (Ragdoll* ragdoll = m_Impl->FindRagdoll(entity)) {
      m_Impl->DestroyRagdoll(*ragdoll);
      m_Impl->ragdolls.erase(entity);
   }
}


bool
PhysicsWorld::HasRagdoll(const Entity entity) const {
   return m_Impl->FindRagdoll(entity) != nullptr;
}


void
PhysicsWorld::SetRagdollKinematic(const Entity entity, const bool isKinematic) {
   Ragdoll* ragdoll = m_Impl->FindRagdoll(entity);
   if (ragdoll == nullptr) {
      return;
   }
   for (size_t i = 0; i < ragdoll->bones.size(); ++i) {
      Impl::SetBoneKinematic(*ragdoll, i, isKinematic);
   }
}


bool
PhysicsWorld::IsRagdollKinematic(const Entity entity) const {
   const Ragdoll* ragdoll = m_Impl->FindRagdoll(entity);
   return ragdoll != nullptr && std::ranges::all_of(ragdoll->bones, [](const PhysicsBody& bone) {
             return bone.type == BodyType::Kinematic;
          });
}


void
PhysicsWorld::SetRagdollBoneKinematic(const Entity entity, const uint32_t bone, const bool isKinematic) {
   Ragdoll* ragdoll = m_Impl->FindRagdoll(entity);
   if (ragdoll != nullptr && bone < ragdoll->bones.size()) {
      Impl::SetBoneKinematic(*ragdoll, bone, isKinematic);
   }
}


bool
PhysicsWorld::IsRagdollBoneKinematic(const Entity entity, const uint32_t bone) const {
   const PhysicsBody* body = m_Impl->FindRagdollBone(entity, bone);
   return body != nullptr && body->type == BodyType::Kinematic;
}


void
PhysicsWorld::SetRagdollTargets(const Entity entity, const std::span<const RagdollBonePose> targets) {
   Ragdoll* ragdoll = m_Impl->FindRagdoll(entity);
   if (ragdoll == nullptr || targets.size() != ragdoll->targets.size()) {
      return;
   }
   for (size_t i = 0; i < targets.size(); ++i) {
      ragdoll->targets[i] = {.p = ToB3Pos(targets[i].position), .q = ToB3Quat(rtm::quat_normalize(targets[i].rotation))};
   }
   ragdoll->hasNewTargets = true;
}


std::optional<RagdollBonePose>
PhysicsWorld::GetRagdollBonePose(const Entity entity, const uint32_t bone) const {
   const PhysicsBody* body = m_Impl->FindRagdollBone(entity, bone);
   if (body == nullptr) {
      return std::nullopt;
   }
   // As dynamic bodies are drawn (see WriteDynamicTransforms).
   const float alpha = m_Impl->accumulator / FixedDeltaTime;
   return RagdollBonePose{
      .position = rtm::vector_lerp(FromB3Pos(body->previousPose.p), FromB3Pos(body->currentPose.p), alpha),
      .rotation = rtm::quat_lerp(FromB3Quat(body->previousPose.q), FromB3Quat(body->currentPose.q), alpha),
   };
}


rtm::vector4f
PhysicsWorld::GetRagdollLinearVelocity(const Entity entity, const uint32_t bone) const {
   const PhysicsBody* body = m_Impl->FindRagdollBone(entity, bone);
   return body != nullptr ? FromB3Vector(b3Body_GetLinearVelocity(body->id)) : rtm::vector_zero();
}


rtm::vector4f
PhysicsWorld::GetRagdollAngularVelocity(const Entity entity, const uint32_t bone) const {
   const PhysicsBody* body = m_Impl->FindRagdollBone(entity, bone);
   return body != nullptr ? FromB3Vector(b3Body_GetAngularVelocity(body->id)) : rtm::vector_zero();
}


void
PhysicsWorld::SetRagdollVelocity(const Entity entity, const uint32_t bone, const rtm::vector4f linear, const rtm::vector4f angular) {
   if (const PhysicsBody* body = m_Impl->FindDynamicRagdollBone(entity, bone)) {
      b3Body_SetLinearVelocity(body->id, ToB3Vector(linear));
      b3Body_SetAngularVelocity(body->id, ToB3Vector(angular));
   }
}


void
PhysicsWorld::ApplyRagdollImpulse(const Entity entity, const uint32_t bone, const rtm::vector4f impulse) {
   if (const PhysicsBody* body = m_Impl->FindDynamicRagdollBone(entity, bone)) {
      b3Body_ApplyLinearImpulseToCenter(body->id, ToB3Vector(impulse), true);
   }
}


void
PhysicsWorld::ApplyRagdollImpulse(const Entity entity, const uint32_t bone, const rtm::vector4f impulse, const rtm::vector4f point) {
   if (const PhysicsBody* body = m_Impl->FindDynamicRagdollBone(entity, bone)) {
      b3Body_ApplyLinearImpulse(body->id, ToB3Vector(impulse), ToB3Pos(point), true);
   }
}


void
PhysicsWorld::ApplyRagdollAngularImpulse(const Entity entity, const uint32_t bone, const rtm::vector4f impulse) {
   if (const PhysicsBody* body = m_Impl->FindDynamicRagdollBone(entity, bone)) {
      b3Body_ApplyAngularImpulse(body->id, ToB3Vector(impulse), true);
   }
}


std::optional<RagdollJointAngles>
PhysicsWorld::GetRagdollJointAngles(const Entity entity, const uint32_t bone) const {
   const RagdollJointRecord* joint = m_Impl->FindRagdollJoint(entity, bone);
   if (joint == nullptr) {
      return std::nullopt;
   }
   switch (joint->type) {
      case RagdollJointType::Ball:
         return RagdollJointAngles{.coneAngle = b3SphericalJoint_GetConeAngle(joint->id), .twistAngle = b3SphericalJoint_GetTwistAngle(joint->id)};
      case RagdollJointType::Hinge:
         return RagdollJointAngles{.hingeAngle = b3RevoluteJoint_GetAngle(joint->id)};
   }
   return std::nullopt;
}


void
PhysicsWorld::SetRagdollJointTarget(const Entity entity, const uint32_t bone, const rtm::quatf rotation) {
   RagdollJointRecord* joint = m_Impl->FindRagdollJoint(entity, bone);
   const b3Quat target = ToB3Quat(rtm::quat_normalize(rotation));
   if (joint == nullptr || AreEqual(joint->target, target)) {
      return;
   }
   joint->target = target;
   switch (joint->type) {
      case RagdollJointType::Ball:
         b3SphericalJoint_SetTargetRotation(joint->id, joint->ToB3Target(target));
         break;
      case RagdollJointType::Hinge:
         b3RevoluteJoint_SetTargetAngle(joint->id, b3GetTwistAngle(joint->ToB3Target(target)));
         break;
   }
   b3Joint_WakeBodies(joint->id);
}


void
PhysicsWorld::SetRagdollJointSpring(const Entity entity, const uint32_t bone, float hertz, float dampingRatio) {
   RagdollJointRecord* joint = m_Impl->FindRagdollJoint(entity, bone);
   hertz = std::max(hertz, 0.0f);
   dampingRatio = std::max(dampingRatio, 0.0f);
   if (joint == nullptr || (joint->hertz == hertz && joint->dampingRatio == dampingRatio)) {
      return;
   }
   joint->hertz = hertz;
   joint->dampingRatio = dampingRatio;
   switch (joint->type) {
      case RagdollJointType::Ball:
         b3SphericalJoint_EnableSpring(joint->id, hertz > 0.0f);
         b3SphericalJoint_SetSpringHertz(joint->id, hertz);
         b3SphericalJoint_SetSpringDampingRatio(joint->id, dampingRatio);
         break;
      case RagdollJointType::Hinge:
         b3RevoluteJoint_EnableSpring(joint->id, hertz > 0.0f);
         b3RevoluteJoint_SetSpringHertz(joint->id, hertz);
         b3RevoluteJoint_SetSpringDampingRatio(joint->id, dampingRatio);
         break;
   }
   b3Joint_WakeBodies(joint->id);
}


void
PhysicsWorld::SetRagdollJointFriction(const Entity entity, const uint32_t bone, float torque) {
   RagdollJointRecord* joint = m_Impl->FindRagdollJoint(entity, bone);
   torque = std::max(torque, 0.0f);
   if (joint == nullptr || joint->friction == torque) {
      return;
   }
   joint->friction = torque;
   switch (joint->type) {
      case RagdollJointType::Ball:
         b3SphericalJoint_SetMaxMotorTorque(joint->id, torque);
         break;
      case RagdollJointType::Hinge:
         b3RevoluteJoint_SetMaxMotorTorque(joint->id, torque);
         break;
   }
}

}
