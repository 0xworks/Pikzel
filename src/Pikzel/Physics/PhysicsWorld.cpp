#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Physics/Box3DConversions.h"
#include "Pikzel/Physics/KinematicCharacterMover.h"
#include "Pikzel/Physics/DynamicCharacterMover.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <box3d/box3d.h>
#include <box3d/collision.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <utility>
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
};


bool AreEqual(const rtm::vector4f a, const rtm::vector4f b) {
   return rtm::vector_all_equal3(a, b);
}


bool AreEqual(const Collider& a, const Collider& b) {
   return a.Shape == b.Shape && AreEqual(a.Center, b.Center) && AreEqual(a.HalfExtents, b.HalfExtents) && a.Radius == b.Radius && a.Height == b.Height && a.TubeRadius == b.TubeRadius && a.Density == b.Density && a.Friction == b.Friction && a.Restitution == b.Restitution;
}


bool AreEqual(const RigidBody& a, const RigidBody& b) {
   return a.Type == b.Type && a.LinearDamping == b.LinearDamping && a.AngularDamping == b.AngularDamping && a.GravityScale == b.GravityScale && a.CanSleep == b.CanSleep;
}


bool AreEqual(const BodySettings& a, const BodySettings& b) {
   if (!AreEqual(a.collider, b.collider) || !AreEqual(a.scale, b.scale) || a.body.has_value() != b.body.has_value()) {
      return false;
   }
   return !a.body || AreEqual(*a.body, *b.body);
}


// Whether two Transforms place an entity the same. Scale is left out: a change of scale changes
// the body's shape, which BodySettings catches.
bool IsSamePlacement(const Transform& a, const Transform& b) {
   return AreEqual(a.Translation, b.Translation) && rtm::vector_all_equal(rtm::quat_to_vector(a.Rotation), rtm::quat_to_vector(b.Rotation));
}


BodyType GetBodyType(const BodySettings& settings) {
   // A Collider without a RigidBody is scenery.
   return settings.body ? settings.body->Type : BodyType::Static;
}


