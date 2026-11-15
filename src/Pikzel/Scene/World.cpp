#include "Pikzel/Scene/World.h"

#include <algorithm>
#include <utility>

namespace Pikzel {

World::World(AssetManager& assets, std::vector<InputAction> actions)
: m_Animation(assets)
, m_InputMap(std::move(actions)) {}


void World::SetScene(Scene scene) {
   // Released before the new scene loads, so that assets only the old scene used are not kept
   // loaded alongside the new scene's while it loads.
   m_Animation.ReleaseAssets();
   m_Scene = std::move(scene);
   ClearRuntimeState();
   m_Animation.LoadAssets(m_Scene);
   m_Animation.Update(m_Scene, 0.0f, false);
   m_Scene.UpdateWorldTransforms();
}


void World::Update(InputFrame input, const float deltaTime) {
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

   // 3. Gameplay will run here, when the world is simulating and advancing.

   // 4. Animation. Root motion is applied only while simulating, and the animation system is told
   // so, as it changes where IK targets are taken to (see "IK" in AnimationSystem.h).
   const bool willApplyRootMotion = m_IsSimulating && isAdvancing;
   m_Animation.Update(m_Scene, m_DeltaTime, willApplyRootMotion);

   // 5. Root motion.
   if (willApplyRootMotion) {
      m_Animation.ApplyRootMotion(m_Scene);
   }

   // 6. Transforms.
   m_Scene.UpdateWorldTransforms();
}


void World::SetSimulating(const bool isSimulating) {
   if (!isSimulating) {
      ClearRuntimeState();
   }
   m_IsSimulating = isSimulating;
}


bool World::IsSimulating() const {
   return m_IsSimulating;
}


void World::SetPaused(const bool isPaused) {
   m_IsPaused = isPaused;
   m_IsStepRequested = false;
}


bool World::IsPaused() const {
   return m_IsPaused;
}


void World::Step() {
   m_IsStepRequested = m_IsPaused;
}


void World::ResumeInput() {
   m_IsInputResuming = true;
}


void World::SetInputActions(std::vector<InputAction> actions) {
   m_InputMap = InputMap(std::move(actions));
}


float World::GetDeltaTime() const {
   return m_DeltaTime;
}


Scene& World::GetScene() {
   return m_Scene;
}


const Scene& World::GetScene() const {
   return m_Scene;
}


AnimationSystem& World::GetAnimation() {
   return m_Animation;
}


const AnimationSystem& World::GetAnimation() const {
   return m_Animation;
}


CameraSystem& World::GetCameras() {
   return m_Cameras;
}


const CameraSystem& World::GetCameras() const {
   return m_Cameras;
}


const InputState& World::GetInput() const {
   return m_Input;
}


const InputMap& World::GetInputMap() const {
   return m_InputMap;
}


void World::ClearRuntimeState() {
   m_Cameras.Clear();
   m_IsPaused = false;
   m_IsStepRequested = false;
   m_DeltaTime = 0.0f;
}

}
