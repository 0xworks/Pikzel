#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/GpuLight.h"
#include "Pikzel/Scene/Components/Light.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vqvf.h>
#include <rtm/vector4f.h>

#include <cmath>
#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;
constexpr float s_Pi = std::numbers::pi_v<float>;

}


TEST_CASE("ToGpuLight places a light at its world transform", "[renderer][light]") {
   // Rotated 90 degrees about Y, so local -Z points along world -X, and scaled by 3, which
   // must not change the direction's length.
   const rtm::vqvf transform = {rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), s_Pi / 2.0f), rtm::vector_set(1.0f, 2.0f, 3.0f), rtm::vector_set(3.0f)};
   const rtm::matrix3x4f world = rtm::matrix_from_vqv(transform);

   const pk::GpuLight gpuLight = pk::ToGpuLight(pk::Light{.Type = pk::LightType::Directional}, world);
   CHECK_THAT(gpuLight.position[0], WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(gpuLight.position[1], WithinAbs(2.0f, s_Tolerance));
   CHECK_THAT(gpuLight.position[2], WithinAbs(3.0f, s_Tolerance));
   CHECK_THAT(gpuLight.direction[0], WithinAbs(-1.0f, s_Tolerance));
   CHECK_THAT(gpuLight.direction[1], WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(gpuLight.direction[2], WithinAbs(0.0f, s_Tolerance));
   CHECK(gpuLight.type == pk::GpuLightType::Directional);
   CHECK(gpuLight.shadowIndex == pk::s_NoShadow);
}


TEST_CASE("ToGpuLight combines color and intensity, and inverts range", "[renderer][light]") {
   const pk::Light light = {.Type = pk::LightType::Point, .Color = {1.0f, 0.5f, 0.25f}, .Intensity = 100.0f, .Range = 4.0f};
   const pk::GpuLight gpuLight = pk::ToGpuLight(light, rtm::matrix_identity());
   CHECK(gpuLight.type == pk::GpuLightType::Point);
   CHECK_THAT(gpuLight.intensity[0], WithinAbs(100.0f, s_Tolerance));
   CHECK_THAT(gpuLight.intensity[1], WithinAbs(50.0f, s_Tolerance));
   CHECK_THAT(gpuLight.intensity[2], WithinAbs(25.0f, s_Tolerance));
   CHECK_THAT(gpuLight.inverseRange, WithinAbs(0.25f, s_Tolerance));

   // No range means unlimited, which the shader reads as an inverse range of 0.
   CHECK(pk::ToGpuLight(pk::Light{}, rtm::matrix_identity()).inverseRange == 0.0f);
}


TEST_CASE("ToGpuLight's spot cone falls from 1 at the inner angle to 0 at the outer", "[renderer][light]") {
   const pk::Light light = {.Type = pk::LightType::Spot, .InnerConeAngle = 0.2f, .OuterConeAngle = 0.6f};
   const pk::GpuLight gpuLight = pk::ToGpuLight(light, rtm::matrix_identity());
   CHECK(gpuLight.type == pk::GpuLightType::Spot);
   const auto falloff = [&](const float angle) {
      return std::cos(angle) * gpuLight.spotScale + gpuLight.spotOffset;
   };
   CHECK_THAT(falloff(0.2f), WithinAbs(1.0f, 1e-4f));
   CHECK_THAT(falloff(0.6f), WithinAbs(0.0f, 1e-4f));
}


TEST_CASE("Exposure follows the saturation-based EV100 definition", "[renderer][exposure]") {
   // EV100 0 saturates at 1.2 cd/m2, and each step halves the exposure.
   CHECK_THAT(pk::ComputeExposure(0.0f), WithinAbs(1.0f / 1.2f, s_Tolerance));
   CHECK_THAT(pk::ComputeExposure(1.0f), WithinAbs(0.5f / 1.2f, s_Tolerance));

   // The light meter: 2.5 lux gives EV100 0, and doubling the light adds one stop.
   CHECK_THAT(pk::ComputeMeteredEv100(2.5f), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(pk::ComputeMeteredEv100(5.0f), WithinAbs(1.0f, s_Tolerance));
}
