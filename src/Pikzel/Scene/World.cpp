#include "Pikzel/Scene/World.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/UI/UiInputActions.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Pikzel {

World::World(AssetManager& assets, JobPool& jobs, std::vector<InputAction> actions)
: m_Animation(assets, jobs)
, m_Ragdolls(assets)
, m_CollisionMeshes(assets)
, m_FootPlacement(jobs)
, m_Jiggle(jobs)
, m_Physics(jobs)
, m_Audio(assets)
, m_Ui(assets)
, m_UiInputMap(MakeUiInputActions(actions))
, m_InputMap(std::move(actions)) {}


void
World::SetScene(Scene scene) {
   PKZL_PROFILE_FUNCTION();
   // Cleared while the old scene is still there, as gameplay systems may tidy up against it
   // (scripts get OnDestroy, see Scripting/ScriptSystem.h).
   ClearRuntimeState();
   // Released before the new scene loads, so that assets only the old scene used are not kept
   // loaded alongside the new scene's while it loads.
   m_Animation.ReleaseAssets();
   m_Ragdolls.ReleaseAssets();
   m_CollisionMeshes.ReleaseAssets();
   m_Audio.ReleaseAssets();
   m_Scene = std::move(scene);
   m_Animation.LoadAssets(m_Scene);
   m_Ragdolls.LoadAssets(m_Scene);
   m_CollisionMeshes.LoadAssets(m_Scene);
   m_Audio.LoadAssets(m_Scene);
   m_Animation.Update(m_Scene, 0.0f, false);
   m_Scene.UpdateWorldTransforms();
}


void
World::InvalidateAssets(const std::span<const AssetId> ids) {
   m_Animation.InvalidateAssets(ids);
   m_Ragdolls.InvalidateAssets(ids);
   m_CollisionMeshes.InvalidateAssets(ids);
   m_FootPlacement.InvalidateAssets(ids);
   m_Jiggle.InvalidateAssets(ids);
   m_Ui.InvalidateAssets(ids);
   m_Audio.InvalidateAssets(ids);
}


