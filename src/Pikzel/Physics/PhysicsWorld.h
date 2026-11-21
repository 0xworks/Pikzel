#pragma once

#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsEvents.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/types.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace Pikzel {

class JobPool;
class Scene;

// What a query hit: the entity whose collider it hit, where, and how far along the query that
// was.
struct PhysicsHit {
   // The point on the collider's surface, in world space. For a sphere cast, the point where the
   // sphere first touches the collider, not the sphere's centre.
   rtm::vector4f point;
   // The surface's outward normal there, unit length.
   rtm::vector4f normal;
   Entity entity;
   // How far the ray or sphere travelled before it hit, in metres.
   float distance = 0.0f;
};

// The ray a CharacterController's ground spring cast down in its last move (see
// Physics/KinematicCharacterMover.h), for tools to draw. All points are in world space, on a vertical line
// below origin. The spring pushes or pulls the capsule to bring hit to rest.
struct CharacterGroundProbe {
   // Where the ray starts: the centre of the capsule's lower hemisphere.
   rtm::vector4f origin;
   // The furthest the ray reaches.
   rtm::vector4f end;
   // Where the ground would be with the spring at its rest length: under the character's feet.
   rtm::vector4f rest;
   // The surface's outward normal where the ray hit, unit length; straight up if it hit nothing.
   rtm::vector4f normal = rtm::vector_set(0.0f, 1.0f, 0.0f, 0.0f);
   // Where the ray hit, if it hit anything within reach.
   std::optional<rtm::vector4f> hit;
   // Whether what it hit is gentle enough to stand on. A walkable hit grounds the character unless
   // it is moving upwards (jumping).
   bool isWalkable = false;
};

// A joint's two frames in world space, as the simulation has them, for tools to draw (see
// PhysicsWorld::InspectJoint). Each is a JointFrame: Z along the joint's axis, X across it.
struct JointPose {
   // The frame on the connected body, or fixed in the world: where the joint's angles and
   // translations are measured from, and so where its limits are.
   JointFrame connected;
   // The frame on the entity, which turns or slides relative to the other.
   JointFrame entity;
};

