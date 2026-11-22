#pragma once

#include "Pikzel/Physics/CollisionLayers.h"

#include <array>
#include <string>

namespace Pikzel {

// Plants a character's feet on the ground it stands on: slopes, steps, uneven terrain that its
// animation, authored on flat ground, knows nothing of (see Scene/FootPlacementSystem.h). It goes
// on the character, the entity with the Animator, and finds its skeleton the same way (see
// FindAnimatedSkeleton). The character's origin is taken as its feet, where a
// CharacterController puts it: animation's flat ground is the horizontal plane through it.
//
// Each frame, a ray is cast down under each foot. The pelvis is lowered so that the lower foot can
// reach its ground, each leg is solved by two-bone IK to put its ankle as far above its ground as
// the animation had it above the flat, and each foot is tilted to the ground's slope. Offsets and
// slopes are smoothed over time, so that feet do not snap at the edge of a step, and everything is
// blended by Weight: gameplay turns it down while the character jumps or falls.
struct FootPlacement {
   // The ankle joints, each the end of a leg of two bones (thigh and shin), and the pelvis (the
   // hips), which every joint of the legs hangs from.
   std::string LeftFoot;
   std::string RightFoot;
   std::string Pelvis;
   // The collision layer the feet's rays are cast as: they hit what this layer collides with
   // (see CollisionLayers.h). Character, the default, does not collide with Debris, so the
   // character's own ragdoll bodies are not taken for ground.
   uint32_t Layer = CollisionLayer::Character;
   // How far above each ankle its ray starts, and how far below the character's feet (its origin)
   // it looks, in metres. A foot rises to a step no higher than RayHeight above it, and reaches
   // down no further than RayDepth below the feet, however high the animation lifts it.
   float RayHeight = 0.5f;
   float RayDepth = 0.6f;
   // The most the pelvis is lowered, and raised, in metres: lowered to keep a foot on lower ground
   // within reach, raised only a little, as legs cannot push the body up beyond full extension.
   float MaxPelvisDrop = 0.4f;
   float MaxPelvisRaise = 0.05f;
   // The steepest slope a foot tilts to match, in radians. A steeper ground tilts it this far.
   float MaxFootAngle = 0.6f;
   // How quickly the pelvis and feet follow the ground: the fraction of the way they move each
   // second is 1 − e^(−speed), so higher is quicker and 0 never moves.
   float PelvisSpeed = 8.0f;
   float FootSpeed = 15.0f;
   // How much of the placement shows, from 0 (the animation as it is) to 1.
   float Weight = 1.0f;

   // Runtime state, written by the FootPlacementSystem and not saved.

   // How far the pelvis is moved along world up, and how far each ankle is moved from where the
   // animation put it (before the pelvis moved), in metres, as smoothed, before Weight.
   float PelvisOffset = 0.0f;
   float LeftOffset = 0.0f;
   float RightOffset = 0.0f;
   // The ground's normal under each foot, in world space, as smoothed: up where there is none.
   std::array<float, 3> LeftNormal = {0.0f, 1.0f, 0.0f};
   std::array<float, 3> RightNormal = {0.0f, 1.0f, 0.0f};
   // Whether each foot's ray found ground in the last update.
   bool IsLeftGrounded = false;
   bool IsRightGrounded = false;
};

}
