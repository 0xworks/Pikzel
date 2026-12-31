#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsEvents.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Pikzel {

class JobPool;
class Scene;
struct CollisionMesh;

// What a query hit: the entity whose collider it hit, where, and how far along the query that
// was.
struct PhysicsHit {
   // The point on the collider's surface, in world space. For a sphere cast, the point where the
   // sphere first touches the collider, not the sphere's centre.
   rtm::vector4f point;
   // The surface's outward normal there, unit length.
   rtm::vector4f normal;
   // For a ragdoll's body, the entity the ragdoll belongs to (see "Ragdolls" in PhysicsWorld).
   Entity entity;
   // How far the ray or sphere travelled before it hit, in metres.
   float distance = 0.0f;
   // For a ragdoll's body, which of the ragdoll's bones it is: its index in the ragdoll's
   // definition. None for an entity's own collider or character.
   std::optional<uint32_t> bone;
};

// Where a ragdoll bone's body is, in world space: its joint's position and rotation, without
// scale. A bone's shape and joint are placed in this frame (see RagdollShape).
struct RagdollBonePose {
   rtm::vector4f position = rtm::vector_zero();
   rtm::quatf rotation = rtm::quat_identity();
};

// One bone of a ragdoll as it is to be built (see PhysicsWorld::CreateRagdoll).
struct RagdollBonePlacement {
   RagdollBonePose pose;
   // The bone's rotation relative to its parent bone in the skeleton's bind pose, which the
   // joint's angles and limits are measured from (see RagdollJoint). Unused for the root bone.
   rtm::quatf bindRotation = rtm::quat_identity();
   // The body's velocity as it is built, in world space, for a ragdoll taking over from an
   // animation that was moving.
   rtm::vector4f linearVelocity = rtm::vector_zero();
   rtm::vector4f angularVelocity = rtm::vector_zero();
};

struct RagdollSettings {
   // The collision layer of every body (see CollisionLayers.h).
   uint32_t layer = CollisionLayer::Default;
   // How much bigger the character is than its skeleton's units, which the definition's shapes
   // are in (they are in metres before any scale on the character). Densities are kept, so a
   // ragdoll twice the size is eight times the mass.
   float scale = 1.0f;
   // Whether the bodies start kinematic, following targets, or dynamic, simulating.
   bool isKinematic = true;
   // The length of the next Update, in seconds, for a ragdoll that takes over a moving pose. The
   // bodies then start slightly behind the pose, or ahead of it, so that they are drawn exactly in
   // it at the end of that Update.
   // Without this, they would be drawn up to one step behind the pose, or a whole Update ahead of
   // it, and the character would visibly jump: an Update takes whole steps, which rarely add up to
   // its length.
   // 0 starts the bodies in the pose itself.
   float poseLeadTime = 0.0f;
};

// A ragdoll joint's angles, in radians, as of the last step. A ball joint has a swing and a
// twist; a hinge only an angle.
struct RagdollJointAngles {
   // Ball: how far the bone's axis is from the center of the cone, from 0 to pi. Within
   // RagdollJoint::coneAngle while the joint keeps its limit.
   float coneAngle = 0.0f;
   // Ball: how far the bone is twisted about its axis.
   float twistAngle = 0.0f;
   // Hinge: its angle, right-handed about the axle.
   float hingeAngle = 0.0f;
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
// Bodies made this frame. An entity given a Collider during gameplay (a bullet spawned from a
// prefab, say) has no body until the next Update builds one. A velocity set before then
// (SetLinearVelocity, SetAngularVelocity) is kept, and given to the body as it is built, so that
// gameplay can spawn something and fire it in the same frame; if the body is built static or
// kinematic, or not at all, the velocity is dropped, as it would have been for a body already
// there. Only velocities are kept this way: forces and impulses are applied during a step, and a
// body that does not exist yet has had no step to apply them in.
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
// Ragdolls
// --------
// A ragdoll is a body for each of a few of a skeleton's joints, and a joint holding each to its
// parent bone's body (see Physics/RagdollDefinition.h). Unlike every other body, its bodies are not
// built from components: skeleton joints are not entities, and physics knows nothing of skeletons.
// Instead the RagdollSystem (Scene) creates a ragdoll for an entity, from its definition and each
// bone's place in the world (CreateRagdoll), and drives it through the calls below. The bodies
// belong to the entity: queries that hit one report the entity and the bone, and events name the
// entity. A ragdoll is runtime state, like every body, thrown away by Clear, and destroyed with its
// entity.
//
//  - Bodies are built in the definition's bone order, parents first. Box3D orders its work by when
//    bodies were made, so ragdolls created in the same order simulate the same.
//  - Each bone's joint sits at the bone's joint position, with its axis along RagdollJoint::axis
//    in the bone's frame. Its frame on the parent is that frame carried into the parent by the bind
//    pose's rotation (RagdollBonePlacement::bindRotation), turned towards coneAxis first if the
//    cone has one: so the joint's angles, and so its limits, are measured from the bind pose,
//    whatever pose the ragdoll is built in. Its anchor on the parent is where the bone's joint is
//    as built.
//  - A ragdoll's bodies do not collide with each other: each ragdoll has a negative Box3D group
//    index of its own, which Box3D reads as "never collide within the group". A bone that is
//    isSelfColliding is left out of the group, and collides with the others, if their layer
//    collides with itself, but not with the bones it is joined to. All of them collide with
//    everything else as their layer does. A ragdoll touching itself makes no contact events.
//  - The joints start with the definition's limits, its jointFriction (as a motor held at zero
//    speed, with that much torque) and, if relaxedHertz is above zero, a spring towards each bone's
//    relaxedRotation. The RagdollSystem changes the friction and springs before each Update (soft
//    limits, the relaxed pose; see "Ragdolls" in docs/Physics.md); the world changes only what it is told.
//
// Each of a ragdoll's bones is kinematic or dynamic: usually all alike, but a powered ragdoll
// simulates only some (SetRagdollBoneKinematic). Kinematic bodies follow targets
// (SetRagdollTargets), as kinematic bodies follow their Transforms: they are given the velocity
// that carries them there over the frame's steps, pushing dynamic bodies aside, and while paused
// they are teleported there. That keeps them where an animation has the limbs, for queries, and
// moving at the limbs' speed, so that switching to dynamic (SetRagdollKinematic) carries on with
// the velocities they had, rather than dropping from rest. Dynamic bodies simulate, and are read
// back (GetRagdollBonePose) interpolated between their last two steps, as dynamic bodies are drawn.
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

