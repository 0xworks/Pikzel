#pragma once

#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Renderer/RenderQuality.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/AudioSystem.h"
#include "Pikzel/Scene/CameraSystem.h"
#include "Pikzel/Scene/CollisionMeshSystem.h"
#include "Pikzel/Scene/FootPlacementSystem.h"
#include "Pikzel/Scene/GameplaySystem.h"
#include "Pikzel/Scene/JiggleSystem.h"
#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/UI/UiContext.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Pikzel {

class AssetManager;
class JobPool;

// A running scene: the scene, the runtime systems that update it, and the order they run in.
//
// Every program that runs a scene needs the same frame. A game reads its input, runs its gameplay,
// poses its characters, moves them by their animation's root motion, simulates physics, lets
// gameplay react to where everything ended up, and works out where everything is, in that order, each step reading what the one before it wrote. The editor
// does the same while it plays a scene, and a standalone player will too. If each program wrote the
// sequence out itself, the copies would drift apart, and a scene would behave differently in the
// editor than in the game. World is where the sequence is written once.
//
// Each Update runs these steps:
//
//  1. Clock. The frame's length is limited to MaxDeltaTime, so a long frame (a window dragged, a
//     breakpoint, assets compiling) does not throw the scene far ahead, and paused, it is zero
//     (see "Pausing and stepping" below). It is scaled by the time scale (see "Time scale"
//     below), and the fixed steps due this frame are counted (see "The fixed step" below).
//  2. Input. The frame of input becomes the current one (see Input/InputState.h), and the input
//     actions are worked out from it (see Input/InputMap.h).
//  3. Gameplay. Each gameplay system's Update, in the order the systems were added (see
//     GameplaySystem.h), each taking the frame's fixed steps first. It runs before animation,
//     so that what gameplay sets (an Animator's inputs, a character's Transform, a skeleton's
//     joint overrides) shows in the same frame.
//  4. Animation. Every skeleton is posed (see AnimationSystem::Update), and the joints gameplay
//     has overridden are set over the pose (see SkeletonPose::JointOverrides).
//  5. Root motion. Characters are moved by how far their animation moved them.
// 6a. Ragdolls, before physics. Ragdolls are switched on and off, built at the animated pose,
//     given the animated pose to follow while animated, and given their relaxed springs and soft
//     limits while simulated (see RagdollSystem::UpdateBeforePhysics).
//  6. Physics. The physics world is given the collision meshes colliders use (see
//     CollisionMeshSystem), and catches up with the scene, characters with a CharacterController
//     are moved as far as the world lets them towards where steps 3 and 5 put them, and the
//     simulation advances, moving dynamic bodies and ragdolls (see Physics/PhysicsWorld.h). After
//     root motion, so that physics has the final say on where characters go; before late
//     gameplay, so that a camera follows where a character really ended up.
// 6b. Ragdolls, after physics. Falling and powered ragdolls are written into their skeletons'
//     poses, falling characters moved after their pelvises, and the poses blended between ragdoll
//     and animation; then sockets follow the joints again (see RagdollSystem::UpdateAfterPhysics).
// 6c. Foot placement. Characters' feet are planted on the ground physics finds under them, the
//     pelvis lowered and the legs solved by IK, and sockets follow the joints again (see
//     FootPlacementSystem.h). Last of the steps that change poses, so that it sees where the
//     character controller really put each character, and the world as simulated this frame.
// 6d. Jiggle bones. Tails, ears and the like swing after the body (see JiggleSystem.h), and
//     sockets follow the joints again. After every other step that poses skeletons, so that the
//     chains follow where the body really ended up; unlike 6a to 6c, also while previewing, as it
//     needs no physics and changes nothing but poses.
//  7. Late gameplay. Each gameplay system's LateUpdate: for code that follows where characters
//     ended up this frame, such as a camera following one.
//  8. Transforms. Every entity's world transform is worked out (Scene::UpdateWorldTransforms), for
//     the renderer and for the next frame's gameplay.
//  9. Audio. Emitters start, and the sounds asked for this frame start playing (see
//     AudioSystem.h). Last, so that every sound gameplay asked for this frame is heard, and, with
//     spatial audio, from where its entity is drawn. Only while simulating: previewing plays no
//     sound.
//
// The game's UI is not a step of its own either: gameplay draws it, in steps 3 and 7, into the
// world's UiContext, whose frame begins just before step 3, with the input read in step 2, and
// ends after step 7, when the focus moves (see UI/UiContext.h). Only frames in which gameplay runs
// begin one, so while the world is paused the last frame's UI stays, as it was, for the program to
// draw over the scene (GetUi().GetDrawList()).
//
// Which camera the scene is seen from is not a step: the renderer asks the camera system for the
// active camera when it draws (see CameraSystem). Gameplay that switches cameras does it through
// the camera system during steps 3 and 7.
//
// The world owns its gameplay systems, but does not choose them: whoever makes the world adds
// them (AddGameplaySystem). The engine's own are added by AddAiSystems
// (AI/AiSystems.h) and AddGameplaySystems (Gameplay/GameplaySystems.h), which every program that
// runs scenes calls, so that a scene plays the same in each. A game adds its own after them.
//
// Simulating and previewing
// -------------------------
// A world simulates by default: it is a game, and runs every step. An editor editing a scene wants
// less. Clips should play, so that characters can be seen moving while the scene is put together,
// but nothing should change the scene being edited behind the back of undo: no gameplay, no root
// motion and no physics. That is previewing (SetSimulating(false)). It is a mode of the world,
// rather than the editor calling the animation system itself, so that the steps and their order
// stay written in one place.
//
// Runtime state is what the world keeps outside the scene's entities: the camera stack, the
// physics simulation and its ragdolls, the sounds playing, the clock's pause, and anything gameplay systems keep (see
// GameplaySystem::Reset). It is not saved with the scene. Changing the scene clears it, all but the
// volumes gameplay has given the audio buses, which are the player's choice and outlast a level.
// Stopping the simulation clears it all, so that an editor that restores a played
// scene's entities gets back a world that matches them. State that gameplay keeps in components
// (a camera's orbit, say) is part of the entities, and comes back with them.
//
// Pausing and stepping
// --------------------
// Paused, the clock stops for everything: animation holds where it was, gameplay does not run,
// the simulation does not advance and nothing moves. Physics still catches up with the scene, so
// that an entity dragged while paused takes its body with it. The scene is still posed and its
// transforms still worked out every frame, so an edit made while paused (a character dragged in
// the editor) shows. Step advances a paused world by one frame of StepDeltaTime, so that a problem
// can be watched frame by frame.
//
// Input keeps flowing while paused, at the frame's real length, so the input state never goes
// stale: whatever is held when the world resumes is already known to be held, not pressed.
//
// Time scale
// ----------
// The time scale multiplies how far the clock advances each frame: 0.1 plays the game at a tenth
// of its speed, 2 at double. Everything that moves by the clock is scaled alike, because it all
// reads the same scaled deltaTime: gameplay, the fixed steps, animation, physics, ragdolls and
// foot placement. Input is not scaled, and gameplay that should keep its pace whatever the game's
// speed reads GameplayContext::unscaledDeltaTime. A scaled frame is still limited to
// MaxDeltaTime, so a scale above 1 cannot make physics take an unbounded number of steps.
//
// A scale of 0 is not pausing. The game still runs every frame, with no time passing: gameplay
// updates (so a script can read input, and set the scale back), and the rest runs as when
// paused, with physics teleporting rather than sweeping whatever gameplay moves. Pausing is the
// editor's, or a debugger's, and stops gameplay too. Keeping them apart lets a game freeze itself
// (a hit-stop, a menu) while the editor's pause still freezes everything, and a paused game
// resumes at the speed it had. Step advances a paused world by StepDeltaTime times the scale: one
// frame of the game as it was running.
//
// The scale is runtime state: it goes back to 1 when play stops.
//
// Quitting
// --------
// Gameplay can ask for the game to end (GameplayContext::isQuitRequested, as a script's
// Application.Quit does), such as from a menu's Quit button. The world does not end anything
// itself: it only remembers the request, for the program running it to act on after the frame
// (IsQuitRequested). What ending means is the program's: a game's player closes, a headless run
// stops, and an editor stops playing and goes back to editing. The frame asked from runs to its
// end, so everything gameplay did in it is consistent. The request is runtime state, forgotten
// when play stops, so that an editor plays again from the start.
//
// Full screen
// -----------
// Gameplay can also read and change whether the game fills the screen (GameplayContext::
// isFullscreen, a script's Application.IsFullscreen), such as from a settings menu. The window is
// the program's, not the world's, so this works as quitting does: the world only holds the value.
// A program with a window tells the world before each Update whether it is full screen
// (SetFullscreen), and afterwards makes the window match what gameplay left (IsFullscreen). A
// program without one, or one that keeps its window as it is, such as an editor, ignores it, and
// gameplay's changes then have no effect beyond what it reads back. It is runtime state, false when
// play stops.
//
// Quality
// -------
// How well the game is drawn (RenderQuality) works the same way (GameplayContext::renderQuality, a
// script's Application.RenderQuality), as the renderer is the program's too: the program sets it
// before each Update, and draws the frame with what gameplay left. An editor, whose viewport has
// settings of its own, ignores it. It is High when play stops.
//
// Changing scene
// --------------
// Gameplay can ask for another scene to play in place of this one (GameplayContext::
// requestedScene, a script's Scene.Load), such as from a level's Next button. It works as
// quitting does: the world only remembers the request, by the scene's asset id, and the program
// running it loads the scene after the frame (GetRequestedScene) and makes it the world's
// (SetScene), which forgets the request with the rest of the runtime state. Loading is the
// program's because how it finds a scene is: a game's player loads the compiled asset, behind its
// loading screen, and an editor reads the scene's file. The frame asked from runs to its end.
// Asking again before then changes which scene is loaded; asking for the scene that is playing
// starts it afresh.
//
// The fixed step
// --------------
// Each frame, gameplay is told how many steps of a fixed length are due (see GameplaySystem.h),
// for code that must not depend on the frame rate: a simulation of its own, such as a Verlet rig,
// whose springs would be stiffer or softer with longer steps, or logic that must come out the same
// on every computer. The steps are counted as physics counts its own (see "The fixed time step" in
// Physics/PhysicsWorld.h): the frame's scaled time goes into an accumulator, and every whole step
// that fits is due, with the remainder carried over to the next frame. Only frames in which
// gameplay runs count, so nothing accumulates while previewing or paused.
//
// It is a gameplay clock, apart from physics' own. Physics' steps run in the physics step, after
// animation, interleaved with its own work (forces, characters, events) in ways that gameplay
// cannot be called back from part way through; and a project choosing its gameplay rate should
// not change how its bodies, springs and ragdolls behave, which are tuned to physics' rate. So
// gameplay's fixed steps all run in step 3, before animation, with nothing else moving between
// them. Its default length is physics', PhysicsWorld::FixedDeltaTime, at which both clocks take
// the same number of steps each frame, as both start empty when play starts and both accumulate
// the same scaled time. A project sets its own in its settings (fixedUpdateRate in
// Asset/ProjectSettings.h).
//
// A frame takes at most MaxFixedStepsPerFrame steps. More are due only if the steps are much
// shorter than a frame (a rate of hundreds a second); taking them all would make a slow frame
// slower, and the next one slower still, until the game stops. The time of the steps not taken is
// dropped, as the clock drops what is beyond MaxDeltaTime: the game slows down rather than stalls.
//
// Threading
// ---------
// Update runs on the calling thread, which must not be running a job itself, and the steps run one
// after another. A step may spread its own work across the world's job pool, and returns once that
// work is done, so the steps keep their order: animation poses characters in parallel (see
// "Threading" in AnimationSystem.h), and physics hands Box3D the pool (see Physics/PhysicsWorld.h).
class World {
public:
   // The longest frame the clock advances by, in seconds.
   static constexpr float MaxDeltaTime = 0.1f;
   // How far Step advances a paused world, in seconds: one frame at 60 Hz.
   static constexpr float StepDeltaTime = 1.0f / 60.0f;
   // The most fixed steps one frame takes (see "The fixed step" above). Enough for the default
   // rate at MaxDeltaTime, with room to spare.
   static constexpr int32_t MaxFixedStepsPerFrame = 8;
   // The shortest and longest fixed step SetFixedDeltaTime accepts, in seconds: 1000 and 1 a second.
   static constexpr float MinFixedDeltaTime = 0.001f;
   static constexpr float MaxFixedDeltaTime = 1.0f;

