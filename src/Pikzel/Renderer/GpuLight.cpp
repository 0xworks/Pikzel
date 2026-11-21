#include "Pikzel/Renderer/GpuLight.h"
#include "Pikzel/Scene/Components/Light.h"

#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>

namespace Pikzel {

GpuLight
ToGpuLight(const Light& light, const rtm::matrix3x4f& world) {
   GpuLight gpuLight;
   rtm::vector_store3(world.w_axis, gpuLight.position.data());
   // With row vectors, the matrix's z_axis row is where the local Z axis ends up. It is
   // normalised because the entity may be scaled; as in glTF, scale moves a light but
   // changes none of its properties.
   rtm::vector_store3(rtm::vector_normalize3(rtm::vector_neg(world.z_axis)), gpuLight.direction.data());

   for (std::size_t i = 0; i < 3; ++i) {
      gpuLight.intensity[i] = light.Color[i] * light.Intensity;
   }
   gpuLight.inverseRange = light.Range ? 1.0f / *light.Range : 0.0f;

   switch (light.Type) {
      case LightType::Directional:
         gpuLight.type = GpuLightType::Directional;
         break;
      case LightType::Point:
         gpuLight.type = GpuLightType::Point;
         break;
      case LightType::Spot: {
         gpuLight.type = GpuLightType::Spot;
         // The cone falls off linearly in the cosine of the angle from the axis: 0 at the
         // outer angle, 1 at the inner angle. The shader evaluates cosAngle * scale + offset,
         // so precomputing scale and offset saves it two cosines and a division per pixel.
         const float cosOuter = std::cos(light.OuterConeAngle);
         const float cosInner = std::cos(light.InnerConeAngle);
         gpuLight.spotScale = 1.0f / std::max(cosInner - cosOuter, 1e-4f);
         gpuLight.spotOffset = -cosOuter * gpuLight.spotScale;
         break;
      }
   }
   return gpuLight;
}

}
