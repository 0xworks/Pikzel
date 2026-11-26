#pragma once

#include <array>
#include <string>
#include <vector>

namespace Pikzel {

// One chain of a JiggleBones component: the joints from Start down to End, each the parent of the
// next. Start is pinned where the animation puts it, and swings; everything below it lags, sags
// and settles (see Animation/JiggleChain.h).
//
// The chain's last bone runs from End to a tip that the skeleton has no joint for: it continues
// the bone above End, as long, turned as End is turned from it. A rig with end joints (a leaf
// joint at the end of each tail or ear, as many exporters add) does best to end the chain at one,
// so that the tip is where the rig's own last bone ends.
struct JiggleBonesChain {
   std::string Start;
   std::string End;
   // How stiff the chain is: the natural frequency of its tip's spring, in Hz. The springs nearer
   // Start are stiffer, so that the chain swings about Start rather than kinking at it.
   float Frequency = 3.0f;
   // How quickly the swinging dies away: 0 never, 1 without overshooting.
   float DampingRatio = 0.3f;
   // How much the chain sags under gravity, as a fraction of the world's 9.81 m/s².
   float GravityScale = 0.5f;
   // How far each bone may swing from where the animation points it, in radians.
   float MaxAngle = 1.0f;
   // The radius of each joint, for the component's colliders, in metres.
   float Radius = 0.02f;
};

// A sphere or capsule on a joint that the chains' joints are kept out of: the head, for ears; the
// thighs, for a tail. It lies between Start and End, offsets from the joint along the joint's own
// axes, in metres; with both the same it is a sphere.
struct JiggleBonesCollider {
   std::string Joint;
   std::array<float, 3> Start = {0.0f, 0.0f, 0.0f};
   std::array<float, 3> End = {0.0f, 0.0f, 0.0f};
   float Radius = 0.1f;
};

// Secondary motion for a character's tails, ears, hair or anything else its animation carries
// without moving: each chain is simulated as a chain of damped springs following the animated
// pose, so that it lags when the character moves, swings when it stops and sags under gravity
// (see Scene/JiggleSystem.h). It goes on the character, the entity with the Animator, and finds
// its skeleton the same way (see FindAnimatedSkeleton).
struct JiggleBones {
   std::vector<JiggleBonesChain> Chains;
   std::vector<JiggleBonesCollider> Colliders;
   // How far a chain's start may move in one update, in metres, before the chain is taken to have
   // teleported, and put back at rest in the animated pose rather than swinging after it.
   float ResetDistance = 1.0f;
   // How much of the simulation shows, from 0 (the animation as it is) to 1.
   float Weight = 1.0f;
};

}