   // Assets are loaded through assets, and frame work (see "Threading" above) runs on jobs, both
   // of which must outlive the world. actions are the game's input actions, such as a project's
   // (see Asset/ProjectSettings.h).
   World(AssetManager& assets, JobPool& jobs, std::vector<InputAction> actions);

   World(const World&) = delete;
   World& operator=(const World&) = delete;
   World(World&&) = delete;
   World& operator=(World&&) = delete;

   // Makes scene the one that runs, in place of the last. The animation system forgets the old
   // scene's assets and loads the new one's, waiting until they have loaded, and the scene is posed
   // and its world transforms worked out, so that it is ready to draw before its first Update.
   // Clears the runtime state, which belonged to the old scene.
   //
   // The world's Scene stays the same object, and only its contents are replaced, so references
   // to it (GetScene) stay valid.
   void SetScene(Scene scene);

   // Has the world's systems forget the given assets, and what they worked out from them (such as
   // which joints of a skeleton a character's feet are), so that they are loaded again when next
   // needed: for after they have been recompiled. Sounds already playing are dealt with as
   // Scene/AudioSystem.h says. Call AssetManager::Invalidate as well.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Runs one frame (see above). input is this frame's input, such as a window's
   // (Window::ConsumeInputFrame). deltaTime is how long the last frame took, in seconds.
   void Update(InputFrame input, float deltaTime);

