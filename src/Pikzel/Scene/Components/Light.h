#pragma once

#include "Pikzel/Asset/LightType.h"

#include <array>
#include <numbers>
#include <optional>

namespace Pikzel {

// A punctual light, placed by the entity's world transform. Directional and spot lights
// shine along the entity's local -Z axis.
//
// The fields mean the same, and use the same photometric units, as LightData (see
// Asset/ModelData.h).
struct Light {
   LightType Type = LightType::Point;
   std::array<float, 3> Color = {1.0f, 1.0f, 1.0f};
   float Intensity = 1.0f;
   std::optional<float> Range;
   float InnerConeAngle = 0.0f;
   float OuterConeAngle = std::numbers::pi_v<float> / 4.0f;
};

}