void
World::Update(InputFrame input, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   // 1. Clock. The scaled frame is limited too, so that a scale above 1 cannot throw the scene
   // further ahead than an unscaled long frame would (see "Time scale" in World.h).
   const float frameTime = std::clamp(deltaTime, 0.0f, MaxDeltaTime);
   const bool isAdvancing = !m_IsPaused || m_IsStepRequested;
   if (!m_IsPaused) {
      m_UnscaledDeltaTime = frameTime;
   } else if (m_IsStepRequested) {
      m_UnscaledDeltaTime = StepDeltaTime;
   } else {
      m_UnscaledDeltaTime = 0.0f;
   }
   m_DeltaTime = std::min(m_UnscaledDeltaTime * m_TimeScale, MaxDeltaTime);
   m_IsStepRequested = false;

   // 2. Input. Rate-based input actions, such as a stick turning a camera, are scaled by the
   // frame's real length rather than the clock's, which is zero while paused (see "Delta actions"
   // in Input/InputMap.h).
   if (m_IsInputResuming) {
      m_Input.Resume(std::move(input));
      m_InputMap.Resume(m_Input, frameTime);
      m_UiInputMap.Resume(m_Input, frameTime);
      m_IsInputResuming = false;
   } else {
      m_Input.Update(std::move(input));
      m_InputMap.Update(m_Input, frameTime);
      m_UiInputMap.Update(m_Input, frameTime);
   }

   // 3. Gameplay, only while simulating and advancing: previewing changes nothing, and paused,
   // nothing moves.
   const bool isRunningGame = m_IsSimulating && isAdvancing;

   // The fixed steps due this frame (see "The fixed step" in World.h), counted only while the
   // game runs, so that none build up while previewing or paused. Past the limit, the time of
   // the steps not taken is dropped, keeping only how far the clock is into the next step.
   m_FixedStepCount = 0;
   if (isRunningGame) {
      m_FixedAccumulator += m_DeltaTime;
      const int32_t dueCount = static_cast<int32_t>(m_FixedAccumulator / m_FixedDeltaTime);
      m_FixedStepCount = std::min(dueCount, MaxFixedStepsPerFrame);
      // Rounding can take a hair too much, which would read as a step's worth of negative time.
      m_FixedAccumulator = std::max(m_FixedAccumulator - static_cast<float>(dueCount) * m_FixedDeltaTime, 0.0f);
   }

   // The UI's frame begins only when gameplay will draw it, so that a paused game keeps showing
   // its last frame's UI. Navigation repeats by the frame's real length, so that a menu still
   // works with the game frozen at a time scale of 0.
   if (isRunningGame) {
      m_Ui.BeginFrame(MakeUiInput(), frameTime);
   }

   GameplayContext context{
      .scene = m_Scene,
      .actions = m_InputMap,
      .input = m_Input,
      .cameras = m_Cameras,
      .physics = m_Physics,
      .ragdolls = m_Ragdolls,
      .animation = m_Animation,
      .audio = m_Audio,
      .ui = m_Ui,
      .timeScale = m_TimeScale,
      .isQuitRequested = m_IsQuitRequested,
      .isFullscreen = m_IsFullscreen,
      .renderQuality = m_RenderQuality,
      .requestedScene = m_RequestedScene,
      .deltaTime = m_DeltaTime,
      .unscaledDeltaTime = m_UnscaledDeltaTime,
      .fixedDeltaTime = m_FixedDeltaTime,
      .fixedStepCount = m_FixedStepCount,
      .fixedStepFraction = std::clamp(m_FixedAccumulator / m_FixedDeltaTime, 0.0f, 1.0f),
   };
   if (isRunningGame) {
      PKZL_PROFILE_SCOPE("Gameplay");
      for (const std::unique_ptr<GameplaySystem>& system : m_GameplaySystems) {
         system->Update(context);
      }
   }

   // 4. Animation. Root motion is applied only while the game runs, and the animation system is
   // told so, as it changes where IK targets are taken to (see "IK" in AnimationSystem.h).
   m_Animation.Update(m_Scene, m_DeltaTime, isRunningGame);

   // 5. Root motion.
   if (isRunningGame) {
      m_Animation.ApplyRootMotion(m_Scene);
   }

   // 6a, 6 and 6b. Ragdolls, physics and ragdolls again. While paused they still run, with no time
   // passing, to catch up with anything moved in the meantime (see "Pausing and stepping" in
   // World.h). Ragdolls are runtime state, so previewing builds none.
   if (m_IsSimulating) {
      m_Ragdolls.UpdateBeforePhysics(m_Scene, m_Physics, m_DeltaTime);
      m_CollisionMeshes.Update(m_Scene, m_Physics);
      m_Physics.Update(m_Scene, m_DeltaTime);
      // Sockets follow joints, and the ragdolls may have moved some since animation placed them.
      const bool isRagdollPosed = m_Ragdolls.UpdateAfterPhysics(m_Scene, m_Physics, m_DeltaTime);
      // 6c. Foot placement, which needs the physics world for its rays, so not while previewing.
      const bool isFootPlaced = m_FootPlacement.Update(m_Scene, m_Animation, m_Ragdolls, m_Physics, m_DeltaTime);
      if (isRagdollPosed || isFootPlaced) {
         m_Animation.UpdateSockets(m_Scene);
      }
   }

   // 6d. Jiggle bones, while previewing too: they need no physics, and change only poses.
   if (m_Jiggle.Update(m_Scene, m_Animation, m_DeltaTime)) {
      m_Animation.UpdateSockets(m_Scene);
   }

   // 7. Late gameplay.
   if (isRunningGame) {
      PKZL_PROFILE_SCOPE("Late gameplay");
      for (const std::unique_ptr<GameplaySystem>& system : m_GameplaySystems) {
         system->LateUpdate(context);
      }
      m_Ui.EndFrame();
   }

   // 8. Transforms.
   m_Scene.UpdateWorldTransforms();

   // 9. Audio.
   if (m_IsSimulating) {
      m_Audio.Update(m_Scene, m_Cameras, m_DeltaTime, isRunningGame);
   }
}


void
World::SetSimulating(const bool isSimulating) {
   if (!isSimulating) {
      ClearRuntimeState();
      // Kept by ClearRuntimeState, which changing scene during play does too: the player's volumes
      // should outlast a level.
      m_Audio.ResetBuses();
   }
   m_IsSimulating = isSimulating;
}


bool
World::IsSimulating() const {
   return m_IsSimulating;
}


void
World::SetPaused(const bool isPaused) {
   m_IsPaused = isPaused;
   m_IsStepRequested = false;
}


bool
World::IsPaused() const {
   return m_IsPaused;
}


void
World::Step() {
   m_IsStepRequested = m_IsPaused;
}


void
World::ResumeInput() {
   m_IsInputResuming = true;
}


void
World::AddGameplaySystem(std::unique_ptr<GameplaySystem> system) {
   m_GameplaySystems.push_back(std::move(system));
}


void
World::SetInputActions(std::vector<InputAction> actions) {
   m_UiInputMap = InputMap(MakeUiInputActions(actions));
   m_InputMap = InputMap(std::move(actions));
}


float
World::GetDeltaTime() const {
   return m_DeltaTime;
}


bool
World::SetTimeScale(const float timeScale) {
   if (!std::isfinite(timeScale) || timeScale < 0.0f) {
      return false;
   }
   m_TimeScale = timeScale;
   return true;
}


float
World::GetTimeScale() const {
   return m_TimeScale;
}


bool
World::IsQuitRequested() const {
   return m_IsQuitRequested;
}


void
World::RequestQuit(const bool isRequested) {
   m_IsQuitRequested = isRequested;
}