   // Whether an Update of deltaTime seconds would take a physics step. When frames are shorter than
   // steps, most frames take none, and changes made to a body over several frames all take effect
   // in the next step.
   bool IsStepDue(float deltaTime) const;

   // Whether there is a simulation: from the first Update until Clear. Without one there are no
   // bodies, so queries hit nothing, and gameplay that asks what is in the way would be told that
   // nothing is.
   bool IsRunning() const;

   // Throws the simulation away: every body and ragdoll, the time accumulated towards the next step, and the
   // last frame's events. The next Update builds it again from the scene. The collision layers
   // are settings, and are kept.
   void Clear();

   // Replaces the collision layers (see "Collision layers" above). Bodies whose filters change are
   // rebuilt by the next Update.
   void SetCollisionLayers(CollisionLayers layers);
   const CollisionLayers& GetCollisionLayers() const;

   // Gives the world the collision mesh that Colliders naming id use (see Collider::Mesh). The world
   // does not load assets: the CollisionMeshSystem (Scene) does, and calls this before each Update.
   // Giving it the same one again does nothing; a different one rebuilds the bodies that use it
   // at the next Update. Null for one that could not be loaded. The world, and every body made from
   // the mesh, share ownership of it: Box3D copies a hull, but refers to a mesh's triangles where
   // they are. Forgotten by Clear.
   void SetCollisionMesh(AssetId id, std::shared_ptr<const CollisionMesh> mesh);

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

   // Sweeps a capsule along direction (unit length) for up to maxDistance metres, and returns the
   // first collider it touches: whether a body can move somewhere before it is moved there. The
   // capsule is given by the centres of the spheres at its two ends, where the sweep starts, and
   // their radius. The hit's distance is how far the capsule moved before touching. A capsule that
   // overlaps a collider where it starts hits it at a distance of 0, with no useful normal.
   std::optional<PhysicsHit> CastCapsule(rtm::vector4f start, rtm::vector4f end, float radius, rtm::vector4f direction, float maxDistance, Entity ignored = {}, uint32_t layerMask = AllCollisionLayers) const;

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

   // Takes a character with a CharacterController out of the world, or puts it back, as a
   // ragdoll does while it simulates the character's body (see Scene/RagdollSystem.h): while
   // suspended, its capsule is gone, so it neither holds the body up nor is found by queries, and
   // its Transform is left to whatever moves it, without being moved or swept. Put back, it
   // starts again where its Transform is then, as a character placed there new, but moving
   // across the ground as its Transform was in the last frame it was suspended: a dynamic
   // character's body is rebuilt with that velocity, and a kinematic character reports it as its
   // GroundVelocity until it has made a move of its own. Not up or down: it is put back at rest on
   // whatever is under it. While suspended, its GroundVelocity is how fast its Transform moves.
   // Runtime state, forgotten by Clear; suspending an
   // entity with no CharacterController holds until it has one, or the entity is destroyed.
   void SetCharacterSuspended(Entity entity, bool isSuspended);
   bool IsCharacterSuspended(Entity entity) const;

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
   // entity without one. A character's is how fast it really moved, whichever way it is moved, and
   // while it is suspended: unlike CharacterController::GroundVelocity, it includes the movement of
   // the ground under it.
   rtm::vector4f GetLinearVelocity(Entity entity) const;

   // Sets a dynamic body's velocity, as for a body thrown or launched. Does nothing to other
   // bodies: a kinematic body moves by its Transform. A dynamic character sent upwards is
   // launched: it leaves the ground rather than being held to it. For an entity with no body yet,
   // the velocity is kept until its body is built (see "Bodies made this frame" above).
   void SetLinearVelocity(Entity entity, rtm::vector4f velocity);

