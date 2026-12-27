#pragma once

#include "Pikzel/Physics/CollisionLayers.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Pikzel {

// One leg of a FootPlacement character.
//
// A leg is a chain of BoneCount bones ending at its foot (the ankle), hanging from its Root: the
// joint that carries it, the girdle. A biped's two legs share one root, the pelvis. A
// quadruped's hind legs hang from the pelvis and its front legs from the chest (or the shoulders,
// for a rig that has a joint for them), so it has two girdles. Legs naming the same Root are one
// girdle, which is moved as one.
struct FootPlacementLeg {
   std::string Foot;
   std::string Root;
   // How many bones from the leg's top joint down to its foot. Two (thigh and shin) is solved by
   // two-bone IK, exactly; more, such as a horse's hind leg (thigh, shin and cannon bone), by
   // FABRIK (see Scene/FootPlacementSystem.h).
   uint32_t BoneCount = 2;
   // The joint at the ball of the foot (below the foot in the skeleton), or empty for none. With
   // one, a second ray is cast under it, and a foot whose toes are over higher ground than its
   // heel, such as a foot stopped just short of a step, is turned up about its heel onto that
   // ground, as far as MaxFootAngle, and lifted if that is not enough, rather than leaving its
   // toes inside the step.
   std::string Toe;
   // The animation curve that says when the foot is planted, such as the "LeftFootPlant" that models
   // are imported with (see MakeFootPlantCurves in Animation/ClipContacts.h), or empty for none.
   // With one, a planted foot is held where it came down on the ground until the animation lifts it,
   // rather than sliding when the character moves at another speed than its clip (see "Planted
   // feet" in Scene/FootPlacementSystem.h).
   std::string PlantCurve;

   // Set by gameplay, and not saved: a place to plant the foot instead of where the animation and
   // the ground put it, in world space, exactly as given: the ankle's position and rotation. It is
   // blended in by TargetWeight, 0 (the default) for none, and stays until it is set again.
   // Procedural stepping plants feet this way: the leg is solved once, on the real pose and the
   // real ground, where an IK node in the animation graph would solve it on the animation's flat
   // floor (see "Gameplay targets" in Scene/FootPlacementSystem.h).
   rtm::vector4f TargetPosition = rtm::vector_zero();
   rtm::quatf TargetRotation = rtm::quat_identity();
   float TargetWeight = 0.0f;

   // Runtime state, written by the FootPlacementSystem and not saved.

   // How far the foot is moved from where the animation put it (before the body moved), along
   // the character's up, in metres, as smoothed, before the component's Weight.
   float Offset = 0.0f;
   // The ground's normal under the foot, in world space, as smoothed: the character's up where
   // there is none.
   std::array<float, 3> Normal = {0.0f, 1.0f, 0.0f};
   // Whether the foot's ray found ground in the last update.
   bool IsGrounded = false;
   // The ground's height under the toe, along the character's up from its origin, as smoothed,
   // and whether the toe's ray found ground in the last update. The foot's own ground where it
   // has no toe ray or the ray found none.
   float ToeOffset = 0.0f;
   bool IsToeGrounded = false;
   // Whether the foot is held where it was planted, and where that is, in world space. Its height is
   // not used, as the ground and the animation decide that.
   bool IsPlanted = false;
   rtm::vector4f PlantPosition = rtm::vector_zero();
   // Whether the foot was let go for being held too far from the animation, and so waits for the
   // animation to lift it before it is planted again.
   bool IsPlantBroken = false;
   // How far the foot is moved across the ground from where the animation has it, in world space:
   // to where it is planted, or, once let go, what is left of that as it eases back.
   rtm::vector4f PlantOffset = rtm::vector_zero();
};

// Plants a character's feet on the ground it stands on: slopes, steps, uneven terrain that its
// animation, authored on flat ground, knows nothing of (see Scene/FootPlacementSystem.h). It goes
// on the character, the entity with the Animator, and finds its skeleton the same way (see
// FindAnimatedSkeleton). The character's origin is taken as its feet, where a
// CharacterController puts it: animation's flat ground is the plane through it, perpendicular to
// the character's up (its local Y).
//
// Each frame, a ray is cast down, along the character's up, under each foot. The body is lowered
// so that the lowest feet can reach their ground, and pitched and rolled to follow the ground
// under its girdles; each leg is solved by IK to put its foot as far above its ground as the
// animation had it above the flat; and each foot is tilted to the ground's slope. Offsets and
// slopes are smoothed over time, so that feet do not snap at the edge of a step, and everything
// is blended by Weight: gameplay turns it down while the character jumps or falls. Gameplay may
// also lower the body by BodyLowering, the legs bending to keep the feet where they were.
struct FootPlacement {
   // The legs, in any order. A biped has two sharing a root; a quadruped four, in two girdles.
   std::vector<FootPlacementLeg> Legs;
   // The collision layer the feet's rays are cast as: they hit what this layer collides with
   // (see CollisionLayers.h). Character, the default, does not collide with Debris, so the
   // character's own ragdoll bodies are not taken for ground.
   uint32_t Layer = CollisionLayer::Character;
   // How far above each foot its ray starts, and how far below the character's feet (its origin)
   // it looks, in metres. A foot rises to a step no higher than RayHeight above it, and reaches
   // down no further than RayDepth below the feet, however high the animation lifts it.
   float RayHeight = 0.5f;
   float RayDepth = 0.6f;
   // The most the body is lowered, and raised, in metres: lowered to keep a foot on lower ground
   // within reach, raised only a little, as legs cannot push the body up beyond full extension.
   float MaxBodyDrop = 0.4f;
   float MaxBodyRaise = 0.05f;
   // The most the body pitches or rolls to follow the ground under its girdles, in radians. A
   // character with one girdle (a biped) never tilts.
   float MaxBodyTilt = 0.5f;
   // The steepest slope a foot tilts to match, in radians. A steeper ground tilts it this far.
   float MaxFootAngle = 0.6f;
   // How quickly the body and feet follow the ground: the fraction of the way they move each
   // second is 1 − e^(−speed), so higher is quicker and 0 never moves.
   float BodySpeed = 8.0f;
   float FootSpeed = 15.0f;
   // The furthest a planted foot is held from where the animation has it, across the ground, in
   // metres. Further, and it is let go until its next step, so that a character carried off or
   // turned about does not leave its feet behind.
   float MaxPlantDistance = 0.25f;
   // How much of the placement shows, from 0 (the animation as it is) to 1.
   float Weight = 1.0f;
   // How far gameplay lowers the body below where the animation and the ground put it, in
   // metres, with the legs bending to keep the feet where they were: the compression of a landing
   // or of crouching to jump, laid over whatever the legs are doing. Set each frame by gameplay,
   // usually from a spring; not smoothed, and not scaled by Weight, so it also works in the air
   // or with Weight at 0, holding the feet where the animation has them. A ragdoll's share of the
   // pose is not lowered.
   float BodyLowering = 0.0f;

   // Runtime state, written by the FootPlacementSystem and not saved.

   // How far the body is moved along the character's up, at the middle of its girdles, in
   // metres, and how far it is pitched (about the character's X axis, positive raising its +Z
   // end) and rolled (about its Z axis, positive raising its +X side), in radians, as smoothed,
   // before Weight.
   float BodyOffset = 0.0f;
   float BodyPitch = 0.0f;
   float BodyRoll = 0.0f;
   // How many legs' rays found ground in the last update.
   uint32_t GroundedLegCount = 0;
};

}
