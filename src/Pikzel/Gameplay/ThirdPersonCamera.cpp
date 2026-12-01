#include "Pikzel/Gameplay/ThirdPersonCamera.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace Pikzel {

namespace {

// The share of the gap to its goal that something approaching it exponentially, with the time
// constant time, closes in a frame of deltaTime: 1 - e^(-deltaTime / time). Two frames of half
// the length close as much as one of the whole, which a fixed share per frame would not. A time
// of 0 closes the whole gap.
float
GetApproachShare(const float time, const float deltaTime) {
   return time > 0.0f ? 1.0f - std::exp(-deltaTime / time) : 1.0f;
}

}


void
ThirdPersonCameraSystem::LateUpdate(GameplayContext& context) {
   Scene& scene = context.scene;
   const rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);
   const rtm::vector4f right = rtm::vector_set(1.0f, 0.0f, 0.0f);

   scene.Each<ThirdPersonCamera, Transform>([&](const Entity entity, ThirdPersonCamera& orbit, Transform& transform) {
      const Entity target = orbit.Target.Value == 0 ? Entity{} : scene.FindEntity(orbit.Target);
      if (target.IsNull() || target == entity) {
         return;
      }
      // The target has been moved by root motion this frame, but world transforms are not worked
      // out until after late gameplay, so its world transform is computed here.
      const rtm::vector4f targetPivot = rtm::vector_add(scene.ComputeWorldTransform(target).Translation, rtm::vector_mul(up, orbit.Height));
      const Transform world = scene.ComputeWorldTransform(entity);
      if (!orbit.IsOrbitStarted) {
         rtm::vector_store3(targetPivot, &orbit.Pivot);
         orbit.ArmLength = orbit.Distance;
      }
      // The pivot closes a share of its gap to the target's each frame, worked out from the
      // frame's length so that it trails by the same time at any frame rate.
      const float across = GetApproachShare(orbit.FollowTime, context.deltaTime);
      const float vertical = GetApproachShare(orbit.VerticalFollowTime, context.deltaTime);
      const rtm::vector4f trailing = rtm::vector_load3(&orbit.Pivot);
      const rtm::vector4f pivot = rtm::vector_add(trailing, rtm::vector_mul(rtm::vector_sub(targetPivot, trailing), rtm::vector_set(across, vertical, across, 0.0f)));
      rtm::vector_store3(pivot, &orbit.Pivot);

      // The camera's offset from the pivot, as yaw and pitch, is the inverse of how it is placed
      // below: the offset is (cos pitch sin yaw, sin pitch, cos pitch cos yaw).
      if (!orbit.IsOrbitStarted) {
         const rtm::vector4f offset = rtm::vector_sub(world.Translation, pivot);
         const float length = rtm::vector_length3(offset);
         if (length > 1e-4f) {
            orbit.Yaw = std::atan2(rtm::vector_get_x(offset), rtm::vector_get_z(offset));
            orbit.Pitch = std::asin(std::clamp(rtm::vector_get_y(offset) / length, -1.0f, 1.0f));
         }
         orbit.IsOrbitStarted = true;
      }

      // Looking right turns the view clockwise seen from above, which is a negative turn about +Y.
      // Looking up lowers the camera, so that it looks up at the pivot.
      if (!orbit.LookAction.empty()) {
         const rtm::float2f look = context.actions.GetAxis2D(orbit.LookAction);
         orbit.Yaw = std::remainder(orbit.Yaw - look.x, 2.0f * std::numbers::pi_v<float>);
         orbit.Pitch += orbit.IsPitchInverted ? look.y : -look.y;
      }
      orbit.Pitch = std::clamp(orbit.Pitch, std::min(orbit.MinPitch, orbit.MaxPitch), std::max(orbit.MinPitch, orbit.MaxPitch));

      // A camera looks down its -Z. Tilting it down by the pitch, about its own X, then turning
      // it by the yaw, about +Y, points it at the pivot from the offset; the offset is where
      // that rotation takes +Z.
      const rtm::quatf rotation = rtm::quat_mul(rtm::quat_from_axis_angle(right, -orbit.Pitch), rtm::quat_from_axis_angle(up, orbit.Yaw));
      const rtm::vector4f offset = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), rotation);

      // The spring arm: as far out as Distance, or as the sphere gets before it touches
      // something. The target is passed through, as the pivot is inside it.
      const float distance = std::max(orbit.Distance, 0.0f);
      float reach = distance;
      if (orbit.ProbeRadius > 0.0f && distance > 0.0f) {
         if (const std::optional<PhysicsHit> hit = context.physics.CastSphere(pivot, orbit.ProbeRadius, offset, distance, target)) {
            reach = hit->distance;
         }
      }
      if (reach < orbit.ArmLength) {
         orbit.ArmLength = reach;
      } else {
         orbit.ArmLength += (reach - orbit.ArmLength) * GetApproachShare(orbit.ArmReturnTime, context.deltaTime);
      }
      orbit.ArmLength = std::min(orbit.ArmLength, distance);

      const Transform placed{.Translation = rtm::vector_add(pivot, rtm::vector_mul(offset, orbit.ArmLength)), .Rotation = rotation, .Scale = world.Scale};
      transform = RelativeTransform(placed, scene.ComputeParentWorldTransform(entity), transform);
   });
}

}