   // Whether every step runs (true, the default) or the world previews the scene, playing
   // animation without changing it (see "Simulating and previewing" above). Turning simulation off
   // clears the runtime state.
   void SetSimulating(bool isSimulating);
   bool IsSimulating() const;

   void SetPaused(bool isPaused);
   bool IsPaused() const;
   // Has the next Update of a paused world advance by StepDeltaTime. Does nothing unless paused.
   void Step();

   // Tells the world that the next Update's input follows a gap, during which the game did not see
   // the input: it resumes from that frame (see InputState::Resume) instead of comparing it with
   // the last.
   void ResumeInput();

   // Adds a gameplay system, to run after those already added (see GameplaySystem.h). Systems are
   // added once, when the world is made, rather than while it runs.
   void AddGameplaySystem(std::unique_ptr<GameplaySystem> system);

   // Replaces the input actions, as when the project's settings change.
   void SetInputActions(std::vector<InputAction> actions);

   // How far the clock advanced in the last Update, in seconds: zero while paused, and scaled by
   // the time scale. What gameplay moves things by.
   float GetDeltaTime() const;

   // The time scale (see "Time scale" above). SetTimeScale refuses, returning false, a scale that
   // is negative or not finite. The new scale applies from the next Update.
   bool SetTimeScale(float timeScale);
   float GetTimeScale() const;