// The physics simulation of a running scene: Box3D bodies built from the scene's physics
// components (see PhysicsComponents.h), stepped at a fixed rate, with the results written back to
// the entities' Transforms. World runs it once a frame, after root motion (see World.h).
//
// Runtime state
// -------------
// The simulation is runtime state, like the camera stack: it is not saved with the scene, and
// it is thrown away when play stops (Clear). The scene's components are the source of truth.
// Bodies are built from them on the first Update, and kept in step with them afterwards:
//
//  - An entity that gains a Collider or CharacterController (or is created with one) gets a
//    body; one that loses it, or is destroyed, loses its body.
//  - A body whose components or world scale change is rebuilt, so that editing a collider while
//    the game runs shows at once.
//  - An entity whose Transform is set by something other than the simulation (gameplay, the
//    editor's gizmo, undo) is moved there. Static and dynamic bodies are teleported; kinematic
//    bodies and characters sweep there, pushing or colliding with whatever is in the way. While
//    the world is paused (Update with a deltaTime of zero), everything is teleported, so that an
//    entity can be dragged through a wall in the editor.
//
// Bodies are placed by their entity's world transform, so a body may be the child of another
// entity. The simulation's results are written back relative to the parent. A dynamic body under
// a parent that moves is still simulated in world space: the parent's movement does not carry
// it along.
//
// The fixed time step
// -------------------
// The simulation always advances by FixedDeltaTime, however long the frame was. A physics solver
// behaves differently with different step lengths (springs are stiffer or softer, stacks settle
// differently, fast objects tunnel through thin ones when steps are long), so a variable step
// would make a game behave differently on a fast computer than a slow one. Each Update adds the
// frame's time to an accumulator and takes as many whole steps as fit, carrying the remainder
// over to the next frame. See Glenn Fiedler's "Fix Your Timestep!" for the classic explanation.
//
// A frame rarely ends exactly on a step, so where the simulation is and where the frame is
// differ by up to one step. Drawing bodies at the last step's positions would show them moving
// in uneven jumps (two steps one frame, none the next). Instead, dynamic bodies are drawn
// interpolated between the last two steps, by how far the accumulator is into the next one. That
// draws them up to one step (16 ms) behind the simulation, which is not noticeable, and moves
// them smoothly at any frame rate.
//
// Kinematic characters (CharacterController with CharacterMovement::Kinematic) are not stepped
// at the fixed rate: they move once per frame, by however far gameplay and root motion moved them
// that frame. Their movement then matches the frame it was asked for in, and the animation
// driving it, exactly. Moving one is a series of queries against the world (see
// KinematicCharacterMover.h), not a simulation, so the length of the step does not change how it behaves.
// Dynamic characters are bodies, and are stepped and drawn like dynamic bodies (see
// DynamicCharacterMover.h); the frame's move sets the velocity they aim for in its steps.
//
// Collision layers
// ----------------
// Every collider and character is on a collision layer, and the project's layers say which
// layers collide (see CollisionLayers.h). The world turns them into Box3D's filter bits (see
// CollisionFilters.h). Both character movers move by the same rules: a character walks through
// whatever its layer does not collide with, and finds no ground on it. Queries take a mask of the
// layers they may hit. The world starts with CollisionLayers::MakeDefault; a program that runs a
// project's scenes gives it the project's (SetCollisionLayers).
//
// Events
// ------
// Each Update collects what happened in it (see PhysicsEvents.h): sensors entered and left,
// contacts begun and ended, hits, and joints broken (see "Joints" below). Box3D buffers its events in the world and keeps them only
// until its next step, so the world reads them after every fixed step, turns their shapes into
// entities, and appends them to the frame's list: a frame that takes two steps reports both
// steps' events, in order, and one that takes none reports none from the simulation.
//
// Box3D reports an end when a shape is destroyed, after the next step, by which time the shape is
// gone and its user data cannot be read. So the world keeps its own map from shape ids to
// entities, and keeps a destroyed shape in it until that step's events have been read. An entity
// destroyed in gameplay therefore ends its contacts and sensor overlaps a frame or so later, with
// events naming the entity's stale handle.
//
// A body rebuilt because its settings changed (see "Runtime state") is a new shape: it ends
// what the old one touched and begins again, in that order, in the same frame.
//
// Kinematic characters are not bodies, so Box3D reports nothing about them. Once a frame, after
// a character moves, the world works out what it is touching (the surfaces its move collided
// with) and which sensors it is inside (an overlap query for sensors only), and reports the
// difference from the last frame as begins and ends. These events come before the frame's
// simulation events.
//
// Joints
// ------
// Joints (see "Joints" in PhysicsComponents.h) are kept in step with their components as bodies
// are, after them:
//
//  - A joint is built once its entity and its connected entity both have bodies. Until then it
//    waits, and is built in the first Update in which they do. A joint between two static bodies,
//    or connecting an entity to itself, is never built, and says why in the log, once.
//  - When it is built, the joint's frame on its entity is taken from the component, and the same
//    place in the world is found on the connected body; both are kept. Box3D destroys a body's
//    joints with it, so a joint whose body is rebuilt (its collider edited) is built again from
//    the kept frames: it holds the bodies as they were tied, not as they have drifted to.
//  - A change to the frame (an anchor, an axis, the connected body, CollideConnected, either
//    entity's scale) builds the joint anew, with frames worked out from where the bodies are now.
//  - A change to anything else, its limits, springs, motors and break thresholds, is made to the
//    joint in place, and wakes its bodies, so a sleeping door answers its motor being switched on.
//  - A joint whose component is removed, or whose entity or connected entity is destroyed, is
//    destroyed.
//
// After each fixed step, Box3D reports the joints whose force or torque reached their break
// thresholds. Each is destroyed, its component's IsBroken is set, and a JointBreakEvent is
// reported. A joint stays broken, and is not rebuilt, until IsBroken is cleared.
//
// Joints to the world are joined to a static body with no shapes, at the world's origin, which
// the world makes for the purpose: Box3D joints always join two bodies.
//
// Threading
// ---------
// Update, and every other function, must be called from one thread at a time. Within Update, Box3D
// spreads each step across the job pool the world is given (see Core/JobPool.h), through the task
// callbacks of its world definition (b3WorldDef's enqueueTask and finishTask): each task Box3D
// enqueues becomes a job in a JobGroup of its own, and Box3D's wait for a task is the group's Wait,
// which runs queued jobs while it waits, as Box3D requires (see "Physics" in docs/Physics.md).
//
// The thread calling Update must not be running a job itself. Box3D's solver tasks spin, waiting
// for the thread that called b3World_Step to move the solver on, which is safe only if that
// thread never picks one of them up while waiting; a thread waiting inside a job might (see
// "Rules for jobs" in Core/JobGroup.h). Box3D is deterministic whatever the number of threads, so
// the simulation is the same on a pool of any size, given the same scene.
//
// Why a pointer to an implementation? The Box3D world, and the records that tie its bodies to
// entities, are held in a struct defined in PhysicsWorld.cpp. World.h includes this header, and
// most of the engine includes World.h, so keeping Box3D's headers out of this one keeps them out
// of everything, as the rest of the engine should not depend on the physics library.
class PhysicsWorld {
public:
   // The length of one step of the simulation, in seconds: 60 steps a second.
   static constexpr float FixedDeltaTime = 1.0f / 60.0f;
   // Box3D's solver splits each step into this many sub-steps, which makes stacks and joints
   // stiffer at less cost than taking more steps. Four is Box3D's recommendation.
   static constexpr int SubStepCount = 4;
   // The world's gravity, in metres per second per second, down the engine's -Y.
   static constexpr float Gravity = 9.81f;
   // The slowest approach, in metres per second, that is reported as a HitEvent (see
   // PhysicsEvents.h). Slower contacts, such as a body settling, report only that they began.
   static constexpr float HitSpeedThreshold = 1.0f;

