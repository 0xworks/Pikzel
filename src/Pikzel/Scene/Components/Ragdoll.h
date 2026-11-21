#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Physics/CollisionLayers.h"

#include <cstdint>

namespace Pikzel {

// Gives a character a ragdoll (see Physics/RagdollDefinition.h), which physics can take its pose
// over with: a limp body that falls, tumbles and comes to rest, and that animation can take back.
// It goes on the character, the entity with the Animator, and finds its skeleton the same way
// (see FindAnimatedSkeleton). The RagdollSystem (Scene/RagdollSystem.h) builds and drives the
// ragdoll's bodies in the physics world, and writes them into the skeleton's pose.
//
// Gameplay and scripts switch the ragdoll on and off with IsSimulated. Switching on, the bodies
// keep the velocities the limbs had, so a running character falls forwards; while simulated, the
// character's CharacterController, if it has one, is suspended, and its Transform follows the
// pelvis across the ground. Switching off, animation's pose is blended back over the pose the
// ragdoll was left in, over BlendOutTime.
struct Ragdoll {
   // The ragdoll asset: which joints have bodies, their shapes and their limits.
   AssetId Asset;
   // Off: animation drives the pose. On: physics does.
   bool IsSimulated = false;
   // While not simulated, keep the bodies following the animated pose, as kinematic bodies: so
   // that rays and sphere casts hit the character's limbs and report which bone they hit, and so
   // that switching on hands over the velocities the bodies already have. Off saves the bodies
   // until they are needed, and switching on works out the velocities from the last two poses.
   bool IsKinematicWhenAnimated = true;
   // How long switching on and off takes to show, in seconds. Physics takes over the body at once
   // either way; these ease the drawn pose from one to the other. Blending in is short, as the
   // body is already falling; blending out is as long as the get-up needs.
   float BlendInTime = 0.1f;
   float BlendOutTime = 0.5f;
   // The collision layer of every body (see CollisionLayers.h). It must not collide with the
   // layer of the character's own CharacterController, or the controller's capsule would push
   // against the character's own limbs: Debris, the default, collides with the scenery and
   // other bodies, but not with Player or Character.
   uint32_t Layer = CollisionLayer::Debris;

   // Runtime state, written by the RagdollSystem and not saved.

   // How much of the pose is the ragdoll's: 0 while animated, 1 while simulated, and in between
   // while blending.
   float Weight = 0.0f;
};

}
