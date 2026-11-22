#pragma once

#include "Pikzel/Physics/CharacterGround.h"
#include "Pikzel/Physics/PhysicsComponents.h"

#include <box3d/id.h>
#include <box3d/math_functions.h>
#include <box3d/types.h>

#include <optional>
#include <vector>

// Moving a character's capsule through the physics world: the algorithm behind
// CharacterController with CharacterMovement::Kinematic. Internal to src/Pikzel/Physics (it works
// on Box3D types); PhysicsWorld calls it once a frame for each kinematic character.
//
// A character is moved by geometric queries, not simulated (Box3D calls this a "geometric
// mover"; most engines, a kinematic character controller): it has no mass, no velocity of its own
// apart from falling, and no forces. Each frame it is given a move (where gameplay and root
// motion would like it to go) and finds how much of that move the world allows. This is the
// approach of most character controllers in games, from Quake's to Unreal's, because it gives
// gameplay exact control: the character goes where it is told unless something is in the way.
//
// One frame of movement has these steps:
//
//  1. The ground spring. The capsule floats StepHeight above the character's feet, held there by
//     a spring along a ray cast straight down from the capsule's lower hemisphere: Box3D calls it
//     a pogo stick. If the ray hits walkable ground within reach, the spring pushes or pulls the
//     capsule towards its rest height above it, and the character is grounded. If not, or if it
//     is moving upwards (jumping), it is in the air. If the ray finds nothing walkable, a ring of
//     rays around the capsule's edge is tried (see CharacterGround.h), so the character can stand
//     on a ledge with its centre over the edge.
//
//     Floating the capsule is what lets the character climb steps: the edge of a step lower than
//     StepHeight passes beneath the capsule rather than stopping it, and the ray, finding the
//     higher ground, lifts the capsule onto it. The ray reaches StepHeight beyond the rest height,
//     so walking off a step, or down a slope, the spring pulls the character down onto the lower
//     ground rather than letting it launch into the air.
//
//     Ground steeper than MaxSlopeAngle is not walkable: the spring ignores it, so the character
//     falls against it and the collision planes (below) slide it down. On walkable ground, the
//     move is tilted to follow the slope, so the spring has only small differences to correct.
//
//  2. Gravity. In the air, the character's vertical speed falls by gravity each frame. On the
//     ground it is zero: the ground holds the character up.
//
//  3. Collide and slide. The target is where the move, plus the vertical speed and the spring,
//     would take the capsule. Moving straight there could pass through walls. Instead:
//
//       a. Collide: find the planes of every surface the capsule touches now
//          (b3World_CollideMover). Each says "the capsule's centre may not go past here".
//       b. Solve: find the position closest to the target that is on the right side of every
//          plane (b3SolvePlanes). A wall ahead leaves the part of the move along it; a corner of
//          two walls leaves the part along their crease.
//       c. Cast: sweep the capsule towards that position (b3World_CastMover), stopping at the
//          first thing it hits on the way, which the planes, found only where the capsule
//          started, could not know about.
//
//     That is repeated, from where the capsule got to, until it barely moves or after a few
//     tries: each pass finds the planes of what the last one ran into.
//
//     On the ground, if that fell short across the ground, the move is tried again from higher
//     up (step up): the capsule is swept up to its rest height, slid, and swept back down onto
//     what it climbed, which is kept if it got further. On stairs the spring cannot always lift
//     the capsule before it reaches the next riser, which would otherwise stop it.
//
//  4. Push. Every dynamic body among the planes is given the impulse that would make it move
//     out of the character's way, as if the character had infinite mass, except that shoving a
//     body the character walks into is limited by MaxPushForce. A crate walked into slides away
//     at the speed the character was going; a heavy one, or a door held by a strong motor, does
//     not, and the planes stop the character against it. Bodies moving into the character are
//     always stopped.
//
//  5. Clip. The vertical speed loses the part that goes into any plane, so a character jumping
//     into a ceiling stops rising rather than pressing into it.
//
// This follows Box3D's own sample movers (samples/geometric_mover.cpp in Box3D), adapted to a
// move given by animation rather than by input with Quake-style acceleration.
namespace Pikzel {

// The capsule of controller (see GetCharacterCapsule), relative to the character's feet.
b3Capsule MakeCharacterCapsule(const CharacterController& controller);

// The capsule sensors see the character as: the same, but reaching down to its feet, where the
// one it moves stops StepHeight short. Without it, a thin sensor lying on the floor would never
// notice a character walking over it (see "Sensors at floor level" in docs/Physics.md).
b3Capsule MakeCharacterSensorCapsule(const CharacterController& controller);

// What a character keeps between frames that is not in its component.
struct KinematicCharacterMoverState {
   // Where the character's feet are, in world space.
   b3Pos position;
   // How fast the ground spring is moving the capsule up (negative for down), in metres per
   // second.
   float springSpeed = 0.0f;
   // How fast the ground under the character was moving at the last move, where the ray hit it,
   // in metres per second: zero in the air, or on ground that does not move.
   b3Vec3 groundVelocity = {0.0f, 0.0f, 0.0f};
   // The last ground probe, if the character has moved since it was placed.
   std::optional<GroundProbe> probe;
   // The shapes the capsule touched at the end of the last move (the planes of the last collide
   // in step 3), each once: what the character is in contact with, for contact events.
   std::vector<b3ShapeId> touching;
};

// Moves the character by one frame (see above) in world, towards state.position + move, and
// updates state.position to where it got to. Every query hits only what filter lets it: the
// shapes the character's collision layer collides with, and never sensors (see
// CollisionFilters.h). gravity is the world's gravity along Y (negative for down), in metres per
// second per second. Updates controller.VerticalSpeed and controller.IsGrounded. deltaTime must be
// greater than zero.
void MoveKinematicCharacter(b3WorldId world, CharacterController& controller, KinematicCharacterMoverState& state, b3Vec3 move, b3QueryFilter filter, float gravity, float deltaTime);

}
