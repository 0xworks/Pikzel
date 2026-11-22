#pragma once

namespace Pikzel {

class CameraSystem;
class InputMap;
class InputState;
class PhysicsWorld;
class RagdollSystem;
class Scene;

// What a gameplay system is given each frame: the scene to read and change, the frame's input, the
// camera stack, the physics world and its ragdolls, and how far the clock advanced. It is what
// gameplay code is allowed to touch, and no more: a system cannot replace the scene, pause the
// world or reload assets from here.
struct GameplayContext {
   Scene& scene;
   // The game's input actions ("Move", "Jump"), which gameplay should read (see Input/InputMap.h).
   const InputMap& actions;
   // The raw input the actions were worked out from, for the odd thing that is not an action,
   // such as a debug key.
   const InputState& input;
   CameraSystem& cameras;
   // For queries (what a ray hits, what is near), for pushing bodies, and for what happened in
   // the simulation: sensors entered, contacts begun (GetEvents, see Physics/PhysicsEvents.h).
   // In Update it shows the simulation as of the last frame, as gameplay runs before physics; in
   // LateUpdate, as of this frame's physics step, with this frame's events.
   PhysicsWorld& physics;
   // For characters' ragdolls: which bone a hit named, pushing bones, blasts, and which way a
   // fallen character faces (see Scene/RagdollSystem.h). Ragdolls are switched on and off through
   // their Ragdoll components.
   RagdollSystem& ragdolls;
   // How far the clock advanced this frame, in seconds (see World::GetDeltaTime). Gameplay does
   // not run while the world is paused, so this is the frame's length, or one step's.
   float deltaTime = 0.0f;
};

// Code that runs the game: reads input, decides what happens and changes the scene to match.
//
// A World runs its gameplay systems at two points in each frame (see World.h):
//
//  - Update, before animation, so that what a system sets (an Animator's inputs, a character's
//    Transform) shows in the same frame. Most gameplay belongs here.
//  - LateUpdate, after animation has moved characters by their root motion, and before world
//    transforms are worked out. For code that follows where things ended up this frame, such as
//    a camera that follows a character. Run in Update, it would follow where the character was
//    before the animation moved it, and trail a frame behind.
//
// Systems run in the order they were added to the world, at each point.
//
// Systems work on components: a system that moves characters looks for every entity with its
// component and moves it, rather than being attached to one entity. Its settings live in the
// component, so they are saved with the scene and edited like any other component, and the
// system keeps no state of its own unless it has to. State that a system does keep outside the
// scene is runtime state (see World.h), which Reset forgets.
//
// Why an interface? A world runs systems it did not write: the engine's own (see
// Gameplay/GameplaySystems.h), a game's, and the system that runs C# scripts
// (Scripting/ScriptSystem.h), which is one more system to the world. Each is a different implementation of the same two calls.
class GameplaySystem {
public:
   virtual ~GameplaySystem() = default;

   virtual void Update([[maybe_unused]] GameplayContext& context) {}
   virtual void LateUpdate([[maybe_unused]] GameplayContext& context) {}

   // Forgets anything the system keeps outside the scene, as when play stops or the scene is
   // replaced, so that the next frame starts as from a freshly loaded scene. A system that keeps
   // nothing has nothing to do. The world resets its systems before it replaces the scene, so the
   // scene they last ran against is still there.
   virtual void Reset() {}
};

}
