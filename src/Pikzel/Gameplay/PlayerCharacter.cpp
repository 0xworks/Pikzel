#include "Pikzel/Gameplay/PlayerCharacter.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/CameraSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Pikzel {

namespace {

// The ways a camera's view points along the ground, unit length, in world space.
struct GroundAxes {
   rtm::vector4f forward;
   rtm::vector4f right;
};


// The vector with its height removed, and stretched to unit length, or zero if it has no length
// along the ground (it points straight up or down).
rtm::vector4f FlattenOntoGround(const rtm::vector4f vector) {
   const rtm::vector4f flat = rtm::vector_set(rtm::vector_get_x(vector), 0.0f, rtm::vector_get_z(vector));
   const float length = rtm::vector_length3(flat);
   return length > 1e-4f ? rtm::vector_div(flat, rtm::vector_set(length)) : rtm::vector_zero();
}


// Forward is the way the camera looks, flattened onto the ground. A camera looking straight down
// has no such direction; the top of the screen is then the way forward, so its up axis is used.
GroundAxes FindGroundAxes(const Scene& scene, const CameraSystem& cameras) {
   rtm::vector4f forward = rtm::vector_set(0.0f, 0.0f, -1.0f);
   if (const Entity camera = cameras.GetActiveCamera(scene); !camera.IsNull()) {
      const rtm::quatf rotation = scene.ComputeWorldTransform(camera).Rotation;
      forward = FlattenOntoGround(rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, -1.0f), rotation));
      if (rtm::vector_all_equal3(forward, rtm::vector_zero())) {
         forward = FlattenOntoGround(rtm::quat_mul_vector3(rtm::vector_set(0.0f, 1.0f, 0.0f), rotation));
      }
   }
   // Right is forward turned a quarter turn clockwise, seen from above: (x, z) becomes (-z, x).
   const rtm::vector4f right = rtm::vector_set(-rtm::vector_get_z(forward), 0.0f, rtm::vector_get_x(forward));
   return {.forward = forward, .right = right};
}


// The angle about +Y that turns +Z to point along direction (which need not be unit length):
// turning +Z by yaw gives (sin yaw, 0, cos yaw).
float GetYaw(const rtm::vector4f direction) {
   return std::atan2(rtm::vector_get_x(direction), rtm::vector_get_z(direction));
}


// The same angle, between -pi and pi, so that turning by it takes the shorter way round.
float WrapAngle(const float angle) {
   constexpr float pi = std::numbers::pi_v<float>;
   return angle - 2.0f * pi * std::round(angle / (2.0f * pi));
}


// Moves value towards target by at most maxStep, or all the way if maxStep is not positive.
float MoveTowards(const float value, const float target, const float maxStep) {
   if (maxStep <= 0.0f) {
      return target;
   }
   return value + std::clamp(target - value, -maxStep, maxStep);
}


// An action's value, or nothing for an unnamed action. A name the project has not defined also
// reads as nothing, and InputMap warns about it once.
rtm::float2f ReadAxis2D(const InputMap& actions, const std::string& action) {
   return action.empty() ? rtm::float2f{0.0f, 0.0f} : actions.GetAxis2D(action);
}


bool IsDown(const InputMap& actions, const std::string& action) {
   return !action.empty() && actions.IsDown(action);
}


bool IsPressed(const InputMap& actions, const std::string& action) {
   return !action.empty() && actions.IsPressed(action);
}

}


void PlayerCharacterSystem::Update(GameplayContext& context) {
   Scene& scene = context.scene;
   const float deltaTime = context.deltaTime;
   const GroundAxes axes = FindGroundAxes(scene, context.cameras);
   const rtm::vector4f localForward = rtm::vector_set(0.0f, 0.0f, 1.0f);
   const rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);

   scene.Each<PlayerCharacter, Transform>([&](const Entity entity, PlayerCharacter& character, Transform& transform) {
      const rtm::float2f move = ReadAxis2D(context.actions, character.MoveAction);
      // Axis2D actions are no longer than 1 already; other kinds of action may not be.
      const float amount = std::min(std::hypot(move.x, move.y), 1.0f);

      // Turn towards the way the input points. Facing is measured in the space the Transform is
      // relative to, so the input direction is taken from world space into it.
      if (amount > 0.0f) {
         const rtm::vector4f worldDirection = rtm::vector_add(rtm::vector_mul(axes.right, move.x), rtm::vector_mul(axes.forward, move.y));
         const rtm::quatf parentRotation = scene.ComputeParentWorldTransform(entity).Rotation;
         const rtm::vector4f direction = rtm::quat_mul_vector3(worldDirection, rtm::quat_conjugate(parentRotation));
         const float facing = GetYaw(rtm::quat_mul_vector3(localForward, transform.Rotation));
         const float turn = WrapAngle(GetYaw(direction) - facing);
         const float maxTurn = character.TurnRate * deltaTime;
         const float step = character.TurnRate > 0.0f ? std::clamp(turn, -maxTurn, maxTurn) : turn;
         // Applied after the character's own rotation, so it turns about the upright axis rather
         // than its own, which keeps any rotation the model was placed with.
         transform.Rotation = rtm::quat_normalize(rtm::quat_mul(transform.Rotation, rtm::quat_from_axis_angle(up, step)));
      }

      const float targetSpeed = amount * (IsDown(context.actions, character.SprintAction) ? character.RunSpeed : character.WalkSpeed);
      character.Speed = MoveTowards(character.Speed, targetSpeed, character.Acceleration * deltaTime);

      // Without root motion, move the way the character faces, as root motion would: it then
      // curves round as it turns, rather than sliding sideways.
      Animator* animator = scene.TryGet<Animator>(entity);
      const rtm::vector4f forward = FlattenOntoGround(rtm::quat_mul_vector3(localForward, transform.Rotation));
      if (animator == nullptr || !animator->IsRootMotionApplied) {
         transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_mul(forward, character.Speed * deltaTime));
      }

      // Jumping needs a CharacterController for gravity to bring the character back down. Only
      // from the ground: the controller says whether the character stood on any after the last
      // frame's physics.
      const bool isJumping = IsPressed(context.actions, character.JumpAction);
      CharacterController* controller = scene.TryGet<CharacterController>(entity);
      if (controller != nullptr && isJumping && controller->IsGrounded && character.JumpSpeed > 0.0f) {
         controller->VerticalSpeed = character.JumpSpeed;
         controller->IsGrounded = false;
      }

      if (animator != nullptr) {
         if (!character.SpeedInput.empty()) {
            float speed = character.Speed;
            // The part of the measured velocity along the way the character faces. Physics has not
            // run yet this frame, so this is how fast it went last frame: the graph is a frame
            // behind, which is not visible. Moving backwards (shoved by something) reads as
            // standing still, as a forward-only blend space has nothing slower than its idle.
            if (character.SpeedInputSource == SpeedSource::Measured && controller != nullptr) {
               const rtm::vector4f velocity = rtm::quat_mul_vector3(rtm::vector_load3(&controller->GroundVelocity), rtm::quat_conjugate(scene.ComputeParentWorldTransform(entity).Rotation));
               speed = std::max(static_cast<float>(rtm::vector_dot3(velocity, forward)), 0.0f);
            }
            animator->Inputs[character.SpeedInput] = speed;
         }
         if (!character.JumpTrigger.empty() && isJumping) {
            animator->Triggers.push_back(character.JumpTrigger);
         }
      }
   });
}

}
