#pragma once

#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/GameplaySystem.h"

#include <rtm/types.h>

#include <string>

namespace Pikzel {

// A camera that orbits an entity, usually the player's character, turned by the look input.
//
// It goes on an entity with a Camera. The camera stays Distance from a pivot Height above the
// target's origin, and looks at the pivot. The look input turns it around the pivot: across to
// orbit (yaw), and up and down to raise and lower it (pitch), within MinPitch and MaxPitch.
//
// Where the camera starts is where it was placed. On its first frame it takes its yaw and pitch
// from the direction it sits in from the pivot, so a camera placed behind and above the character
// in the editor starts behind and above it. Only the direction is taken: the distance is always
// Distance.
//
// The camera is placed in LateUpdate, after root motion has moved the target, so it follows
// where the character is this frame rather than trailing a frame behind.
//
// A spring arm keeps walls out of the view: a sphere of ProbeRadius is cast from the pivot out
// to where the camera would be, and the camera is pulled in to where the sphere first touches
// anything other than the target. It is pulled in at once, since a single frame inside a wall
// shows, and eases back out over ArmReturnTime when the way clears, so that a pillar passing
// between camera and character does not make the view jump twice.
//
// The pivot may trail the target, by FollowTime across and VerticalFollowTime up and down, to
// soften a character's bob, its landings and the hop of a vault. Each is the time constant of an
// exponential approach: every FollowTime, the pivot closes about two thirds of the gap.
struct ThirdPersonCamera {
   // The entity to orbit, by Id. A camera with no target, or whose target is gone, stays where
   // it is.
   Id Target;
   // From the pivot to the camera, in metres.
   float Distance = 4.0f;
   // From the target's origin up to the pivot, in metres: about shoulder height for a person.
   float Height = 1.5f;
   // The lowest and highest the camera goes, as angles above the pivot, in radians: negative
   // looks up from below it. Kept short of a quarter turn, where looking straight down leaves
   // which way is forward undefined.
   float MinPitch = -0.6f;
   float MaxPitch = 1.2f;
   // The input action that turns the camera: a Delta2D (see Input/InputMap.h), +X turning it right
   // and +Y looking up. Empty, or not defined by the project, for a camera that does not turn.
   std::string LookAction = "Look";
   // Whether looking up lowers the camera (the default) or raises it.
   bool IsPitchInverted = false;
   // The radius of the sphere the spring arm casts, in metres: a little more than the camera's
   // near plane, so that the near plane never reaches into a wall. 0 turns the spring arm off.
   float ProbeRadius = 0.2f;
   // How quickly the arm eases back out to Distance once nothing is in the way, as a time
   // constant in seconds. 0 snaps it back.
   float ArmReturnTime = 0.25f;
   // How far the pivot trails the target, as time constants in seconds: across (X and Z) and up
   // and down (Y). 0 follows exactly.
   float FollowTime = 0.0f;
   float VerticalFollowTime = 0.0f;

   // Runtime state, not saved.

   // The angle the camera sits at round the pivot, about +Y: at zero it is on the pivot's +Z side,
   // looking towards -Z.
   float Yaw = 0.0f;
   // The angle the camera sits at above the pivot.
   float Pitch = 0.0f;
   // Whether Yaw and Pitch have been taken from where the camera was placed, and the pivot and
   // arm started where they belong.
   bool IsOrbitStarted = false;
   // The pivot as it trails the target, in world space. A float3f, unaligned, so that the
   // component is not padded out to a vector's alignment.
   rtm::float3f Pivot = {};
   // How far out the spring arm is now, from the pivot: Distance, unless something is in the
   // way or it is easing back out.
   float ArmLength = 0.0f;
};

// Places every ThirdPersonCamera (see above), in LateUpdate.
class ThirdPersonCameraSystem : public GameplaySystem {
public:
   void LateUpdate(GameplayContext& context) override;
};

}
