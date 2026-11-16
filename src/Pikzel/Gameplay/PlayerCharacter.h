#pragma once

#include "Pikzel/Scene/GameplaySystem.h"

#include <numbers>
#include <string>

namespace Pikzel {

// Where the speed given to the animation graph comes from (see PlayerCharacter::SpeedInputSource).
enum class SpeedSource {
   // The speed the input asks for: PlayerCharacter::Speed.
   Requested,
   // How fast the character really moves forward over the ground, as physics measured it at the
   // last step (CharacterController::GroundVelocity). The requested speed without a controller.
   Measured
};

// A character the player steers: it turns to face the way the move input points, as seen from
// the camera, and moves that way at a walk, or a run while sprinting.
//
// It goes on the character's root, the entity with the Animator. There are two ways to move it:
//
//  - The animation moves it (the default). The system tells the animation graph how fast to go
//    (SpeedInput) and the clips' root motion carries the character forward, so the feet match
//    the ground.
//  - The system moves it, when the entity has no Animator or its Animator's IsRootMotionApplied
//    is off (clips made to play in place, or a character physics should have the last word on).
//    The system then moves the character at its speed, and the graph only shows it. With
//    SpeedInputSource = Measured, the graph is told how fast physics actually let the character
//    go, rather than how fast it was asked to: pushing a heavy crate, it walks slowly; running
//    into a wall, it stops; standing on a moving platform, it stands still.
//
// Directions are relative to the active camera (see CameraSystem), flattened onto the ground:
// pushing "Move" forward walks away from the camera, whichever way it looks. With no camera,
// forward is the world's -Z, the way an unturned camera looks.
//
// The character faces along its local +Z, the glTF convention for a model's front, and turns
// only about the world's +Y, so it stays upright. Its parent, if it has one, is assumed upright
// too: directions are worked out in the space its Transform is relative to.
//
// The character turns and speeds up gradually (TurnRate, Acceleration) rather than snapping,
// as a keyboard's input does. That also keeps the graph's blend space from popping when a key is
// pressed.
//
// On its own the character has no gravity or collision: it moves over a flat world at the height
// it starts at, wherever root motion takes it. Give it a CharacterController (see
// Physics/PhysicsComponents.h) as well, and physics takes the move this system and root motion
// ask for and resolves it against the world: the character walks into walls, up steps and off
// ledges. With a controller, the jump action also launches the character upwards at JumpSpeed
// while it is on the ground. The system works the same whichever kind of movement the controller
// has (kinematic or dynamic: see CharacterMovement).
struct PlayerCharacter {
   // The input actions it reads (see Input/InputMap.h): an Axis2D to move by, and Buttons to
   // sprint and to jump. An empty name, or one the project has not defined, reads as no input.
   std::string MoveAction = "Move";
   std::string SprintAction = "Sprint";
   std::string JumpAction = "Jump";

   // The Animator graph's Float input to set to the character's speed, in metres per second, for
   // a locomotion blend space whose samples are placed at the speeds of their clips. Empty to set
   // none.
   std::string SpeedInput = "Speed";
   // Which speed SpeedInput is set to. Measured suits a character the system moves (see above).
   // With root motion moving the character it would never start: standing still, it measures no
   // speed, so the graph plays the idle, whose root motion does not move it.
   SpeedSource SpeedInputSource = SpeedSource::Requested;
   // The graph trigger to fire when the jump action is pressed. Empty to fire none.
   std::string JumpTrigger = "Jump";

   // Speeds with the move input pushed all the way, in metres per second.
   float WalkSpeed = 1.5f;
   float RunSpeed = 4.5f;
   // How quickly the speed changes, in metres per second per second. Zero for no limit.
   float Acceleration = 8.0f;
   // How quickly the character turns to face the way it is going, in radians per second. Zero
   // for no limit.
   float TurnRate = 2.0f * std::numbers::pi_v<float>;
   // How fast a jump launches a character with a CharacterController upwards, in metres per
   // second. With gravity g, it rises JumpSpeed^2 / (2g): 4.5 m/s clears about a metre. Zero for no
   // jump.
   float JumpSpeed = 4.5f;

   // Runtime state, not saved.

   // How fast the character is asked to go, in metres per second, as it speeds up and slows down
   // towards what the input asks for.
   float Speed = 0.0f;
};

// Steers every PlayerCharacter (see above), in Update, before animation, so that the speed it
// gives the graph moves the character in the same frame.
class PlayerCharacterSystem : public GameplaySystem {
public:
   void Update(GameplayContext& context) override;
};

}
