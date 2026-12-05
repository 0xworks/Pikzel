#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Physics/CollisionLayers.h"

#include <rtm/vector4f.h>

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
// ragdoll was left in, over BlendOutTime. Between the two, IsPowered simulates part of the body
// while animation still drives it.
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

   // Powered: while not simulated, some bones are simulated, their joints driven towards the
   // animated pose by springs, so that the character keeps animating but reacts to hits and
   // pushes, and comes back to the animation afterwards (see "Powered ragdolls" in docs/Physics.md).
   // The root bone (the pelvis) always follows the animation, as there is nothing to balance the
   // body on its feet; IsSimulated takes over, limp, when a hit is too much (FallDeviation).
   bool IsPowered = false;
   // A bone mask (.pkmask, see Animation/BoneMask.h) choosing the bones that are simulated while
   // powered: those whose joint has a weight above 0, and every bone below one (a bone following
   // the animation would drag a simulated parent about). None for every bone but the root.
   AssetId PoweredMask;
   // How strongly the joints drive the bones towards the animation, from 0 (limp, hanging from
   // the animated pelvis) to 1 (the ragdoll's full poweredHertz). Gameplay blends it, to tire a
   // character, or to let it go limp slowly. It scales the springs' frequency, so 0.5 is a quarter
   // as stiff.
   float Strength = 1.0f;
   // A hit reaction: an impulse to a powered ragdoll (RagdollSystem::ApplyImpulse, a blast) drops
   // its strength to HitStrength times Strength at once, and it comes back to full over
   // RecoveryTime, so the character gives under the hit, then pulls back into the animation.
   float HitStrength = 0.05f;
   float RecoveryTime = 0.8f;
   // How far, in metres, a simulated bone's centre may be from where the animation has it before the
   // character loses its balance and falls: IsSimulated is switched on, and the ragdoll goes limp
   // with the velocities its bones have. 0 never falls.
   float FallDeviation = 0.0f;

   // Falling with tone: for FallToneTime seconds after IsSimulated is switched on, every joint keeps
   // a spring towards the animated pose, at FallStrength (a share of poweredHertz, as Strength is)
   // fading to nothing, so that the body resists a little as it goes down rather than collapsing
   // at once (see "Falling with tone" in docs/Physics.md). The animation keeps playing beneath the
   // ragdoll, so gameplay plays a fall or brace clip for the joints to reach for. 0 goes limp at
   // once. It works whether or not the ragdoll was powered before.
   float FallStrength = 0.0f;
   float FallToneTime = 0.5f;
   // Where the pelvis lies relative to the character while simulated, in metres in the
   // character's own space (X and Z; Y is ignored): the Transform follows the pelvis so that the
   // pelvis stays at this offset from it. Zero keeps the character under the pelvis. Gameplay sets
   // it, with the character's rotation, to where its get-up clip's first frame has the pelvis,
   // a frame before switching off, so that the get-up starts with the clip's body lying where the
   // ragdoll's does, rather than sliding there over BlendOutTime. The pose is written relative to
   // the character each frame, so changing it moves nothing on screen.
   rtm::vector4f FollowOffset = rtm::vector_zero();

   // Runtime state, written by the RagdollSystem and not saved.

   // How much of the pose is the ragdoll's: 0 while animated, 1 while simulated or powered, and in
   // between while blending.
   float Weight = 0.0f;
   // While powered: the hit reaction's share of Strength, from HitStrength just after a hit back to
   // 1, and how far the centre of the simulated bone furthest from the animation is, in metres.
   float Recovery = 1.0f;
   float Deviation = 0.0f;
   // While simulated: the share of FallStrength left, from 1 at switching on to 0 after
   // FallToneTime.
   float Tone = 0.0f;
};

}