AssetId
World::GetRequestedScene() const {
   return m_RequestedScene;
}


void
World::RequestScene(const AssetId scene) {
   m_RequestedScene = scene;
}


bool
World::IsFullscreen() const {
   return m_IsFullscreen;
}


void
World::SetFullscreen(const bool isFullscreen) {
   m_IsFullscreen = isFullscreen;
}


RenderQuality
World::GetRenderQuality() const {
   return m_RenderQuality;
}


void
World::SetRenderQuality(const RenderQuality quality) {
   m_RenderQuality = quality;
}


bool
World::SetFixedDeltaTime(const float fixedDeltaTime) {
   // Written so that NaN fails too.
   if (!(fixedDeltaTime >= MinFixedDeltaTime && fixedDeltaTime <= MaxFixedDeltaTime)) {
      return false;
   }
   m_FixedDeltaTime = fixedDeltaTime;
   return true;
}


float
World::GetFixedDeltaTime() const {
   return m_FixedDeltaTime;
}


int32_t
World::GetFixedStepCount() const {
   return m_FixedStepCount;
}


Scene&
World::GetScene() {
   return m_Scene;
}


const Scene&
World::GetScene() const {
   return m_Scene;
}


AnimationSystem&
World::GetAnimation() {
   return m_Animation;
}


const AnimationSystem&
World::GetAnimation() const {
   return m_Animation;
}


CameraSystem&
World::GetCameras() {
   return m_Cameras;
}


const CameraSystem&
World::GetCameras() const {
   return m_Cameras;
}


FootPlacementSystem&
World::GetFootPlacement() {
   return m_FootPlacement;
}


const FootPlacementSystem&
World::GetFootPlacement() const {
   return m_FootPlacement;
}


JiggleSystem&
World::GetJiggle() {
   return m_Jiggle;
}


const JiggleSystem&
World::GetJiggle() const {
   return m_Jiggle;
}


AudioSystem&
World::GetAudio() {
   return m_Audio;
}


const AudioSystem&
World::GetAudio() const {
   return m_Audio;
}


RagdollSystem&
World::GetRagdolls() {
   return m_Ragdolls;
}


const RagdollSystem&
World::GetRagdolls() const {
   return m_Ragdolls;
}


CollisionMeshSystem&
World::GetCollisionMeshes() {
   return m_CollisionMeshes;
}


PhysicsWorld&
World::GetPhysics() {
   return m_Physics;
}


const PhysicsWorld&
World::GetPhysics() const {
   return m_Physics;
}


const InputState&
World::GetInput() const {
   return m_Input;
}


const InputMap&
World::GetInputMap() const {
   return m_InputMap;
}


UiContext&
World::GetUi() {
   return m_Ui;
}


const UiContext&
World::GetUi() const {
   return m_Ui;
}


UiInput
World::MakeUiInput() const {
   const CursorPosition cursor = m_Input.GetCursorPosition();
   return {
      .cursor = {static_cast<float>(cursor.x), static_cast<float>(cursor.y)},
      .isPointerDown = m_Input.IsMouseButtonDown(MouseButton::Left),
      .isPointerPressed = m_Input.IsMouseButtonPressed(MouseButton::Left),
      .isPointerReleased = m_Input.IsMouseButtonReleased(MouseButton::Left),
      .navigate = m_UiInputMap.GetAxis2D(UiNavigateAction),
      .isSubmitDown = m_UiInputMap.IsDown(UiSubmitAction),
      .isSubmitPressed = m_UiInputMap.IsPressed(UiSubmitAction),
      .isCancelPressed = m_UiInputMap.IsPressed(UiCancelAction),
   };
}


void
World::ClearRuntimeState() {
   m_Cameras.Clear();
   m_Ragdolls.Clear();
   m_FootPlacement.Clear();
   m_Jiggle.Clear();
   m_Physics.Clear();
   m_Audio.Clear();
   m_Ui.Clear();
   for (const std::unique_ptr<GameplaySystem>& system : m_GameplaySystems) {
      system->Reset();
   }
   // Joint overrides are runtime state that gameplay keeps in a component (see
   // SkeletonPose::JointOverrides). Unlike a camera's orbit, they are not something an entity
   // should keep when play stops: the skeleton should be animated again.
   m_Scene.Each<SkeletonPose>([](Entity, SkeletonPose& pose) {
      pose.JointOverrides.clear();
   });
   m_IsPaused = false;
   m_IsStepRequested = false;
   m_DeltaTime = 0.0f;
   m_UnscaledDeltaTime = 0.0f;
   m_TimeScale = 1.0f;
   m_IsQuitRequested = false;
   m_IsFullscreen = false;
   m_RenderQuality = RenderQuality::High;
   m_RequestedScene = {};
   m_FixedAccumulator = 0.0f;
   m_FixedStepCount = 0;
}

}
