#pragma once

#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/GameplaySystem.h"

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
// Nothing stops the camera passing through walls: without physics there is nothing to test
// against. A spring arm, which pulls the camera in when something is between it and the pivot,
// comes with collision queries.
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

   // Runtime state, not saved.

   // The angle the camera sits at round the pivot, about +Y: at zero it is on the pivot's +Z side,
   // looking towards -Z.
   float Yaw = 0.0f;
   // The angle the camera sits at above the pivot.
   float Pitch = 0.0f;
   // Whether Yaw and Pitch have been taken from where the camera was placed.
   bool IsOrbitStarted = false;
};

// Places every ThirdPersonCamera (see above), in LateUpdate.
class ThirdPersonCameraSystem : public GameplaySystem {
public:
   void LateUpdate(GameplayContext& context) override;
};

}