b3BodyType ToB3BodyType(const BodyType type) {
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


float GetLargestAxis(const rtm::vector4f scale) {
   return std::max({std::abs(rtm::vector_get_x(scale)), std::abs(rtm::vector_get_y(scale)), std::abs(rtm::vector_get_z(scale))});
}


// Adds a convex hull of points to body. Box3D works out the hull's faces and edges itself
// (b3CreateHull, a quickhull), and the shape keeps its own copy, so the hull is freed once the
// shape has been made.
void CreateHullShape(const b3BodyId body, const b3ShapeDef& shapeDef, const std::vector<b3Vec3>& points) {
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
std::vector<b3Vec3> MakeRoundHullPoints(const float bottomRadius, const float topRadius, const float height, const rtm::vector4f scale, const rtm::vector4f center) {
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


// Adds the collider's shape to body, sized by the entity's world scale (see Collider).
void CreateShape(const b3BodyId body, const Collider& collider, const rtm::vector4f scale, void* userData) {
   b3ShapeDef shapeDef = b3DefaultShapeDef();
   shapeDef.userData = userData;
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
};


bool IsKinematic(const CharacterController& controller) {
   return controller.Movement == CharacterMovement::Kinematic;
}


// Whether a dynamic character's body must be rebuilt for a change of settings: its capsule, mass
// or gravity. The others are read by the mover at every step.
bool IsSameBuild(const CharacterController& a, const CharacterController& b) {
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
   // The settings the body was built with.
   CharacterController built;
   // The horizontal velocity gameplay asked for this frame, from how far it moved the Transform.
   b3Vec3 desiredVelocity = {0.0f, 0.0f, 0.0f};
   // The VerticalSpeed physics last wrote to the controller. When the controller's differs,
   // gameplay has set it (to jump), and the body is given it.
   float writtenVerticalSpeed = 0.0f;
};


CharacterGroundProbe ToCharacterGroundProbe(const GroundProbe& probe) {
   const rtm::vector4f origin = FromB3Pos(probe.origin);
   const auto below = [&](const float distance) {
      return rtm::vector_sub(origin, rtm::vector_set(0.0f, distance, 0.0f));
   };
   return CharacterGroundProbe{
      .origin = origin,
      .end = below(probe.reach),
      .rest = below(probe.restLength),
      .hit = probe.isHit ? std::optional(below(probe.fraction * probe.reach)) : std::nullopt,
      .isWalkable = probe.isWalkable,
   };
}

}


struct PhysicsWorld::Impl {
   b3WorldId worldId = b3_nullWorldId;
   std::unordered_map<Entity, PhysicsBody> bodies;
   std::unordered_map<Entity, KinematicCharacterMoverState> characters;
   // Node based, as bodies is: each shape's user data points at its character's PhysicsBody.
   std::unordered_map<Entity, DynamicCharacter> dynamicCharacters;
   // Simulated time not yet stepped, in seconds: less than one step.
   float accumulator = 0.0f;

   Impl() = default;
   Impl(const Impl&) = delete;
   Impl& operator=(const Impl&) = delete;

   ~Impl() {
      Destroy();
   }

   void Create() {
      b3WorldDef worldDef = b3DefaultWorldDef();
      worldDef.gravity = {0.0f, -Gravity, 0.0f};
      worldId = b3CreateWorld(&worldDef);
   }

   void Destroy() {
      // Destroying the world destroys its bodies and shapes with it.
      if (B3_IS_NON_NULL(worldId)) {
         b3DestroyWorld(worldId);
      }
      worldId = b3_nullWorldId;
      bodies.clear();
      characters.clear();
      dynamicCharacters.clear();
      accumulator = 0.0f;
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
      CreateShape(body.id, body.settings.collider, body.settings.scale, &body);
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
         b3DestroyBody(body.id);
         return true;
      });

      scene.Each<const Collider, const Transform>([&](const Entity entity, const Collider& collider, const Transform& transform) {
         const Transform world = scene.ComputeWorldTransform(entity);
         const RigidBody* rigidBody = scene.TryGet<RigidBody>(entity);
         BodySettings settings{.scale = world.Scale, .collider = collider, .body = rigidBody ? std::optional(*rigidBody) : std::nullopt};

         auto [found, isNew] = bodies.try_emplace(entity);
         PhysicsBody& body = found->second;
         if (!isNew && !AreEqual(body.settings, settings)) {
            b3DestroyBody(body.id);
            isNew = true;
         }
         if (isNew) {
            body.entity = entity;
            body.settings = std::move(settings);
            body.type = GetBodyType(body.settings);
            body.lastTransform = transform;
            body.lastWorld = world;
            CreateBody(body, world);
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
   }

   // Builds, rebuilds and removes dynamic characters' bodies to match the scene, and takes from
   // each character's Transform and controller what gameplay asked of it this frame: the move,
   // as a velocity to aim for, and a jump. While paused (deltaTime zero), a character whose
   // Transform has been moved is teleported there.
   void SyncDynamicCharacters(Scene& scene, const float deltaTime) {
      std::erase_if(dynamicCharacters, [&](auto& entry) {
         const CharacterController* controller = scene.IsValid(entry.first) ? scene.TryGet<CharacterController>(entry.first) : nullptr;
         if (controller != nullptr && !IsKinematic(*controller)) {
            return false;
         }
         entry.second.mover.Destroy();
         return true;
      });

      scene.Each<CharacterController, const Transform>([&](const Entity entity, CharacterController& controller, const Transform&) {
         if (IsKinematic(controller)) {
            return;
         }
         const Transform world = scene.ComputeWorldTransform(entity);
         auto [found, isNew] = dynamicCharacters.try_emplace(entity);
         DynamicCharacter& character = found->second;
         if (!isNew && !IsSameBuild(character.built, controller)) {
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
            character.mover.Create(worldId, controller, ToB3Pos(world.Translation), &character.body);
            character.body.id = character.mover.GetBodyId();
            character.writtenVerticalSpeed = controller.VerticalSpeed;
            placeAt(world);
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

   // Moves every kinematic character by how far its Transform moved since the last frame, or,
   // while paused (deltaTime zero), teleports it there.
   void MoveCharacters(Scene& scene, const float deltaTime) {
      std::erase_if(characters, [&](const auto& entry) {
         const CharacterController* controller = scene.IsValid(entry.first) ? scene.TryGet<CharacterController>(entry.first) : nullptr;
         return controller == nullptr || !IsKinematic(*controller);
      });

      scene.Each<CharacterController, Transform>([&](const Entity entity, CharacterController& controller, Transform& transform) {
         if (!IsKinematic(controller)) {
            return;
         }
         const Transform world = scene.ComputeWorldTransform(entity);
         auto [found, isNew] = characters.try_emplace(entity);
         KinematicCharacterMoverState& state = found->second;
         if (isNew || deltaTime <= 0.0f) {
            // A character placed somewhere new has not looked for ground there yet. One that has
            // not moved (the world is paused) keeps its last probe, to be inspected.
            const b3Pos position = ToB3Pos(world.Translation);
            if (isNew || b3LengthSquared(b3SubPos(position, state.position)) > 0.0f) {
               state.probe.reset();
            }
            state.position = position;
            return;
         }

         // Whatever moved the Transform this frame (root motion, gameplay) says where the
         // character would like to go: the move is from where physics last put it to there.
         const b3Pos start = state.position;
         const b3Vec3 move = b3SubPos(ToB3Pos(world.Translation), start);
         MoveKinematicCharacter(worldId, controller, state, move, -Gravity, deltaTime);
         const b3Vec3 velocity = b3MulSV(1.0f / deltaTime, b3SubPos(state.position, start));
         const b3Vec3 groundVelocity = b3Sub(velocity, state.groundVelocity);
         controller.GroundVelocity = {groundVelocity.x, groundVelocity.y, groundVelocity.z};

         // Where the capsule ended up becomes the character's place, relative to its parent.
         Transform placed = world;
         placed.Translation = FromB3Pos(state.position);
         transform = RelativeTransform(placed, scene.ComputeParentWorldTransform(entity), transform);
      });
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

      for (int i = 0; i < stepCount; ++i) {
         for (PhysicsBody& body : bodies | std::views::values) {
            body.previousPose = body.currentPose;
         }
         // Dynamic characters steer their joints before every step, as Box3D's sample does: the
         // ground under them, and so the pogo and the friction, changes from step to step.
         for (DynamicCharacter& character : dynamicCharacters | std::views::values) {
            character.body.previousPose = character.body.currentPose;
            character.mover.Step(scene.Get<CharacterController>(character.body.entity), character.desiredVelocity, FixedDeltaTime);
         }
         b3World_Step(worldId, FixedDeltaTime, SubStepCount);
         for (PhysicsBody& body : bodies | std::views::values) {
            if (body.type == BodyType::Dynamic) {
               body.currentPose = b3Body_GetTransform(body.id);
            }
         }
         for (DynamicCharacter& character : dynamicCharacters | std::views::values) {
            character.body.currentPose = b3Body_GetTransform(character.body.id);
         }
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
};


namespace {

// Finds the closest hit of a ray or shape cast, passing over the ignored entity's colliders.
struct ClosestHit {
   Entity ignored;
   std::optional<PhysicsHit> hit;
   float fraction = 1.0f;
};


Entity GetEntity(const b3ShapeId shape) {
   return static_cast<const PhysicsBody*>(b3Shape_GetUserData(shape))->entity;
}


float FindClosest(const b3ShapeId shape, const b3Pos point, const b3Vec3 normal, const float fraction, uint64_t, int, int, void* context) {
   ClosestHit& closest = *static_cast<ClosestHit*>(context);
   const Entity entity = GetEntity(shape);
   if (entity == closest.ignored) {
      // Ignore this shape, and carry on.
      return -1.0f;
   }
   if (fraction < closest.fraction) {
      closest.fraction = fraction;
      closest.hit = PhysicsHit{.point = FromB3Pos(point), .normal = FromB3Vector(normal), .entity = entity};
   }
   // Clip the cast here: only closer hits are wanted from now on.
   return fraction;
}

}


PhysicsWorld::PhysicsWorld()
: m_Impl(std::make_unique<Impl>()) {}


PhysicsWorld::~PhysicsWorld() = default;


void PhysicsWorld::Update(Scene& scene, const float deltaTime) {
   if (B3_IS_NULL(m_Impl->worldId)) {
      m_Impl->Create();
   }
   const bool isAdvancing = deltaTime > 0.0f;
   m_Impl->SyncBodies(scene, isAdvancing);
   m_Impl->SyncDynamicCharacters(scene, deltaTime);
   // Kinematic characters move first, so the impulses they give the bodies they walk into are
   // simulated in this frame's steps.
   m_Impl->MoveCharacters(scene, deltaTime);
   if (isAdvancing) {
      m_Impl->Step(scene, deltaTime);
      m_Impl->WriteDynamicTransforms(scene);
      m_Impl->WriteDynamicCharacters(scene);
   }
}


void PhysicsWorld::Clear() {
   m_Impl->Destroy();
}


std::optional<PhysicsHit> PhysicsWorld::CastRay(const rtm::vector4f origin, const rtm::vector4f direction, const float maxDistance, const Entity ignored) const {
   if (B3_IS_NULL(m_Impl->worldId) || maxDistance <= 0.0f) {
      return std::nullopt;
   }
   ClosestHit closest{.ignored = ignored};
   b3World_CastRay(m_Impl->worldId, ToB3Pos(origin), ToB3Vector(rtm::vector_mul(direction, maxDistance)), b3DefaultQueryFilter(), FindClosest, &closest);
   if (closest.hit) {
      closest.hit->distance = closest.fraction * maxDistance;
   }
   return closest.hit;
}


std::optional<PhysicsHit> PhysicsWorld::CastSphere(const rtm::vector4f origin, const float radius, const rtm::vector4f direction, const float maxDistance, const Entity ignored) const {
   if (B3_IS_NULL(m_Impl->worldId) || maxDistance <= 0.0f) {
      return std::nullopt;
   }
   // A shape to cast is a "proxy": a few points, rounded by a radius. A sphere is one point with
   // the sphere's radius, relative to the origin passed alongside it.
   const b3Vec3 centre{0.0f, 0.0f, 0.0f};
   const b3ShapeProxy proxy{.points = &centre, .count = 1, .radius = radius};
   ClosestHit closest{.ignored = ignored};
   b3World_CastShape(m_Impl->worldId, ToB3Pos(origin), &proxy, ToB3Vector(rtm::vector_mul(direction, maxDistance)), b3DefaultQueryFilter(), FindClosest, &closest);
   if (closest.hit) {
      closest.hit->distance = closest.fraction * maxDistance;
   }
   return closest.hit;
}


std::vector<Entity> PhysicsWorld::OverlapSphere(const rtm::vector4f center, const float radius) const {
   std::vector<Entity> entities;
   if (B3_IS_NULL(m_Impl->worldId)) {
      return entities;
   }
   const b3Vec3 point{0.0f, 0.0f, 0.0f};
   const b3ShapeProxy proxy{.points = &point, .count = 1, .radius = radius};
   b3World_OverlapShape(
      m_Impl->worldId, ToB3Pos(center), &proxy, b3DefaultQueryFilter(), [](const b3ShapeId shape, void* context) {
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
   return entities;
}


std::optional<CharacterGroundProbe> PhysicsWorld::InspectGroundProbe(const Entity entity) const {
   if (const auto found = m_Impl->dynamicCharacters.find(entity); found != m_Impl->dynamicCharacters.end()) {
      const std::optional<GroundProbe>& probe = found->second.mover.GetProbe();
      return probe ? std::optional(ToCharacterGroundProbe(*probe)) : std::nullopt;
   }
   const auto found = m_Impl->characters.find(entity);
   if (found == m_Impl->characters.end() || !found->second.probe) {
      return std::nullopt;
   }
   return ToCharacterGroundProbe(*found->second.probe);
}


bool PhysicsWorld::HasBody(const Entity entity) const {
   return m_Impl->FindBody(entity) != nullptr;
}


rtm::vector4f PhysicsWorld::GetLinearVelocity(const Entity entity) const {
   const PhysicsBody* body = m_Impl->FindBody(entity);
   return body != nullptr ? FromB3Vector(b3Body_GetLinearVelocity(body->id)) : rtm::vector_zero();
}


void PhysicsWorld::SetLinearVelocity(const Entity entity, const rtm::vector4f velocity) {
   if (const PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      b3Body_SetLinearVelocity(body->id, ToB3Vector(velocity));
      b3Body_SetAwake(body->id, true);
   }
   // A dynamic character sent upwards leaves the ground, rather than its pogo pulling it back.
   if (DynamicCharacter* character = m_Impl->FindDynamicCharacter(entity); character != nullptr && rtm::vector_get_y(velocity) > 0.0f) {
      character->mover.Launch();
   }
}


void PhysicsWorld::ApplyImpulse(const Entity entity, const rtm::vector4f impulse) {
   if (const PhysicsBody* body = m_Impl->FindDynamicBody(entity)) {
      b3Body_ApplyLinearImpulseToCenter(body->id, ToB3Vector(impulse), true);
   }
   if (DynamicCharacter* character = m_Impl->FindDynamicCharacter(entity); character != nullptr && rtm::vector_get_y(impulse) > 0.0f) {
      character->mover.Launch();
   }
}

}