   // Whether gameplay has asked for the game to end (see "Quitting" above), for the program to act
   // on after Update. Stays set until play stops, or RequestQuit(false).
   bool IsQuitRequested() const;
   void RequestQuit(bool isRequested = true);

   // The scene gameplay has asked to change to (see "Changing scene" above), for the program to
   // load after Update, or null if none has been. Stays set until the scene changes (SetScene),
   // play stops, or RequestScene({}).
   AssetId GetRequestedScene() const;
   void RequestScene(AssetId scene);

   // Whether the game is, or should be, full screen (see "Full screen" above): what the program set
   // before Update, as gameplay changed it.
   bool IsFullscreen() const;
   void SetFullscreen(bool isFullscreen);

   // How well the game is, or should be, drawn (see "Quality" above): what the program set before
   // Update, as gameplay changed it.
   RenderQuality GetRenderQuality() const;
   void SetRenderQuality(RenderQuality quality);

   // The length of the fixed step, in seconds (see "The fixed step" above), within
   // [MinFixedDeltaTime, MaxFixedDeltaTime]; SetFixedDeltaTime refuses, returning false, any
   // other. Changing it keeps the time accumulated towards the next step. Not runtime state: it
   // is the project's, and stays when play stops.
   bool SetFixedDeltaTime(float fixedDeltaTime);
   float GetFixedDeltaTime() const;
   // How many fixed steps the last Update took.
   int32_t GetFixedStepCount() const;

