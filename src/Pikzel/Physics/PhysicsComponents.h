#pragma once

#include "Pikzel/Physics/CollisionLayers.h"

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <numbers>

// The components that put an entity in the physics simulation (see PhysicsWorld.h).
//
//  - Collider: the entity's shape, for collision. On its own it makes the entity static scenery
//    that other things collide with: a floor, a wall, a rock.
//  - RigidBody: with a Collider, makes the entity move. Dynamic bodies are moved by the
//    simulation (they fall, tumble and are pushed); kinematic bodies are moved by gameplay or
//    animation through their Transform, and push dynamic bodies aside without being pushed back.
//  - CharacterController: a character that walks, rather than tumbles. It has a capsule of its
//    own and needs no Collider or RigidBody.
//
// Colliders and characters are each on a collision layer, which decides what they collide with
// (see CollisionLayers.h). A Collider that is a sensor collides with nothing, and instead reports
// what enters and leaves it (see PhysicsEvents.h).
//
// The components hold settings only, plus a little runtime state where marked. The Box3D bodies
// and shapes built from them live in the PhysicsWorld, which builds them when the simulation
// starts and rebuilds them if the components change. That keeps the scene independent of the
// physics engine: a scene can be saved, copied for undo and edited with no physics world at all.
namespace Pikzel {

enum class BodyType {
   // Never moves in the simulation. Moving its Transform teleports it (as an editor does).
   Static,
   // Moved by its Transform, which gameplay or animation sets. It sweeps from where it was to
   // where it is told to be, pushing dynamic bodies out of the way with unlimited force.
   Kinematic,
   // Moved by the simulation: gravity, contacts, and forces and impulses gameplay applies.
   // The simulation writes its Transform. Setting the Transform teleports it.
   Dynamic,
};

struct RigidBody {
   BodyType Type = BodyType::Dynamic;
   // Fractions of the velocity lost per second, roughly. Real objects lose little to air, so the
   // defaults are small; large values make a body move as if through water.
   float LinearDamping = 0.0f;
   float AngularDamping = 0.05f;
   // Multiplies the world's gravity for this body. Zero for a body that floats.
   float GravityScale = 1.0f;
   // Whether the body may fall asleep when it comes to rest, which saves simulating it until
   // something touches it. Off for a body gameplay moves by setting its velocity every frame.
   bool CanSleep = true;
};

enum class ColliderShape {
   Box,
   Sphere,
   // A cylinder with hemispheres on each end, along the entity's local Y axis.
   Capsule,
   // A flat-ended cylinder along the entity's local Y axis: a convex hull with 16 sides.
   Cylinder,
   // A cone along the entity's local Y axis, its base at the bottom and its tip at the top: a
   // convex hull with a 16-sided base.
   Cone,
   // A ring in the entity's local XZ plane, around the Y axis. A torus is not convex, and Box3D's
   // triangle meshes only collide when static, so it is a ring of 16 capsules end to end, which
   // works for bodies that move as well as for scenery.
   Torus,
   // A wedge in the box HalfExtents describes: full height along its back (local -Z), sloping
   // down to the bottom at its front (+Z). A convex hull of six corners.
   Ramp,
};

// The collision shape of an entity, in its local space: it moves, turns and scales with the
// entity's world transform. The shape's size is taken from the fields its kind uses (HalfExtents
// for a box or ramp, Radius for a sphere, Radius and Height for a capsule, cylinder or cone, Radius and
// TubeRadius for a torus); the others are kept, so that changing the kind and back does not lose
// them.
//
// Scale: the entity's world scale is applied when the body is built. Boxes, ramps, cylinders and
// cones are convex hulls, which scale along each axis (a cylinder scaled more along X than Z has an
// oval cross-section). Spheres and capsules stay round, so they take the largest axis of the
// scale; so does a torus's tube, though its ring scales along each axis. A rotated child of a
// non-uniformly scaled parent gets the scale along its own axes (see CombineTransforms), so its
// box stays a box.
//
// Mass comes from Density and the shape's volume, as in reality: a 1 m box of water (the
// default density) weighs a tonne.
//
// The vectors come first so that the struct has no padding between its fields (rtm::vector4f is
// aligned to 16 bytes).
struct Collider {
   // The middle of the shape, from the entity's origin, in its local space.
   rtm::vector4f Center = rtm::vector_zero();
   // Half the box's size along each local axis, in metres.
   rtm::vector4f HalfExtents = rtm::vector_set(0.5f);
   ColliderShape Shape = ColliderShape::Box;
   // The radius of the sphere, capsule, cylinder or cone (at its base). For a torus, the radius
   // of its ring: from its centre to the middle of its tube.
   float Radius = 0.5f;
   // The whole height of the capsule, cylinder or cone, end to end. A capsule's includes its
   // rounded ends, so is at least twice the radius; a capsule no taller than that is a sphere.
   float Height = 2.0f;
   // The radius of a torus's tube.
   float TubeRadius = 0.1f;
   // Kilograms per cubic metre. Water is 1000, wood about 600, stone 2500, steel 7800.
   float Density = 1000.0f;
   // How much the surface resists sliding: 0 is ice, 1 is rubber. Two touching surfaces combine
   // theirs by geometric mean.
   float Friction = 0.6f;
   // How much of its speed a body keeps when it bounces off the surface: 0 for none, 1 for all.
   // Two touching surfaces use the larger.
   float Restitution = 0.0f;
   // The collision layer, by index into the project's layers (see CollisionLayers.h).
   uint32_t Layer = CollisionLayer::Default;
   // Whether the shape is a sensor, a trigger volume: nothing collides with it or stops at it,
   // queries pass through it, and the physics world reports what enters and leaves it instead
   // (see PhysicsEvents.h). A sensor still has mass, from its density, if it is on a RigidBody.
   bool IsSensor = false;
};

// Sizes and centres collider to fit around a box, keeping its Shape: the box around an entity's
// meshes, say, so that a collider added to a model starts out around it. boundsMin and boundsMax
// are the box's corners in the entity's local space, and scale is the entity's world scale, which
// the shape is sized by when the body is built (see Collider). Only the fields the shape uses are
// set, along with Center:
//
//  - A box or ramp takes the box as it is.
//  - A sphere's radius is the box's largest half extent, so it touches the box's faces.
//  - A capsule, cylinder or cone stands along Y, as tall as the box, with the radius of the
//    wider of its X and Z half extents.
//  - A torus lies in XZ: its tube as thick as the box's height, its ring as wide as the box.
//
// The round shapes take in all of the box's width, rather than a part of it, so a model with its
// arms out gets a wide capsule; it is a starting point to adjust. A zero scale leaves the collider
// as it is.
void FitCollider(Collider& collider, rtm::vector4f boundsMin, rtm::vector4f boundsMax, rtm::vector4f scale);

// How finely the round shapes that are not spheres or capsules are divided: the sides of a
// cylinder's or cone's hull, and the capsules in a torus's ring. Box3D limits a hull to 128 half
// edges, and a 16-sided cylinder has 96.
constexpr int ColliderHullSides = 16;
constexpr int ColliderTorusSegments = 16;

// How a CharacterController's capsule is moved through the world. The names match BodyType's,
// because the characters behave as those bodies do: a kinematic character goes where it is told
// and nothing pushes it back; a dynamic one has a mass and is part of the simulation. (Box3D calls
// the two its "geometric" and "dynamic" movers.)
enum class CharacterMovement {
   // Moved by queries, not simulated (Physics/KinematicCharacterMover.h): the character goes
   // exactly where gameplay and root motion ask, unless something is in the way. Like a kinematic
   // body, it pushes any dynamic body touching its capsule out of the way as if it were infinitely
   // heavy: it shoves a tonne as easily as a crate, holds up a crate dropped on it, and is never
   // moved by anything that hits it. Unlike one, it has no body in the simulation, so queries do
   // not find it and moving platforms do not carry it.
   Kinematic,
   // A rigid body that cannot rotate, driven towards the velocity gameplay asks for by a joint
   // with a limited force (Physics/DynamicCharacterMover.h). It is part of the simulation like
   // anything else, with a mass: a heavy ball knocks it aside, it strains against things too
   // heavy for its force, it presses down on what it stands on, and it rides moving platforms.
   // In exchange, it goes only roughly where it is asked: it takes time to speed up, and is
   // slowed by what it pushes.
   Dynamic,
};

// A character that walks over the world, steered by gameplay and animation, rather than a body
// that the simulation tumbles around.
//
// A plain rigid body is the wrong tool for a character: friction fights its walking, it topples
// over, it bounces off steps, and it slides down slopes it should stand on. Both kinds of
// Movement avoid that, in different ways (see CharacterMovement and docs/Physics.md).
//
// The character moves by its Transform. Each frame, whatever moved it (root motion, or a gameplay
// system) says where it would like to be, and the physics step then moves its capsule towards
// there as far as the world allows: sliding along walls, stepping up onto low ledges, riding
// over bumps and down slopes, and falling when there is nothing beneath it. The Transform is set
// to where the capsule ended up. A kinematic character goes where it is told; a dynamic one is
// given the move's speed (its horizontal part) as the velocity to aim for.
//
// The capsule is upright, whichever way the entity faces, and its bottom is StepHeight above the
// entity's origin, which is the character's feet. The gap is held open by a spring (Box3D's
// "pogo"), which pushes the capsule up off the ground below it: that is what lets the character
// walk up a step instead of being stopped by its edge, and keeps it on the ground going down
// one.
//
// Some fields are used by one kind of Movement only, as marked. The others are kept, so that
// changing the kind and back does not lose them.
struct CharacterController {
   CharacterMovement Movement = CharacterMovement::Kinematic;
   // The collision layer, by index into the project's layers (see CollisionLayers.h): what the
   // character walks into, stands on and is noticed by. A player's character is usually moved
   // to the Player layer.
   uint32_t Layer = CollisionLayer::Character;
   // The capsule's radius, in metres.
   float Radius = 0.3f;
   // The character's height, from its feet to the top of its capsule.
   float Height = 1.8f;
   // The tallest step the character walks up, and how far below its feet it looks for ground to
   // stay on. At most Height - 2 * Radius, which leaves the capsule round.
   float StepHeight = 0.3f;
   // The steepest ground the character can stand on, as an angle from level. Steeper ground is
   // a wall: the character slides down it.
   float MaxSlopeAngle = 50.0f * std::numbers::pi_v<float> / 180.0f;
   // Multiplies the world's gravity while the character is in the air.
   float GravityScale = 1.0f;
   // How stiff the spring holding the character off the ground is, in oscillations per second,
   // and how quickly it stops bouncing (1 for not at all). Stiffer follows the ground more
   // tightly; softer smooths over bumps.
   float SpringFrequency = 5.0f;
   float SpringDampingRatio = 1.0f;

