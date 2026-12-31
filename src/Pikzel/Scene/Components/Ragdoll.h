#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Physics/CollisionLayers.h"

#include <rtm/vector4f.h>

#include <cstdint>

namespace Pikzel {

// What drives the character's pose.
enum class RagdollMode : uint8_t {
   // Animation has the whole body. The ragdoll only follows along, so that rays can hit its limbs.
   Animated,
   // Animation still drives the character, but physics moves some of its bones (PoweredMask), and
   // their muscles pull them towards the animation. A hit makes the character flinch.
   Powered,
   // Physics has the whole body: it falls, limp or bracing (Strength).
   Falling,
};

// Gives a character a ragdoll (see Physics/RagdollDefinition.h): physics bodies for its limbs, with
// which it can flinch when it is hit, and fall. It goes on the character, the entity with the
// Animator, and finds its skeleton the same way (see FindAnimatedSkeleton). The RagdollSystem
// (Scene/RagdollSystem.h) builds and drives the ragdoll's bodies in the physics world, and writes
// them into the skeleton's pose.
//
// Mode says what the ragdoll is doing, and most of the other fields matter only in one mode. "The
// three modes" in docs/Physics.md explains them, and how the strengths multiply.
//
// Gameplay and scripts change Mode, at any time. So does the engine, in one case only: it sets
// Falling when a hit knocks the character down (KnockdownDistance), or when a blast that throws
// ragdolls reaches it. The engine never gets a character up again. Gameplay does that, by setting
// Mode back to Animated or Powered.
struct Ragdoll {
   // The ragdoll asset: which joints have bodies, their shapes and limits, and how stiff the
   // muscles are.
   AssetId Asset;
   RagdollMode Mode = RagdollMode::Animated;
   // Animated: keeps bodies on the limbs, following the animation. Then rays and sphere casts hit
   // the limbs and say which bone they hit, and a fall starts with the speeds the bodies already
   // have. Off saves the bodies until they are needed, and a fall works out its speeds from the last
   // two poses.
   bool IsKinematicWhenAnimated = true;
   // How long, in seconds, the drawn pose takes to change when Mode does. BlendInTime is for
   // starting to fall, and for going in and out of Powered. It is short, as physics has the
   // bodies from the first moment. BlendOutTime is for getting up, from Falling to either other mode,
   // and is as long as the get-up needs.
   float BlendInTime = 0.1f;
   float BlendOutTime = 0.5f;
   // The collision layer of every body (see CollisionLayers.h). It must not collide with the
   // layer of the character's own CharacterController, or the controller's capsule would push
   // against the character's own limbs: Debris, the default, collides with the scenery and
   // other bodies, but not with Player or Character.
   uint32_t Layer = CollisionLayer::Debris;

   // Powered: which bones physics moves, as a bone mask (.pkmask, see Animation/BoneMask.h). They
   // are those whose joint has a weight above 0, and every bone below one (a bone following the
   // animation would drag a simulated parent about). None for every bone but the root (the pelvis),
   // which always follows the animation, as nothing would balance the body on its feet.
   AssetId PoweredMask;
   // Powered and Falling: how hard the muscles pull towards the animation, from 0 (limp) to 1 (full).
   // It is a share of the ragdoll asset's muscleHertz. Stiffness goes with the square of it, so 0.5 is
   // a quarter as stiff. While Falling, the pull also fades to nothing over FadeTime. Set it
   // before, or with, Mode = Falling: a fall that starts at 0 stays limp. A fall the engine
   // starts uses KnockdownStrength instead.
   float Strength = 1.0f;
   // Powered: the share of Strength left just after a hit. An impulse or a blast drops the strength
   // to this at once, so the character gives under it, and the strength comes back over
   // RecoveryTime seconds.
   float HitStrength = 0.05f;
   float RecoveryTime = 0.8f;
   // Powered: how far, in metres, a hit may throw a bone from where the animation has it before the
   // character is knocked down. The engine then sets Mode to Falling. 0 for never.
   float KnockdownDistance = 0.0f;
   // Strength's stand-in for a fall that the engine starts: a knockdown, or a blast that throws
   // ragdolls, from Animated or Powered. It is separate so that a character whose muscles are at full
   // strength, as a powered one's are, still goes limp when it is knocked down. Strength itself is
   // left alone, ready for when the character is up again.
   float KnockdownStrength = 0.0f;
   // Falling: how long, in seconds, the muscles take to fade from their full pull to nothing. The
   // body resists as it goes down, rather than collapsing at once, and then lies limp. The animation
   // keeps playing beneath the ragdoll, so gameplay plays a fall or brace clip for the muscles
   // to reach for. 0 is limp at once, whatever the strength.
   float FadeTime = 0.5f;
   // Falling: where the pelvis lies relative to the character, in metres in the
   // character's own space (X and Z; Y is ignored): the Transform follows the pelvis so that the
   // pelvis stays at this offset from it. Zero keeps the character under the pelvis. Gameplay sets
   // it, with the character's rotation, to where its get-up clip's first frame has the pelvis,
   // a frame before it changes Mode, so that the get-up starts with the clip's body lying where the
   // ragdoll's does, rather than sliding there over BlendOutTime. The pose is written relative to
   // the character each frame, so changing it moves nothing on screen.
   rtm::vector4f FollowOffset = rtm::vector_zero();

   // Runtime state, written by the RagdollSystem and not saved.

   // How much of the pose is the ragdoll's: 0 while Animated, 1 while Powered or Falling, and in
   // between while blending.
   float Weight = 0.0f;
   // Powered: the share of Strength in use, from HitStrength just after a hit back to 1.
   float Recovery = 1.0f;
   // Powered: how far the centre of the simulated bone furthest from the animation is from it, in metres.
   float Deviation = 0.0f;
   // Falling: the share of the strength left, from 1 as the fall starts to 0 after FadeTime.
   float Tone = 0.0f;
   // Falling: whether the engine started this fall, which then has KnockdownStrength, not Strength.
   bool IsKnockedDown = false;
};

}