   // Box3D's steps run on jobs, which must outlive the world. With a pool of no workers, Box3D
   // steps on the calling thread alone.
   explicit PhysicsWorld(JobPool& jobs);
   ~PhysicsWorld();

   PhysicsWorld(const PhysicsWorld&) = delete;
   PhysicsWorld& operator=(const PhysicsWorld&) = delete;
   PhysicsWorld(PhysicsWorld&&) = delete;
   PhysicsWorld& operator=(PhysicsWorld&&) = delete;

   // Brings the bodies into step with the scene's components and Transforms (see "Runtime
   // state" above), moves the characters, advances the simulation by deltaTime, and writes where
   // the dynamic bodies and characters are to their Transforms. A deltaTime of zero, as while
   // paused, does everything but move and advance.
   void Update(Scene& scene, float deltaTime);

   // Throws the simulation away: every body, the time accumulated towards the next step, and the
   // last frame's events. The next Update builds it again from the scene. The collision layers
   // are settings, and are kept.
   void Clear();

   // Replaces the collision layers (see "Collision layers" above). Bodies whose filters change are
   // rebuilt by the next Update.
   void SetCollisionLayers(CollisionLayers layers);
   const CollisionLayers& GetCollisionLayers() const;

   // What happened in the last Update (see "Events" above). Valid until the next Update or Clear.
   const PhysicsEvents& GetEvents() const;

   // Casts a ray from origin, along direction (unit length) for up to maxDistance metres, and
   // returns the first collider it hits, if any. A ray starting inside a collider does not hit
   // it. Colliders of ignored, such as the entity casting the ray, are passed through, as are
   // colliders on layers not in layerMask (see CollisionLayers.h) and sensors.
   //
   // Queries see the simulation as of its last step, which is where bodies are, not where they
   // are drawn (see "The fixed time step"). Before the first Update, there is nothing to hit.
   std::optional<PhysicsHit> CastRay(rtm::vector4f origin, rtm::vector4f direction, float maxDistance, Entity ignored = {}, uint32_t layerMask = AllCollisionLayers) const;

   // Sweeps a sphere of the given radius from origin, along direction (unit length) for up to
   // maxDistance metres, and returns the first collider it touches: a ray with thickness, as for
   // a projectile with size, or checking that a character fits through a gap.
   std::optional<PhysicsHit> CastSphere(rtm::vector4f origin, float radius, rtm::vector4f direction, float maxDistance, Entity ignored = {}, uint32_t layerMask = AllCollisionLayers) const;

   // Every entity with a collider on a layer in layerMask that overlaps the sphere, each once, in
   // no particular order. Sensors are not included: what is inside a sensor is told by its events.
   std::vector<Entity> OverlapSphere(rtm::vector4f center, float radius, uint32_t layerMask = AllCollisionLayers) const;

   // As above, into entities, which is cleared first. A caller that keeps the vector from call to
   // call, as the scripting layer does, allocates nothing once it has grown to fit.
   void OverlapSphere(rtm::vector4f center, float radius, std::vector<Entity>& entities, uint32_t layerMask = AllCollisionLayers) const;

   // The entities inside sensor (an entity whose Collider is a sensor) as of the last physics
   // step, each once, into visitors, which is cleared first: those it has told of entering and
   // not yet of leaving (see GetEvents). Empty for an entity that is not a sensor, or before its
   // first step. A query rather than a per-frame "stay" event, so that only gameplay that wants to
   // know pays for it.
   void GetSensorOverlaps(Entity sensor, std::vector<Entity>& visitors) const;