   // Dynamic movement only.

   // The character's mass, in kilograms: how hard it is to knock aside, and how heavily it
   // presses on what it stands on.
   float Mass = 80.0f;
   // How quickly the character reaches the speed it is asked for, as a fraction of that speed
   // gained per second: at 20, it takes about a twentieth of a second.
   float Acceleration = 20.0f;
   // How quickly the character loses speed it is not asked for on the ground (after being
   // knocked aside, say), as a fraction of its speed lost per second.
   float Friction = 8.0f;
   // The fraction of Acceleration the character has in the air, or on ground too steep to stand
   // on. Low values keep a jump on the course it started on.
   float AirControl = 0.25f;
   // The most force, in newtons, the character can use to reach the velocity it is asked for, on
   // the ground and in the air. It decides how hard the character pushes things, and how hard it
   // is to knock off course. The air value is small, so that a jump keeps its momentum.
   float MaxGroundForce = 6000.0f;
   float MaxAirForce = 1500.0f;

   // Runtime state, not saved.

   // The character's upward speed in metres per second. Gravity reduces it in the air, and
   // gameplay sets it to jump (see PlayerCharacter). A dynamic character's is its body's, as of
   // the last physics step; setting it changes the body's velocity.
   float VerticalSpeed = 0.0f;
   // Whether the character stood on walkable ground after the last physics step.
   bool IsGrounded = false;
   // How fast the character is really moving over the ground under it, in metres per second, in
   // world space, as of the last physics step: where it went, less how the ground there moved. A
   // character standing still on a moving platform has none; one pushing against something
   // heavy has less than it asked for. In the air, its velocity in the world. For animation that
   // shows the movement physics allowed, rather than the movement asked for (see
   // PlayerCharacter::SpeedInputSource).
   // A float3f rather than a vector4f, which would pad the struct to its 16-byte alignment.
   rtm::float3f GroundVelocity = {0.0f, 0.0f, 0.0f};
};

// The capsule a CharacterController moves, as heights above the character's feet: the centres of
// its two hemispheres, and its radius. Settings that make no sense (a capsule shorter than its
// diameter, a step taller than the capsule leaves room for) are clamped, so this is the capsule
// that is really used, for physics and for tools that draw it.
struct CharacterCapsule {
   float lowerCenter = 0.0f;
   float upperCenter = 0.0f;
   float radius = 0.0f;
};

CharacterCapsule GetCharacterCapsule(const CharacterController& controller);

// Sizes controller's capsule to the character's model, from the box around its meshes in the
// entity's local space (boundsMin, boundsMax) and the entity's world scale. A character's capsule
// is neither scaled nor turned with its entity, so the box is scaled to world units first, and
// assumed to be upright.
//
//  - Height is the top of the box above the entity's origin. The origin is the character's feet:
//    at rest the ground spring holds the capsule's bottom StepHeight above the ground, with the
//    ground at the origin, so the spring needs no room of its own.
//  - Radius is half the narrower of the box's width and depth: the thickness of the body. The
//    wider one usually includes arms held out, and a capsule around those would not fit through
//    a door.
//  - StepHeight is kept, unless it leaves the capsule no room to be round.
//
// The capsule is centred on the origin, with no offset, so a model whose feet are not at its
// entity's origin floats above the ground, or sinks into it, by the difference. The bottom of the
// box is not used: GetCharacterFootOffset says how far off it is. A zero scale leaves the
// controller as it is.
void FitCharacterController(CharacterController& controller, rtm::vector4f boundsMin, rtm::vector4f boundsMax, rtm::vector4f scale);

// How far the bottom of a character model's box (as for FitCharacterController) is above its
// entity's origin, in metres in the world: how far the model will float above the ground, or sink
// into it if negative.
float GetCharacterFootOffset(rtm::vector4f boundsMin, rtm::vector4f scale);

class ComponentRegistry;

// Registers the physics components with the registry, after the scene's own (see
// SceneComponents.h). Every program that runs scenes calls it, so that a scene saved with physics
// loads in each.
void RegisterPhysicsComponents(ComponentRegistry& registry);

}
