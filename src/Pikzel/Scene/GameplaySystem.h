#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/RenderQuality.h"

#include <cstdint>

namespace Pikzel {

class AnimationSystem;
class AudioSystem;
class CameraSystem;
class InputMap;
class InputState;
class PhysicsWorld;
class RagdollSystem;
class Scene;
class UiContext;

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
   // For skeletons' joints by name (FindSkeleton), as procedural animation needs. Poses are
   // written through SkeletonPose::JointOverrides, which the animation system applies after it
   // has posed the skeleton (see Scene/Components/SkeletonPose.h).
   AnimationSystem& animation;
   // For playing sounds from AudioEmitters (Play, Stop; see Scene/AudioSystem.h).
   AudioSystem& audio;
   // For drawing the game's UI this frame: text, images and rectangles (see UI/UiContext.h).
   UiContext& ui;
   // The world's time scale (see "Time scale" in World.h). Gameplay may set it, to slow the game
   // down or speed it up; the change takes effect from the next frame's clock, as this frame's
   // times have already been worked out. Not negative, and finite: World::SetTimeScale checks.
   float& timeScale;
   // Whether the game should end (see "Quitting" in World.h). Gameplay sets it to ask, such as from
   // a menu's Quit button; the program running the world ends the game after the frame.
   bool& isQuitRequested;
   // Whether the game fills the screen (see "Full screen" in World.h). Gameplay sets it to change
   // that, such as from a settings menu; the program running the world changes its window to match
   // after the frame.
   bool& isFullscreen;
   // How well the game is drawn (see "Quality" in World.h). Gameplay sets it to change that, such as
   // from a settings menu; the program running the world draws the frame with it.
   RenderQuality& renderQuality;
   // The scene the game should change to (see "Changing scene" in World.h), or null for none.
   // Gameplay sets it to ask, such as from a level's Next button; the program running the world
   // loads the scene after the frame.
   AssetId& requestedScene;
   // How far the clock advanced this frame, in seconds (see World::GetDeltaTime): the frame's
   // length, or one step's, times the time scale. Gameplay does not run while the world is paused.
   float deltaTime = 0.0f;
   // The same, before the time scale: what deltaTime would be at a scale of 1. For what should
   // keep its pace whatever the game's speed, such as a menu's animation.
   float unscaledDeltaTime = 0.0f;
   // The world's fixed step (see "The fixed step" in World.h): fixedStepCount steps of
   // fixedDeltaTime seconds each are due this frame, which a system takes, in order, before its
   // frame's work. fixedStepFraction is how far the clock is into the next step, from 0 to 1, for
   // drawing what the steps moved between its last two positions.
   float fixedDeltaTime = 0.0f;
   int32_t fixedStepCount = 0;
   float fixedStepFraction = 0.0f;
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
// Code that must step at a fixed rate (a simulation of its own, logic that must come out the same
// whatever the frame rate) takes the frame's fixed steps itself, at the start of Update: the
// context says how many are due (fixedStepCount) and how long each is (see "The fixed step" in
// World.h). The world does not call a third function once per step, so that a system is still
// called once a frame: the script system hands every step of every script to managed code in one
// call (see "Batching" in docs/Scripting.md), rather than crossing the boundary once a step.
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
