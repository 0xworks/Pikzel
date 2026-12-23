#include "Pikzel/AI/Sight.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace Pikzel {

namespace {

constexpr uint32_t s_BlockingLayers = LayerMask(CollisionLayer::Default) | LayerMask(CollisionLayer::Static);


Entity
FindTarget(const Scene& scene, const Sight& sight) {
   return sight.Target.Value == 0 ? Entity{} : scene.FindEntity(sight.Target);
}


// The tests go from cheapest to dearest: a distance, a dot product, then a ray.
SightLine
LookAt(const PhysicsWorld& physics, const Entity entity, const Transform& eye, const Sight& sight, const Entity target, const rtm::vector4f point) {
   SightLine line{.from = eye.Translation, .to = point};
   const rtm::vector4f offset = rtm::vector_sub(point, eye.Translation);
   const float distance = rtm::vector_length3(offset);
   if (distance > sight.Range) {
      line.result = SightResult::OutOfRange;
      return line;
   }
   // At the eye itself there is no direction to look in, and nothing can be in the way.
   if (distance < 1e-4f) {
      line.result = SightResult::Visible;
      return line;
   }

   const rtm::vector4f direction = rtm::vector_div(offset, rtm::vector_set(distance));
   // The angle from the way the eye faces is compared by its cosine, which falls as the angle
   // grows. A full turn is let through without comparing, as rounding could put a point directly
   // behind just outside it.
   constexpr float pi = std::numbers::pi_v<float>;
   const float halfAngle = std::clamp(0.5f * sight.ConeAngle, 0.0f, pi);
   const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, -1.0f), eye.Rotation);
   const float cosAngle = rtm::vector_dot3(direction, forward);
   if (halfAngle < pi && cosAngle < std::cos(halfAngle)) {
      line.result = SightResult::OutsideCone;
      return line;
   }

   // A target on a blocking layer, such as a crate, is hit by the ray on its near side.
   const std::optional<PhysicsHit> hit = physics.CastRay(eye.Translation, direction, distance, entity, s_BlockingLayers);
   if (hit && hit->entity != target) {
      line.to = hit->point;
      line.result = SightResult::Blocked;
      return line;
   }
   line.result = SightResult::Visible;
   return line;
}


rtm::vector4f
GetVelocity(const Scene& scene, const PhysicsWorld& physics, const Entity entity) {
   if (const CharacterController* controller = scene.TryGet<CharacterController>(entity)) {
      return rtm::vector_set(controller->GroundVelocity.x, controller->GroundVelocity.y, controller->GroundVelocity.z);
   }
   return physics.GetLinearVelocity(entity);
}

}


SightLines
LookForTarget(const Scene& scene, const PhysicsWorld& physics, const Entity entity, const Sight& sight) {
   SightLines result;
   const Entity target = FindTarget(scene, sight);
   if (!scene.IsValid(target)) {
      return result;
   }

   const Transform eye = scene.ComputeWorldTransform(entity);
   const rtm::vector4f origin = scene.ComputeWorldTransform(target).Translation;
   const auto lookAtHeight = [&](const float height) {
      result.lines[result.count++] = LookAt(physics, entity, eye, sight, target, rtm::vector_add(origin, rtm::vector_set(0.0f, height, 0.0f)));
   };

   if (const CharacterController* controller = scene.TryGet<CharacterController>(target)) {
      // A capsule stays upright and is not scaled, whatever its entity's transform.
      const CharacterCapsule capsule = GetCharacterCapsule(*controller);
      lookAtHeight(capsule.lowerCenter);
      lookAtHeight(0.5f * (capsule.lowerCenter + capsule.upperCenter));
      lookAtHeight(capsule.upperCenter);
   } else {
      lookAtHeight(0.0f);
   }
   return result;
}


void
SightSystem::Update(GameplayContext& context) {
   if (!m_HasPhysicsRun) {
      return;
   }
   const Scene& scene = context.scene;
   context.scene.Each<Sight>([&](const Entity entity, Sight& sight) {
      const SightLines lines = LookForTarget(scene, context.physics, entity, sight);
      const auto visibleCount = std::ranges::count(lines.Get(), SightResult::Visible, &SightLine::result);
      sight.IsTargetVisible = visibleCount > 0;
      sight.VisibleShare = lines.count > 0 ? static_cast<float>(visibleCount) / static_cast<float>(lines.count) : 0.0f;
      if (sight.IsTargetVisible) {
         const Entity target = FindTarget(scene, sight);
         sight.LastSeenPosition = scene.ComputeWorldTransform(target).Translation;
         sight.LastSeenVelocity = GetVelocity(scene, context.physics, target);
         sight.TimeSinceSeen = 0.0f;
      } else if (sight.TimeSinceSeen >= 0.0f) {
         sight.TimeSinceSeen += context.deltaTime;
      }
   });
}


void
SightSystem::LateUpdate(GameplayContext&) {
   m_HasPhysicsRun = true;
}


void
SightSystem::Reset() {
   m_HasPhysicsRun = false;
}

}
