#pragma once

#include <rtm/types.h>

namespace Pikzel {

class Scene;

// The sun the editor lights things with: a new scene, and the previews in the asset browser and the
// asset editors. Each has it shine from where it suits what is shown.

// Its illuminance, in lux: direct midday sunlight. The SkyLight component's defaults are a clear sky
// to go with it.
inline constexpr float SunIlluminance = 100'000.0f;

// The rotation that has a directional or spot light, which shines along its entity's -Z axis, shine
// along direction, which need not be normalized. It is the shortest one, about the cross product of
// the two (see examples/ModelViewer for the derivation). direction must not be straight along +Z,
// opposite to -Z, where every way round is as short.
rtm::quatf GetLightRotation(rtm::vector4f direction);

// Adds a sun, slightly warm, shining along direction.
void AddSun(Scene& scene, rtm::vector4f direction);

}
