#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Scene/Components/Camera.h"

#include <rtm/vector4f.h>

#include <algorithm>

namespace Pikzel {

SceneView
CreateSceneView(const Camera& camera, const rtm::matrix3x4f& world) {
   // The rows of a row-vector matrix are the entity's axes in world space, scaled by its scale,
   // and its position. The world transform always has perpendicular axes (see WorldTransform),
   // so normalising them leaves the camera's rotation, and the view matrix is that rotation and
   // translation inverted.
   const rtm::vector4f position = rtm::vector_set_w(world.w_axis, 1.0f);
   // An axis scaled to nothing has no direction. Rather than produce a view full of NaNs, the
   // camera then looks down the world's -Z axis.
   const rtm::vector4f back = rtm::vector_normalize3(world.z_axis, rtm::vector_set(0.0f, 0.0f, 1.0f));
   const rtm::vector4f up = rtm::vector_normalize3(world.y_axis, rtm::vector_set(0.0f, 1.0f, 0.0f));
   const rtm::vector4f forward = rtm::vector_neg(back);

   return {
      .viewMatrix = CreateLookAtMatrix(position, rtm::vector_add(position, forward), up),
      .position = position,
      .forward = forward,
      .verticalFov = camera.VerticalFov,
      .nearDistance = camera.NearDistance,
      .ev100 = camera.Ev100,
      .isAutoExposureEnabled = camera.IsAutoExposureEnabled,
      .autoExposureSettings = {
         .compensation = camera.ExposureCompensation,
         .minEv100 = camera.MinEv100,
         .maxEv100 = camera.MaxEv100,
      },
      .bloomStrength = camera.BloomStrength,
   };
}


float
GetRenderScale(const SceneView& view, const uint32_t targetHeight) {
   if (view.maxRenderHeight == 0 || targetHeight == 0) {
      return view.renderScale;
   }
   return std::min(view.renderScale, static_cast<float>(view.maxRenderHeight) / static_cast<float>(targetHeight));
}

}
