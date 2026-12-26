#pragma once

#include "Pikzel/Renderer/GpuLight.h"

#include <rtm/types.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Pikzel {

struct Frustum;

// Choosing which of a scene's lights a view is drawn with, and which of those cast shadows.
//
// A spot or point light that reaches nothing the camera can see is left out: drawing without it
// looks the same, and saves its shadow passes. Every other light is used, however many there are
// (see LightClusters.h for how the shader copes), but there are only so many shadow maps. So the
// lights are put in order of their effect on the image, and the first of each type have shadows.
// Directional lights reach everything, so they come first, brightest first. The effect of the rest
// is
//
//    effect = intensity / distance^2
//
// with the distance from the camera to the light. That is not how brightly the light shines on the
// camera, which would be zero for a lamp down the street whose range stops short of the viewer, but
// how much of the image it lights. The light falling on a surface h from the lamp goes as
// intensity / h^2, and the area it falls on as h^2, so together they do not depend on h; seen from
// a distance, that area covers a part of the image that shrinks with distance^2.
//
// It is an estimate from the light alone. It does not know about walls, so a lamp in the next room
// counts as much as one in this room.
//
// Fading shadows
// --------------
// As the camera moves, lights gain and lose shadow maps, and a shadow that came or went in one frame
// would catch the eye. So a light's shadow fades in once it has a map, and when another light should
// have the map, it fades out before giving it up. The other waits until then, without a shadow, as
// there is no map to spare for both. The shadow drawn is always the light's own.
//
// The fade is timed, rather than made to follow a light's effect, so that it always finishes: a camera
// that stopped where two lights are about equal would otherwise leave both with half a shadow.
//
// A light that has just come into view has its shadow at once if there is a map free, since nobody
// has seen the scene without it. That is every light when the history is empty, so the first frame
// has all its shadows, and so does the first after a cut if the caller clears the history.

// A light of the scene. The id tells it from the others, from one frame to the next.
struct SceneLight {
   uint32_t id = 0;
   GpuLight light;
};

// How many spot and point lights can have shadows. The directional light's are a matter of their own
// (see ShadowCascades.h).
struct ShadowLimits {
   std::size_t spotCount = 0;
   std::size_t pointCount = 0;
};

// How long a shadow takes to fade in or out, in seconds. Another light's taking its map takes twice
// that, once for each. Short enough that a light the camera is walking towards has its shadow long
// before it is reached, and long enough not to be noticed.
constexpr float s_ShadowFadeTime = 0.5f;

// What is remembered of the lights from when a view was last drawn. Kept by the caller for each view.
// Empty before the first.
struct LightHistory {
   struct ShadowedLight {
      uint32_t id = 0;
      // Which maps it has one of. A light changed to another type since has none of the new type's.
      GpuLightType type = GpuLightType::Point;
      // How far its shadow has faded in, from 0 to 1.
      float weight = 0.0f;
   };

   // The ids of the lights that reached something in view, in ascending order.
   std::vector<uint32_t> lights;
   // Those that had shadow maps. Besides fading, this holds the choice steady: a light with a map gives
   // it up only to one with clearly more effect. Otherwise two lights with about the same effect would
   // keep taking each other's place as the camera sways between them.
   std::vector<ShadowedLight> shadowedLights;
};

struct LightSelection {
   struct Entry {
      // Its shadowWeight is set, and its shadowIndex is left for the caller to.
      GpuLight light;
      // Whether a spot or point light is one of those with a shadow map.
      bool hasShadow = false;
   };

   std::vector<Entry> lights;
};

// Chooses the lights to draw a view with, most important first, and updates history for next time.
// elapsedTime is how long it is since the view was last drawn, in seconds. The order of sceneLights
// makes no difference. The limits must be the same each time for one history.
LightSelection SelectLights(std::span<const SceneLight> sceneLights, const Frustum& frustum, rtm::vector4f cameraPosition, const ShadowLimits& limits, float elapsedTime, LightHistory& history);

// The angle from a spot light's axis to the edge of its cone, in radians, recovered from its
// falloff.
float GetSpotOuterAngle(const GpuLight& light);

// Whether a light reaches everywhere: a directional light, or a spot or point light with no range.
bool IsUnboundedLight(const GpuLight& light);

struct BoundingSphere {
   rtm::vector4f center;
   float radius = 0.0f;
};

// A sphere around everything a light reaches. The light must not be unbounded.
BoundingSphere GetLightBounds(const GpuLight& light);

// Whether a light can reach anything in the frustum. Tests the light's bounds, so it may say yes to
// a light just outside, but never no to one inside.
bool IsLightInView(const GpuLight& light, const Frustum& frustum);

}
