#include "Pikzel/Renderer/LightSelection.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/Frustum.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <tuple>

namespace Pikzel {

namespace {

// Nearer than this, in metres, being closer to the camera gives a light no more effect. The light
// already fills the view, and dividing by a distance near zero would let the faintest glow beside
// the camera outrank everything else.
constexpr float s_MinEffectDistance = 1.0f;

// How many times more effect a light needs to take the place of one already chosen.
constexpr float s_ReplacementFactor = 1.25f;


struct RankedLight {
   const SceneLight* light = nullptr;
   float effect = 0.0f;
};


float
EstimateEffect(const GpuLight& light, const rtm::vector4f cameraPosition) {
   const float intensity = std::ranges::max(light.intensity);
   if (light.type == GpuLightType::Directional) {
      return intensity;
   }
   const float distance = std::max(static_cast<float>(rtm::vector_distance3(rtm::vector_load3(light.position.data()), cameraPosition)), s_MinEffectDistance);
   return intensity / (distance * distance);
}


// Sorts lights from most to least effect, counting those in chosenBefore for more than they have.
// Directional lights go first. Lights with the same effect go in order of id, since the order they
// were given in may change from frame to frame.
void
SortByEffect(std::vector<RankedLight>& lights, const std::vector<uint32_t>& chosenBefore) {
   const auto key = [&](const RankedLight& ranked) {
      const bool isLocal = ranked.light->light.type != GpuLightType::Directional;
      const float factor = std::ranges::contains(chosenBefore, ranked.light->id) ? s_ReplacementFactor : 1.0f;
      return std::tuple(isLocal, -factor * ranked.effect, ranked.light->id);
   };
   std::ranges::sort(lights, {}, key);
}

}


LightSelection
SelectLights(const std::span<const SceneLight> sceneLights, const rtm::matrix4x4f& viewProjection, const rtm::vector4f cameraPosition, const LightLimits& limits, LightHistory& history) {
   std::vector<RankedLight> ranked;
   ranked.reserve(sceneLights.size());
   for (const SceneLight& sceneLight : sceneLights) {
      if (IsLightInView(sceneLight.light, viewProjection)) {
         ranked.push_back({.light = &sceneLight, .effect = EstimateEffect(sceneLight.light, cameraPosition)});
      }
   }

   LightSelection selection = {.reachingCount = ranked.size()};
   SortByEffect(ranked, history.lights);
   if (ranked.size() > limits.lightCount) {
      ranked.resize(limits.lightCount);
   }
   history.lights.clear();
   for (const RankedLight& light : ranked) {
      history.lights.push_back(light.light->id);
   }

   // Ranked again for the shadows, which have a history of their own: a light that was chosen but
   // had no shadow is no more entitled to one than any other.
   SortByEffect(ranked, history.shadowedLights);
   history.shadowedLights.clear();
   std::size_t spotShadowCount = 0;
   std::size_t pointShadowCount = 0;
   for (const RankedLight& light : ranked) {
      const GpuLightType type = light.light->light.type;
      const bool hasShadow = (type == GpuLightType::Spot && spotShadowCount < limits.spotShadowCount) || (type == GpuLightType::Point && pointShadowCount < limits.pointShadowCount);
      if (hasShadow) {
         ++(type == GpuLightType::Spot ? spotShadowCount : pointShadowCount);
         history.shadowedLights.push_back(light.light->id);
      }
      selection.lights.push_back({.light = light.light->light, .hasShadow = hasShadow});
   }
   return selection;
}


// The cone's falloff reaches 0 where cosAngle * spotScale + spotOffset does (see ToGpuLight).
float
GetSpotOuterAngle(const GpuLight& light) {
   PKZL_CORE_ASSERT(light.type == GpuLightType::Spot, "Only a spot light has a cone");
   return std::acos(std::clamp(-light.spotOffset / light.spotScale, -1.0f, 1.0f));
}


bool
IsLightInView(const GpuLight& light, const rtm::matrix4x4f& viewProjection) {
   // A light with no range reaches everything.
   if (light.type == GpuLightType::Directional || light.inverseRange <= 0.0f) {
      return true;
   }
   const float range = 1.0f / light.inverseRange;
   const rtm::vector4f position = rtm::vector_load3(light.position.data());
   if (light.type == GpuLightType::Point) {
      return IsSphereInFrustum(viewProjection, position, range);
   }

   // A spot light reaches a cone with a rounded end, which fits in a smaller sphere than the whole
   // range does, centred along its axis. For a narrow cone the sphere passes through the light and
   // the rim of the cone's end. From 45 degrees on, that would be bigger than the sphere with the
   // rim as its equator, which then holds the light as well. Past 90 degrees the cone wraps around
   // behind the light, and only the whole range will do.
   const float outerAngle = GetSpotOuterAngle(light);
   if (outerAngle >= std::numbers::pi_v<float> / 2.0f) {
      return IsSphereInFrustum(viewProjection, position, range);
   }
   const float cosAngle = std::cos(outerAngle);
   const bool isNarrow = outerAngle < std::numbers::pi_v<float> / 4.0f;
   const float centerDistance = isNarrow ? range / (2.0f * cosAngle) : range * cosAngle;
   const float radius = isNarrow ? centerDistance : range * std::sin(outerAngle);
   const rtm::vector4f center = rtm::vector_mul_add(rtm::vector_load3(light.direction.data()), centerDistance, position);
   return IsSphereInFrustum(viewProjection, center, radius);
}

}
