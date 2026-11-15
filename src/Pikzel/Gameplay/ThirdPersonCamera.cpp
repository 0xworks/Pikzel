#include "Pikzel/Gameplay/ThirdPersonCamera.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Pikzel {

void ThirdPersonCameraSystem::LateUpdate(GameplayContext& context) {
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
      const rtm::vector4f pivot = rtm::vector_add(scene.ComputeWorldTransform(target).Translation, rtm::vector_mul(up, orbit.Height));
      const Transform world = scene.ComputeWorldTransform(entity);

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
      const Transform placed{.Translation = rtm::vector_add(pivot, rtm::vector_mul(offset, orbit.Distance)), .Rotation = rotation, .Scale = world.Scale};
      transform = RelativeTransform(placed, scene.ComputeParentWorldTransform(entity), transform);
   });
}

}
