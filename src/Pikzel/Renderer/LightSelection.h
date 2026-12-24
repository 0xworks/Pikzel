#pragma once

#include "Pikzel/Renderer/GpuLight.h"

#include <rtm/types.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Pikzel {

// Choosing which of a scene's lights a view is drawn with, and which of those cast shadows, when
// there are more than the shader has room for.
//
// Directional lights reach everything, so they come first, brightest first. A spot or point light
// that reaches nothing the camera can see is left out, however few lights there are: drawing
// without it looks the same, and saves its shadow passes. The rest are ranked by their effect on
// the image,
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

// A light of the scene. The id tells it from the others, from one frame to the next.
struct SceneLight {
   uint32_t id = 0;
   GpuLight light;
};

// How many lights there is room for. The shadows are for spot and point lights: the directional
// light's are a matter of their own (see ShadowCascades.h).
struct LightLimits {
   std::size_t lightCount = 0;
   std::size_t spotShadowCount = 0;
   std::size_t pointShadowCount = 0;
};

// The ids of the lights a view was last drawn with, and of those that had shadows. Kept by the
// caller for each view, so that the choice holds steady: a light already chosen gives way only to
// one with clearly more effect. Otherwise two lights with about the same effect would keep taking
// each other's place, and flicker, as the camera sways between them.
struct LightHistory {
   std::vector<uint32_t> lights;
   std::vector<uint32_t> shadowedLights;
};

struct LightSelection {
   struct Entry {
      GpuLight light;
      // Whether a spot or point light is one of those to cast shadows.
      bool hasShadow = false;
   };

   std::vector<Entry> lights;
   // How many lights reach what the camera sees: more than lights holds if some had no room.
   std::size_t reachingCount = 0;
};

// Chooses the lights to draw a view with, most important first, and updates history for next time.
// The order of sceneLights makes no difference.
LightSelection SelectLights(std::span<const SceneLight> sceneLights, const rtm::matrix4x4f& viewProjection, rtm::vector4f cameraPosition, const LightLimits& limits, LightHistory& history);

// The angle from a spot light's axis to the edge of its cone, in radians, recovered from its
// falloff.
float GetSpotOuterAngle(const GpuLight& light);

// Whether a light can reach anything in the volume viewProjection sees. Tests a sphere around what
// the light reaches, so it may say yes to a light just outside, but never no to one inside.
bool IsLightInView(const GpuLight& light, const rtm::matrix4x4f& viewProjection);

}
