#pragma once

#include <rtm/types.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace Pikzel {

struct Light;

// Must match NO_SHADOW in Model.slang: no shadow-casting light, or a light without a shadow
// map.
constexpr uint32_t s_NoShadow = 0xFFFFFFFF;

// Must match MAX_LIGHTS in Model.slang. A fixed-size array in the frame constants is the
// simplest way to give the shader its lights, and plenty for a handful of lights. Scenes
// with many lights need them in a structured buffer, culled per screen tile or cluster.
constexpr std::size_t s_MaxLights = 16;

// Mirrors LIGHT_TYPE_* in Pbr.slang.
enum class GpuLightType : uint32_t {
   Directional = 0,
   Point = 1,
   Spot = 2,
};

// Mirrors Light in Pbr.slang: one light in world space, with everything the shader needs
// precomputed. In a constant buffer array every element starts on a 16-byte row, so the
// struct is padded to a whole number of rows (64 bytes).
//
// This is the GPU's view of a light. The scene's view is the Light component (see
// Scene/Components/Light.h), which describes a light relative to its entity; ToGpuLight
// converts one to the other.
struct GpuLight {
   std::array<float, 3> position = {};
   float inverseRange = 0.0f;
   std::array<float, 3> direction = {0.0f, 0.0f, -1.0f};
   GpuLightType type = GpuLightType::Point;
   // Color times intensity: candela for point and spot lights, lux for directional lights.
   std::array<float, 3> intensity = {};
   float spotScale = 0.0f;
   float spotOffset = 1.0f;
   // Spot and point lights only: the light's layer in the spot light shadow maps, or its cube
   // in the point light shadow maps. s_NoShadow if it casts no shadows.
   uint32_t shadowIndex = s_NoShadow;
   std::array<float, 2> padding = {};
};

static_assert(offsetof(GpuLight, inverseRange) == 12);
static_assert(offsetof(GpuLight, direction) == 16);
static_assert(offsetof(GpuLight, type) == 28);
static_assert(offsetof(GpuLight, intensity) == 32);
static_assert(offsetof(GpuLight, spotScale) == 44);
static_assert(offsetof(GpuLight, spotOffset) == 48);
static_assert(offsetof(GpuLight, shadowIndex) == 52);
static_assert(sizeof(GpuLight) == 64);

// Places a light at its entity's world transform, converting it into the form the shader
// reads. The light shines down the transform's -Z axis.
GpuLight ToGpuLight(const Light& light, const rtm::matrix3x4f& world);

}
