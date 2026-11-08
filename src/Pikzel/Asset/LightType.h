#pragma once

#include <cstdint>

namespace Pikzel {

// The kinds of punctual light (see LightData in ModelData.h). In its own header so that
// code describing lights, such as the scene's Light component, does not have to include
// the whole of ModelData.h.
enum class LightType : uint8_t {
   // Infinitely far away, like the sun: every point receives light from the same direction.
   Directional,
   // Emits equally in all directions from a point.
   Point,
   // A point light limited to a cone.
   Spot,
};

}
