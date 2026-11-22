#include "Pikzel/Scene/World.h"
#include "Pikzel/Core/Profiler.h"

#include <algorithm>
#include <utility>

namespace Pikzel {

World::World(AssetManager& assets, JobPool& jobs, std::vector<InputAction> actions)
: m_Animation(assets, jobs)
, m_Ragdolls(assets)
, m_FootPlacement(jobs)
, m_Physics(jobs)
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
   m_Scene = std::move(scene);
   m_Animation.LoadAssets(m_Scene);
   m_Ragdolls.LoadAssets(m_Scene);
   m_Animation.Update(m_Scene, 0.0f, false);
   m_Scene.UpdateWorldTransforms();
}


void
World::Update(InputFrame input, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   // 1. Clock.
   const float frameTime = std::clamp(deltaTime, 0.0f, MaxDeltaTime);
   const bool isAdvancing = !m_IsPaused || m_IsStepRequested;
   if (!m_IsPaused) {
      m_DeltaTime = frameTime;
   } else if (m_IsStepRequested) {
      m_DeltaTime = StepDeltaTime;
   } else {
      m_DeltaTime = 0.0f;
   }
   m_IsStepRequested = false;

   // 2. Input. Rate-based input actions, such as a stick turning a camera, are scaled by the
   // frame's real length rather than the clock's, which is zero while paused (see "Delta actions"
   // in Input/InputMap.h).
   if (m_IsInputResuming) {
      m_Input.Resume(std::move(input));
      m_InputMap.Resume(m_Input, frameTime);
      m_IsInputResuming = false;
   } else {
      m_Input.Update(std::move(input));
      m_InputMap.Update(m_Input, frameTime);
   }

   // 3. Gameplay, only while simulating and advancing: previewing changes nothing, and paused,
   // nothing moves.
   const bool isRunningGame = m_IsSimulating && isAdvancing;
   GameplayContext context{.scene = m_Scene, .actions = m_InputMap, .input = m_Input, .cameras = m_Cameras, .physics = m_Physics, .ragdolls = m_Ragdolls, .deltaTime = m_DeltaTime};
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
      m_Physics.Update(m_Scene, m_DeltaTime);
      // Sockets follow joints, and the ragdolls may have moved some since animation placed them.
      const bool isRagdollPosed = m_Ragdolls.UpdateAfterPhysics(m_Scene, m_Physics, m_DeltaTime);
      // 6c. Foot placement, which needs the physics world for its rays, so not while previewing.
      const bool isFootPlaced = m_FootPlacement.Update(m_Scene, m_Animation, m_Physics, m_DeltaTime);
      if (isRagdollPosed || isFootPlaced) {
         m_Animation.UpdateSockets(m_Scene);
      }
   }

   // 7. Late gameplay.
   if (isRunningGame) {
      PKZL_PROFILE_SCOPE("Late gameplay");
      for (const std::unique_ptr<GameplaySystem>& system : m_GameplaySystems) {
         system->LateUpdate(context);
      }
   }

   // 8. Transforms.
   m_Scene.UpdateWorldTransforms();
}


void
World::SetSimulating(const bool isSimulating) {
   if (!isSimulating) {
      ClearRuntimeState();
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
   m_InputMap = InputMap(std::move(actions));
}


float
World::GetDeltaTime() const {
   return m_DeltaTime;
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


RagdollSystem&
World::GetRagdolls() {
   return m_Ragdolls;
}


const RagdollSystem&
World::GetRagdolls() const {
   return m_Ragdolls;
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


void
World::ClearRuntimeState() {
   m_Cameras.Clear();
   m_Ragdolls.Clear();
   m_FootPlacement.Clear();
   m_Physics.Clear();
   for (const std::unique_ptr<GameplaySystem>& system : m_GameplaySystems) {
      system->Reset();
   }
   m_IsPaused = false;
   m_IsStepRequested = false;
   m_DeltaTime = 0.0f;
}

}
