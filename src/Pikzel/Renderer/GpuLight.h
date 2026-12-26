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

// Mirrors LIGHT_TYPE_* in Pbr.slang.
enum class GpuLightType : uint32_t {
   Directional = 0,
   Point = 1,
   Spot = 2,
};

// Mirrors Light in Pbr.slang: one light in world space, with everything the shader needs
// precomputed. The shader reads an array of them from a structured buffer. Vulkan starts each
// element on a 16-byte boundary there, as it holds float3s, and D3D12 packs them as they are, so
// both structs are padded to a whole number of 16 bytes (64), which is laid out the same on both.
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
   // How dark the light's shadow is, from 0, as if it had none, to 1. In between while the shadow
   // fades in or out (see LightSelection.h).
   float shadowWeight = 0.0f;
   float padding = 0.0f;
};

static_assert(offsetof(GpuLight, inverseRange) == 12);
static_assert(offsetof(GpuLight, direction) == 16);
static_assert(offsetof(GpuLight, type) == 28);
static_assert(offsetof(GpuLight, intensity) == 32);
static_assert(offsetof(GpuLight, spotScale) == 44);
static_assert(offsetof(GpuLight, spotOffset) == 48);
static_assert(offsetof(GpuLight, shadowIndex) == 52);
static_assert(offsetof(GpuLight, shadowWeight) == 56);
static_assert(sizeof(GpuLight) == 64);

// Places a light at its entity's world transform, converting it into the form the shader
// reads. The light shines down the transform's -Z axis.
GpuLight ToGpuLight(const Light& light, const rtm::matrix3x4f& world);

}
