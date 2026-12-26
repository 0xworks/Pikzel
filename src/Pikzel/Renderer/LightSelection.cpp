#include "Pikzel/Renderer/LightSelection.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/Frustum.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <ranges>
#include <tuple>
#include <utility>

namespace Pikzel {

namespace {

// Nearer than this, in metres, being closer to the camera gives a light no more effect. The light
// already fills the view, and dividing by a distance near zero would let the faintest glow beside
// the camera outrank everything else.
constexpr float s_MinEffectDistance = 1.0f;

// How many times more effect a light needs to take the shadows of one that has them.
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


const LightHistory::ShadowedLight*
FindShadowed(const std::vector<LightHistory::ShadowedLight>& lights, const SceneLight& light) {
   const auto found = std::ranges::find_if(lights, [&](const LightHistory::ShadowedLight& shadowed) {
      return shadowed.id == light.id && shadowed.type == light.light.type;
   });
   return found == lights.end() ? nullptr : &*found;
}


// Sorts lights from most to least effect, counting those with shadow maps for more than they have.
// Directional lights go first. Lights with the same effect go in order of id, since the order they
// were given in may change from frame to frame.
void
SortByEffect(std::vector<RankedLight>& lights, const LightHistory& history) {
   const auto key = [&](const RankedLight& ranked) {
      const bool isLocal = ranked.light->light.type != GpuLightType::Directional;
      const float factor = FindShadowed(history.shadowedLights, *ranked.light) ? s_ReplacementFactor : 1.0f;
      return std::tuple(isLocal, -factor * ranked.effect, ranked.light->id);
   };
   std::ranges::sort(lights, {}, key);
}


// Shares out the shadow maps of one type of light, and adds the lights that have them to shadowed.
// ranked is in order of effect.
void
AssignShadowMaps(const std::vector<RankedLight>& ranked, const GpuLightType type, const std::size_t mapCount, const float elapsedTime, const LightHistory& history, std::vector<LightHistory::ShadowedLight>& shadowed) {
   const float fade = elapsedTime / s_ShadowFadeTime;
   std::size_t freeMapCount = mapCount;
   std::size_t rank = 0;
   std::vector<uint32_t> waiting;
   for (const RankedLight& light : ranked) {
      if (light.light->light.type != type) {
         continue;
      }
      const uint32_t id = light.light->id;
      const bool shouldHaveMap = rank++ < mapCount;
      if (const LightHistory::ShadowedLight* const before = FindShadowed(history.shadowedLights, *light.light)) {
         const float weight = std::clamp(before->weight + (shouldHaveMap ? fade : -fade), 0.0f, 1.0f);
         if (shouldHaveMap || weight > 0.0f) {
            PKZL_CORE_ASSERT(freeMapCount > 0, "More lights have shadow maps than there are: the limits have changed since the last call");
            shadowed.push_back({.id = id, .type = type, .weight = weight});
            --freeMapCount;
         }
      } else if (shouldHaveMap) {
         waiting.push_back(id);
      }
   }

   // The maps nobody holds, whether never used, given up just now, or those of lights that no longer
   // reach anything in view, whose shadows nobody would see fade.
   for (const uint32_t id : waiting | std::views::take(freeMapCount)) {
      const bool isNewInView = !std::ranges::binary_search(history.lights, id);
      shadowed.push_back({.id = id, .type = type, .weight = isNewInView ? 1.0f : std::min(fade, 1.0f)});
   }
}

}


LightSelection
SelectLights(const std::span<const SceneLight> sceneLights, const Frustum& frustum, const rtm::vector4f cameraPosition, const ShadowLimits& limits, const float elapsedTime, LightHistory& history) {
   std::vector<RankedLight> ranked;
   ranked.reserve(sceneLights.size());
   for (const SceneLight& sceneLight : sceneLights) {
      if (IsLightInView(sceneLight.light, frustum)) {
         ranked.push_back({.light = &sceneLight, .effect = EstimateEffect(sceneLight.light, cameraPosition)});
      }
   }

   SortByEffect(ranked, history);
   std::vector<LightHistory::ShadowedLight> shadowed;
   AssignShadowMaps(ranked, GpuLightType::Spot, limits.spotCount, elapsedTime, history, shadowed);
   AssignShadowMaps(ranked, GpuLightType::Point, limits.pointCount, elapsedTime, history, shadowed);
   history.shadowedLights = std::move(shadowed);

   history.lights.clear();
   LightSelection selection;
   selection.lights.reserve(ranked.size());
   for (const RankedLight& light : ranked) {
      history.lights.push_back(light.light->id);
      LightSelection::Entry& entry = selection.lights.emplace_back(LightSelection::Entry{.light = light.light->light});
      if (const LightHistory::ShadowedLight* const shadow = FindShadowed(history.shadowedLights, *light.light)) {
         entry.hasShadow = true;
         entry.light.shadowWeight = shadow->weight;
      }
   }
   std::ranges::sort(history.lights);
   return selection;
}


// The cone's falloff reaches 0 where cosAngle * spotScale + spotOffset does (see ToGpuLight).
float
GetSpotOuterAngle(const GpuLight& light) {
   PKZL_CORE_ASSERT(light.type == GpuLightType::Spot, "Only a spot light has a cone");
   return std::acos(std::clamp(-light.spotOffset / light.spotScale, -1.0f, 1.0f));
}


bool
IsUnboundedLight(const GpuLight& light) {
   return light.type == GpuLightType::Directional || light.inverseRange <= 0.0f;
}


BoundingSphere
GetLightBounds(const GpuLight& light) {
   PKZL_CORE_ASSERT(!IsUnboundedLight(light), "A light that reaches everything has no bounds");
   const float range = 1.0f / light.inverseRange;
   const rtm::vector4f position = rtm::vector_load3(light.position.data());
   if (light.type == GpuLightType::Point) {
      return {.center = position, .radius = range};
   }

   // A spot light reaches a cone with a rounded end, which fits in a smaller sphere than the whole
   // range does, centred along its axis. For a narrow cone the sphere passes through the light and
   // the rim of the cone's end. From 45 degrees on, that would be bigger than the sphere with the
   // rim as its equator, which then holds the light as well. Past 90 degrees the cone wraps around
   // behind the light, and only the whole range will do.
   const float outerAngle = GetSpotOuterAngle(light);
   if (outerAngle >= std::numbers::pi_v<float> / 2.0f) {
      return {.center = position, .radius = range};
   }
   const float cosAngle = std::cos(outerAngle);
   const bool isNarrow = outerAngle < std::numbers::pi_v<float> / 4.0f;
   const float centerDistance = isNarrow ? range / (2.0f * cosAngle) : range * cosAngle;
   const float radius = isNarrow ? centerDistance : range * std::sin(outerAngle);
   return {.center = rtm::vector_mul_add(rtm::vector_load3(light.direction.data()), centerDistance, position), .radius = radius};
}


bool
IsLightInView(const GpuLight& light, const Frustum& frustum) {
   if (IsUnboundedLight(light)) {
      return true;
   }
   const BoundingSphere bounds = GetLightBounds(light);
   return IsSphereInFrustum(frustum, bounds.center, bounds.radius);
}

}