   // A body's angular velocity, in world space: its direction is the axis it turns about
   // (right-handed), its length the rate, in radians per second. Zero for a static body, or an
   // entity without one.
   rtm::vector4f GetAngularVelocity(Entity entity) const;

   // Sets a dynamic body's angular velocity. Does nothing to other bodies, or to a dynamic
   // character, whose body cannot turn. Kept for an entity with no body yet, as for
   // SetLinearVelocity.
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

   // Builds a ragdoll for entity (see "Ragdolls" above): a body for each of the definition's bones,
   // placed by bones (one per bone, in the definition's order), and a joint for each bone to its
   // parent. The entity's existing ragdoll, if it has one, is destroyed first. Throws
   // std::invalid_argument if the definition is not one physics can build (see
   // CheckRagdollDefinition), or bones is not one per bone. The bodies are in the simulation at
   // once: queries see them before the next Update.
   void CreateRagdoll(Entity entity, const RagdollDefinition& definition, std::span<const RagdollBonePlacement> bones, const RagdollSettings& settings = {});

   // Destroys the entity's ragdoll, if it has one.
   void DestroyRagdoll(Entity entity);

   bool HasRagdoll(Entity entity) const;

   // Makes all of the entity's ragdoll's bones kinematic, following their targets, or dynamic,
   // simulating. Either way, its bodies keep the velocities they have. A bone made kinematic stays
   // where it is until it is given a target. IsRagdollKinematic is whether every bone is.
   void SetRagdollKinematic(Entity entity, bool isKinematic);
   bool IsRagdollKinematic(Entity entity) const;

   // As above, for one bone, so that some bones simulate while the others follow their targets,
   // as a powered ragdoll's do when only part of the body is simulated (see "Powered ragdolls" in
   // docs/Physics.md). A joint between a kinematic bone and a dynamic one drives the dynamic one
   // as usual; a joint between two kinematic bones does nothing.
   void SetRagdollBoneKinematic(Entity entity, uint32_t bone, bool isKinematic);
   bool IsRagdollBoneKinematic(Entity entity, uint32_t bone) const;

   // Where a kinematic ragdoll's bodies are to be at the end of the next Update's steps, one per
   // bone, in world space. Kept for later Updates until changed, and kept while the ragdoll is
   // dynamic, though it does not follow them then. Does nothing if targets is not one per bone.
   void SetRagdollTargets(Entity entity, std::span<const RagdollBonePose> targets);

   // Where a ragdoll bone's body is, interpolated between the last two steps (see "The fixed time
   // step"). None if the entity has no ragdoll, or no such bone.
   std::optional<RagdollBonePose> GetRagdollBonePose(Entity entity, uint32_t bone) const;

   // A ragdoll bone's body's velocity, in world space, as for an entity's body (see
   // GetLinearVelocity and GetAngularVelocity). Zero if there is no such bone.
   rtm::vector4f GetRagdollLinearVelocity(Entity entity, uint32_t bone) const;
   rtm::vector4f GetRagdollAngularVelocity(Entity entity, uint32_t bone) const;
   // Sets a dynamic ragdoll bone's body's velocities, in world space: linear at its centre of
   // mass, as Box3D's is. Does nothing to a kinematic bone.
   void SetRagdollVelocity(Entity entity, uint32_t bone, rtm::vector4f linear, rtm::vector4f angular);

   // Impulses to a dynamic ragdoll's bone, as for an entity's body (see ApplyImpulse and
   // ApplyAngularImpulse). Do nothing to a kinematic ragdoll.
   void ApplyRagdollImpulse(Entity entity, uint32_t bone, rtm::vector4f impulse);
   void ApplyRagdollImpulse(Entity entity, uint32_t bone, rtm::vector4f impulse, rtm::vector4f point);
   void ApplyRagdollAngularImpulse(Entity entity, uint32_t bone, rtm::vector4f impulse);

   // The angles of the joint holding a ragdoll bone to its parent, as of the last step. None for
   // the root bone, which has no joint, or if there is no such bone.
   std::optional<RagdollJointAngles> GetRagdollJointAngles(Entity entity, uint32_t bone) const;

   // The rotation a bone's joint spring pulls it towards, in the convention of
   // RagdollBone::relaxedRotation: a change from the bind pose, in the bone's frame. A hinge takes
   // the part of it that turns about its axle. Wakes the ragdoll if it changes.
   void SetRagdollJointTarget(Entity entity, uint32_t bone, rtm::quatf rotation);

   // A bone's joint spring: its frequency in hertz, zero for none, and its damping ratio. Wakes the
   // ragdoll if it changes.
   void SetRagdollJointSpring(Entity entity, uint32_t bone, float hertz, float dampingRatio);

   // The torque, in newton metres, with which a bone's joint resists turning (as a motor held at
   // zero speed). Does not wake the ragdoll: friction alone cannot start it moving.
   void SetRagdollJointFriction(Entity entity, uint32_t bone, float torque);

private:
   struct Impl;
   std::unique_ptr<Impl> m_Impl;
};

}
