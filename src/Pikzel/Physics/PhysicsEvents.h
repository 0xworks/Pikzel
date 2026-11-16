#pragma once

#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/types.h>

#include <vector>

// What happened in the physics world during one frame, for gameplay to react to: things entering
// and leaving trigger volumes, bodies starting and stopping touching, hard impacts, and joints
// breaking.
//
// PhysicsWorld::GetEvents returns the events of its last Update, in the order they happened.
// They are kept until the next Update, so gameplay sees each frame's events in LateUpdate of that
// frame (see Scene/GameplaySystem.h), and again in Update of the next, before physics runs. A
// system reacts to them in one of the two, and sees each event once.
//
// Events name entities, not Box3D shapes, and the entity may be gone by the time gameplay looks:
// an End is often reported because one of the two was destroyed, and one system may destroy an
// entity that a later event in the same list names. Entity handles are versioned, so a handle to
// a destroyed entity never comes to mean another: check Scene::IsValid before using either.
//
// The events are plain data with no physics types, so that the scripting layer can hand them to
// managed code as they are.
namespace Pikzel {

enum class TouchPhase {
   Begin,
   End,
};

// Something started or stopped overlapping a sensor (a Collider with IsSensor).
//
// Sensors notice colliders on layers their own layer collides with (see Physics/CollisionLayers.h),
// that are dynamic or kinematic bodies or characters: static scenery does not move, so it cannot
// enter or leave one. They never notice other sensors.
struct SensorEvent {
   Entity sensor;
   Entity visitor;
   TouchPhase phase = TouchPhase::Begin;
};

// Two colliders started or stopped touching. At least one of them is a dynamic or kinematic body,
// or a character; static scenery resting against static scenery reports nothing.
struct ContactEvent {
   Entity entityA;
   Entity entityB;
   TouchPhase phase = TouchPhase::Begin;
};

// Two colliders hit each other faster than PhysicsWorld::HitSpeedThreshold: for impact sounds,
// damage and sparks, which a gentle contact should not set off.
struct HitEvent {
   // Where they hit, in world space, between the two surfaces.
   rtm::vector4f point;
   // Unit length, pointing from entityA towards entityB.
   rtm::vector4f normal;
   Entity entityA;
   Entity entityB;
   // How fast they were moving towards each other along the normal, in metres per second.
   float approachSpeed = 0.0f;
};

// A joint broke: holding its bodies together took more than its BreakForce or BreakTorque (see
// "Joints" in PhysicsComponents.h). The joint is gone from the simulation and its component's
// IsBroken is set, so the bodies come apart from this step on. Reported once, in the step it
// broke.
struct JointBreakEvent {
   // The entity the joint component is on.
   Entity entity;
   // The body it was tied to; null for the world.
   Entity connectedBody;
   JointType type = JointType::Hinge;
};

struct PhysicsEvents {
   std::vector<SensorEvent> sensors;
   std::vector<ContactEvent> contacts;
   std::vector<HitEvent> hits;
   std::vector<JointBreakEvent> jointBreaks;

   void Clear() {
      sensors.clear();
      contacts.clear();
      hits.clear();
      jointBreaks.clear();
   }
};

}