   // The ground probe of a character with a CharacterController, as cast in its last move. None
   // before it has moved, or after it was placed somewhere new without moving (teleported while
   // paused). The ray is where it was cast from, at the start of the last move, so it trails the
   // character by that move.
   std::optional<CharacterGroundProbe> InspectGroundProbe(Entity entity) const;

   // Whether the entity has a body in the simulation, since the last Update: a collider, or a
   // character with dynamic movement.
   bool HasBody(Entity entity) const;

   // Whether the entity's joint of the given kind is in the simulation, since the last Update:
   // both of its bodies exist, and it has not broken.
   bool HasJoint(Entity entity, JointType type) const;

   // The frames of the entity's joint of the given kind, in world space, as of the last step.
   // None if the joint is not in the simulation (see HasJoint). The frames are where the bodies
   // are in the simulation, which leads where they are drawn by up to a step (see "The fixed time
   // step").
   std::optional<JointPose> InspectJoint(Entity entity, JointType type) const;

   // The kind of the entity's body, since the last Update: none if it has no body (see HasBody).
   // A Collider without a RigidBody is Static; a character with dynamic movement is Dynamic.
   std::optional<BodyType> GetBodyType(Entity entity) const;

   // A dynamic body's mass in kilograms, worked out from its collider's density and volume, or a
   // dynamic character's Mass. Zero for static and kinematic bodies, which the solver treats as
   // immovable, and for an entity without a body.
   float GetMass(Entity entity) const;

   // A body's velocity, in metres per second, in world space. Zero for a static body, or an
   // entity without one.
   rtm::vector4f GetLinearVelocity(Entity entity) const;

   // Sets a dynamic body's velocity, as for a body thrown or launched. Does nothing to other
   // bodies: a kinematic body moves by its Transform. A dynamic character sent upwards is
   // launched: it leaves the ground rather than being held to it.
   void SetLinearVelocity(Entity entity, rtm::vector4f velocity);

   // A body's angular velocity, in world space: its direction is the axis it turns about
   // (right-handed), its length the rate, in radians per second. Zero for a static body, or an
   // entity without one.
   rtm::vector4f GetAngularVelocity(Entity entity) const;

   // Sets a dynamic body's angular velocity. Does nothing to other bodies, or to a dynamic
   // character, whose body cannot turn.
   void SetAngularVelocity(Entity entity, rtm::vector4f velocity);

   // Puts the entity at position, in world space, at once, as for a respawn: its Transform is set
   // and its body or character placed there, at rest, without sweeping through what is in between
   // (as setting the Transform alone would for a character or kinematic body). Its rotation is
   // kept. A character's position is its feet. An entity with no body has only its Transform set.
   void Teleport(Scene& scene, Entity entity, rtm::vector4f position);

   // Changes a dynamic body's momentum, at its centre of mass, as a kick or an explosion does:
   // its velocity changes by impulse divided by its mass. In kilogram metres per second. Does
   // nothing to other bodies. A dynamic character pushed upwards is launched, as above.
   void ApplyImpulse(Entity entity, rtm::vector4f impulse);

   // As above, at point, in world space. Away from the centre of mass, the impulse also sets the
   // body turning, as a kick to the corner of a crate does.
   void ApplyImpulse(Entity entity, rtm::vector4f impulse, rtm::vector4f point);

   // Changes a dynamic body's angular momentum, as a sudden twist does, in kilogram square metres
   // per second about the world axis it points along. Does nothing to other bodies.
   void ApplyAngularImpulse(Entity entity, rtm::vector4f impulse);

   // Pushes a dynamic body with a force, in newtons, at its centre of mass or at point (in world
   // space), throughout the next Update's steps; a force away from the centre of mass also
   // turns it, by the torque (point - centre of mass) x force. Does nothing to other bodies.
   //
   // A force acts over time, but gameplay runs once a frame and the simulation in fixed steps:
   // a frame may take none, one or several. So forces are gathered until the next Update and
   // applied, in full, at each of its steps, then forgotten. A script that pushes every frame
   // therefore pushes steadily at every step, however frames and steps fall, and two calls in a
   // frame add up. A push for one frame only is better made an impulse (force times the frame's
   // length), which changes the velocity at once rather than depending on how many steps follow.
   void ApplyForce(Entity entity, rtm::vector4f force);
   void ApplyForce(Entity entity, rtm::vector4f force, rtm::vector4f point);

   // Turns a dynamic body with a torque, in newton metres about the world axis it points along,
   // throughout the next Update's steps, as ApplyForce does.
   void ApplyTorque(Entity entity, rtm::vector4f torque);

private:
   struct Impl;
   std::unique_ptr<Impl> m_Impl;
};

}