   Scene& GetScene();
   const Scene& GetScene() const;
   AnimationSystem& GetAnimation();
   const AnimationSystem& GetAnimation() const;
   CameraSystem& GetCameras();
   const CameraSystem& GetCameras() const;
   RagdollSystem& GetRagdolls();
   const RagdollSystem& GetRagdolls() const;
   CollisionMeshSystem& GetCollisionMeshes();
   FootPlacementSystem& GetFootPlacement();
   const FootPlacementSystem& GetFootPlacement() const;
   JiggleSystem& GetJiggle();
   const JiggleSystem& GetJiggle() const;
   // The audio system plays through no mixer until it is given one (AudioSystem::SetMixer), so a
   // world is silent unless its program has an audio device.
   AudioSystem& GetAudio();
   const AudioSystem& GetAudio() const;
   PhysicsWorld& GetPhysics();
   const PhysicsWorld& GetPhysics() const;
   const InputState& GetInput() const;
   const InputMap& GetInputMap() const;
   // The game's UI. The program tells it the size of the view it draws the game in
   // (UiContext::SetViewSize), and draws its draw list after each Update.
   UiContext& GetUi();
   const UiContext& GetUi() const;

private:
   // Forgets the runtime state (see above).
   void ClearRuntimeState();
   // The UI's input this frame, from the input state and the UI's actions.
   UiInput MakeUiInput() const;

   Scene m_Scene;
   AnimationSystem m_Animation;
   RagdollSystem m_Ragdolls;
   CollisionMeshSystem m_CollisionMeshes;
   FootPlacementSystem m_FootPlacement;
   JiggleSystem m_Jiggle;
   CameraSystem m_Cameras;
   PhysicsWorld m_Physics;
   AudioSystem m_Audio;
   UiContext m_Ui;
   InputState m_Input;
   // The UI's own actions (see UI/UiInputActions.h), apart from the game's, so that a project need
   // not define them.
   InputMap m_UiInputMap;
   InputMap m_InputMap;

   float m_DeltaTime = 0.0f;
   float m_UnscaledDeltaTime = 0.0f;
   float m_TimeScale = 1.0f;
   float m_FixedDeltaTime = PhysicsWorld::FixedDeltaTime;
   float m_FixedAccumulator = 0.0f;
   int32_t m_FixedStepCount = 0;
   bool m_IsSimulating = true;
   bool m_IsPaused = false;
   bool m_IsStepRequested = false;
   bool m_IsInputResuming = false;
   bool m_IsQuitRequested = false;
   bool m_IsFullscreen = false;
   RenderQuality m_RenderQuality = RenderQuality::High;
   AssetId m_RequestedScene;

   // Last, so that the systems are destroyed first, while everything they were given in their
   // context (the scene, the time scale) is still there: the script system ends its scripts
   // when it is destroyed, and they may still call the engine.
   std::vector<std::unique_ptr<GameplaySystem>> m_GameplaySystems;
};

}
