#include "PikzelEd/SunLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

namespace Pikzel {

rtm::quatf
GetLightRotation(const rtm::vector4f direction) {
   const rtm::vector4f from = rtm::vector_set(0.0f, 0.0f, -1.0f);
   const rtm::vector4f to = rtm::vector_normalize3(direction);
   const rtm::vector4f axis = rtm::vector_cross3(from, to);
   const float w = 1.0f + rtm::vector_dot3(from, to);
   return rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), w));
}


void
AddSun(Scene& scene, const rtm::vector4f direction) {
   const Entity sun = scene.CreateEntity("Sun");
   scene.Get<Transform>(sun).Rotation = GetLightRotation(direction);
   scene.Add<Light>(sun, Light{.Type = LightType::Directional, .Color = {1.0f, 0.96f, 0.9f}, .Intensity = SunIlluminance});
}

}
