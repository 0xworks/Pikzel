#include "Pikzel/Renderer/Atmosphere.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/EnvironmentMaps.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Texture.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <memory>
#include <string>
#include <vector>

namespace pk = Pikzel;

// The atmosphere's sky, on the GPU: makes the sky-view table (see Atmosphere.h) for a few sun
// positions, reads it back, and checks it against what a real clear sky does. Skipped without a
// GPU. The table's rows go from the zenith (row 0) through the horizon (the middle) to the nadir
// (the last row), and its columns from towards the sun (column 0) to away from it.

namespace {

using Rgb = std::array<float, 3>;

std::unique_ptr<pk::GraphicsDevice>
TryCreateDevice() {
   try {
      return std::make_unique<pk::GraphicsDevice>();
   } catch (const std::exception&) {
      return nullptr;
   }
}


float
HalfToFloat(const uint16_t half) {
   const uint32_t sign = (half >> 15) & 1u;
   const uint32_t exponent = (half >> 10) & 0x1Fu;
   const uint32_t mantissa = half & 0x3FFu;
   float value = 0.0f;
   if (exponent == 0) {
      value = std::ldexp(static_cast<float>(mantissa), -24);
   } else if (exponent == 31) {
      value = mantissa == 0 ? INFINITY : NAN;
   } else {
      value = std::ldexp(static_cast<float>(mantissa | 0x400u), static_cast<int>(exponent) - 25);
   }
   return sign != 0 ? -value : value;
}


float
Luminance(const Rgb& color) {
   return 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2];
}


// The sky-view table, in cd/m^2, for a 100,000 lux white sun at this angle above the horizon.
class SkyView {
public:
   SkyView(pk::GraphicsDevice& device, pk::Atmosphere& atmosphere, const float sunElevationDegrees) {
      const float elevation = sunElevationDegrees * 3.14159265f / 180.0f;
      const std::array<float, 3> sunDirection = {std::cos(elevation), std::sin(elevation), 0.0f};
      const pk::Texture& lut = atmosphere.GetSkyViewLut();
      m_Width = lut.GetWidth();
      m_Height = lut.GetHeight();
      const uint32_t alignment = device.GetTextureCopyRowAlignment();
      const uint32_t rowPitch = (m_Width * 8 + alignment - 1) / alignment * alignment;
      const pk::Buffer readback(device, pk::BufferSettings{.size = rowPitch * m_Height, .isHostReadable = true});
      device.RunCommands([&](pk::CommandList& commands) {
         atmosphere.Update(commands, {}, sunDirection, {100000.0f, 100000.0f, 100000.0f});
         commands.TransitionTexture(lut, pk::TextureState::ShaderResource, pk::TextureState::CopySource);
         commands.CopyTextureToBuffer(lut, {.width = m_Width, .height = m_Height}, readback, rowPitch);
         commands.TransitionTexture(lut, pk::TextureState::CopySource, pk::TextureState::ShaderResource);
      });
      std::vector<std::byte> bytes(rowPitch * m_Height);
      readback.Read(bytes);
      for (uint32_t y = 0; y < m_Height; ++y) {
         for (uint32_t x = 0; x < m_Width; ++x) {
            std::array<uint16_t, 4> texel = {};
            std::memcpy(texel.data(), bytes.data() + y * rowPitch + x * 8, sizeof(texel));
            m_Texels.push_back({HalfToFloat(texel[0]), HalfToFloat(texel[1]), HalfToFloat(texel[2])});
         }
      }
   }

   const Rgb& At(const uint32_t x, const uint32_t y) const {
      return m_Texels[y * m_Width + x];
   }

   uint32_t GetWidth() const {
      return m_Width;
   }

   uint32_t GetHeight() const {
      return m_Height;
   }

   // The last row above the horizon, and the first below it.
   uint32_t GetSkyHorizonRow() const {
      return m_Height / 2 - 1;
   }

   uint32_t GetGroundHorizonRow() const {
      return m_Height / 2;
   }

   bool IsFiniteAndPositive() const {
      for (const Rgb& texel : m_Texels) {
         for (const float value : texel) {
            if (!std::isfinite(value) || value < 0.0f) {
               return false;
            }
         }
      }
      return true;
   }

private:
   uint32_t m_Width = 0;
   uint32_t m_Height = 0;
   std::vector<Rgb> m_Texels;
};


std::string
Describe(const char* name, const Rgb& color) {
   return std::format("{}: ({:.1f}, {:.1f}, {:.1f}), luminance {:.1f} cd/m^2", name, color[0], color[1], color[2], Luminance(color));
}

}


TEST_CASE("The atmosphere makes a blue daytime sky, brightest towards the horizon, over a sunlit ground", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::Atmosphere atmosphere(*device);
   const SkyView sky(*device, atmosphere, 60.0f);
   REQUIRE(sky.IsFiniteAndPositive());

   // Away from the sun, so its glow does not count.
   const uint32_t away = sky.GetWidth() - 1;
   const Rgb& zenith = sky.At(away, 0);
   const Rgb& horizon = sky.At(away, sky.GetSkyHorizonRow());
   const Rgb& nadir = sky.At(away, sky.GetHeight() - 1);
   INFO(Describe("zenith", zenith));
   INFO(Describe("horizon", horizon));
   INFO(Describe("nadir", nadir));

   // Blue, at the thousands of cd/m^2 a clear day's sky has.
   CHECK(zenith[2] > zenith[1]);
   CHECK(zenith[1] > zenith[0]);
   CHECK(Luminance(zenith) > 1000.0f);
   CHECK(Luminance(zenith) < 20000.0f);
   // Paler and brighter at the horizon, through more air.
   CHECK(Luminance(horizon) > Luminance(zenith));
   CHECK(horizon[2] / horizon[0] < zenith[2] / zenith[0]);
   // The ground straight down reflects about albedo / pi of the sun's illuminance on it (0.3 / pi
   // of 100,000 lux at 60 degrees, about 8,000 cd/m^2), dimmed a little by the atmosphere.
   CHECK(Luminance(nadir) > 4000.0f);
   CHECK(Luminance(nadir) < 12000.0f);
}


TEST_CASE("The atmosphere makes a red sunset towards the sun, and a dark night", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::Atmosphere atmosphere(*device);

   const SkyView sunset(*device, atmosphere, 2.0f);
   REQUIRE(sunset.IsFiniteAndPositive());
   const Rgb& towardsSun = sunset.At(0, sunset.GetSkyHorizonRow());
   const Rgb& awayFromSun = sunset.At(sunset.GetWidth() - 1, sunset.GetSkyHorizonRow());
   INFO(Describe("towards the sun", towardsSun));
   INFO(Describe("away from the sun", awayFromSun));
   CHECK(towardsSun[0] > towardsSun[2]);
   CHECK(Luminance(towardsSun) > 2.0f * Luminance(awayFromSun));

   // With the sun 30 degrees below the horizon, no sunlight reaches the air the viewer sees.
   const SkyView night(*device, atmosphere, -30.0f);
   REQUIRE(night.IsFiniteAndPositive());
   INFO(Describe("night zenith", night.At(0, 0)));
   CHECK(Luminance(night.At(0, 0)) < 0.01f);
}


namespace {

// The irradiance (divided by pi, as the cube stores it) on a vertical surface facing +X, the
// centre of the irradiance cube's first face, from the atmosphere's environment maps for a
// 100,000 lux white sun at this elevation, along +X or -X.
Rgb
ReadIrradianceFacingX(pk::GraphicsDevice& device, pk::Atmosphere& atmosphere, pk::EnvironmentMaps& maps, const float sunElevationDegrees, const bool isSunAlongX) {
   const float elevation = sunElevationDegrees * 3.14159265f / 180.0f;
   const float x = isSunAlongX ? std::cos(elevation) : -std::cos(elevation);
   const std::array<float, 3> sunDirection = {x, std::sin(elevation), 0.0f};
   const pk::Texture& cube = maps.GetIrradianceCube();
   const uint32_t size = cube.GetWidth();
   const uint32_t alignment = device.GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (size * 8 + alignment - 1) / alignment * alignment;
   const pk::Buffer readback(device, pk::BufferSettings{.size = rowPitch * size, .isHostReadable = true});
   device.RunCommands([&](pk::CommandList& commands) {
      if (atmosphere.Update(commands, {}, sunDirection, {100000.0f, 100000.0f, 100000.0f})) {
         maps.Update(commands, sunDirection);
      }
      commands.TransitionTexture(cube, pk::TextureState::ShaderResource, pk::TextureState::CopySource);
      commands.CopyTextureToBuffer(cube, {.width = size, .height = size}, readback, rowPitch);
      commands.TransitionTexture(cube, pk::TextureState::CopySource, pk::TextureState::ShaderResource);
   });
   std::vector<std::byte> bytes(rowPitch * size);
   readback.Read(bytes);
   std::array<uint16_t, 4> texel = {};
   std::memcpy(texel.data(), bytes.data() + (size / 2) * rowPitch + (size / 2) * 8, sizeof(texel));
   return {HalfToFloat(texel[0]), HalfToFloat(texel[1]), HalfToFloat(texel[2])};
}

}


TEST_CASE("The atmosphere's environment maps light surfaces with its sky, brighter towards the sun", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::Atmosphere atmosphere(*device);
   pk::EnvironmentMaps maps(*device, atmosphere);

   const Rgb towardsSun = ReadIrradianceFacingX(*device, atmosphere, maps, 30.0f, true);
   const Rgb awayFromSun = ReadIrradianceFacingX(*device, atmosphere, maps, 30.0f, false);
   INFO(Describe("facing the sun", towardsSun));
   INFO(Describe("facing away", awayFromSun));
   for (const Rgb& color : {towardsSun, awayFromSun}) {
      for (const float value : color) {
         CHECK(std::isfinite(value));
      }
   }
   // A wall lit by half the sky and half the ground: a few thousand lux, so about a thousand once
   // divided by pi. The sun's own light is not included: the directional light adds it.
   CHECK(Luminance(awayFromSun) > 300.0f);
   CHECK(Luminance(awayFromSun) < 5000.0f);
   CHECK(Luminance(towardsSun) > Luminance(awayFromSun));

   const Rgb night = ReadIrradianceFacingX(*device, atmosphere, maps, -30.0f, true);
   INFO(Describe("night", night));
   CHECK(Luminance(night) < 0.01f);
}


namespace {

std::array<float, 3>
SunDirectionAt(const float elevationDegrees) {
   const float elevation = elevationDegrees * 3.14159265f / 180.0f;
   return {std::cos(elevation), std::sin(elevation), 0.0f};
}

}


TEST_CASE("The sun's light crosses the atmosphere nearly whole from overhead, red and dim from near the horizon, and not at all from below it", "[renderer]") {
   const pk::AtmosphereSettings settings;

   // Straight down through the air, about 8 km of it at sea level's density: a few percent of
   // red is lost, a quarter of blue.
   const Rgb overhead = pk::ComputeSunTransmittance(settings, SunDirectionAt(90.0f));
   INFO(std::format("overhead: ({:.3f}, {:.3f}, {:.3f})", overhead[0], overhead[1], overhead[2]));
   CHECK(overhead[0] > 0.9f);
   CHECK(overhead[2] > 0.7f);
   CHECK(overhead[0] > overhead[1]);
   CHECK(overhead[1] > overhead[2]);
   CHECK(overhead[0] <= 1.0f);

   // Two degrees up, through about twenty times as much air: orange-red, and much dimmer.
   const Rgb low = pk::ComputeSunTransmittance(settings, SunDirectionAt(2.0f));
   INFO(std::format("2 degrees: ({:.4f}, {:.4f}, {:.4f})", low[0], low[1], low[2]));
   CHECK(low[0] > 0.1f);
   CHECK(low[0] < 0.5f * overhead[0]);
   CHECK(low[0] > 5.0f * low[2]);
   CHECK(low[1] > low[2]);

   // Below the horizon, the planet is in the way.
   const Rgb below = pk::ComputeSunTransmittance(settings, SunDirectionAt(-1.0f));
   CHECK(below == Rgb{0.0f, 0.0f, 0.0f});

   // Less air lets more through.
   const Rgb thin = pk::ComputeSunTransmittance({.airDensity = 0.5f, .haze = 0.5f}, SunDirectionAt(2.0f));
   CHECK(thin[2] > low[2]);
}


TEST_CASE("The sun's light fades out as its disc sets, rather than vanishing at once", "[renderer]") {
   const pk::AtmosphereSettings settings;
   // The horizon is about 0.1 degrees below horizontal from 10 m up, and the disc 0.53 degrees
   // across: just under half of it is above the horizon when its centre is at 0.
   const Rgb highest = pk::ComputeSunTransmittance(settings, SunDirectionAt(0.3f));
   const Rgb middle = pk::ComputeSunTransmittance(settings, SunDirectionAt(-0.1f));
   const Rgb lowest = pk::ComputeSunTransmittance(settings, SunDirectionAt(-0.4f));
   INFO(std::format("red: {:.5f}, {:.5f}, {:.5f}", highest[0], middle[0], lowest[0]));
   CHECK(middle[0] > 0.0f);
   CHECK(middle[0] < highest[0]);
   CHECK(lowest[0] == 0.0f);
}


namespace {

// Atmosphere.slang's TransmittanceLutUv, for the viewer's distance from the planet's centre.
std::array<float, 2>
TransmittanceLutUv(const float r, const float mu) {
   constexpr float planetRadius = 6360.0f;
   constexpr float atmosphereRadius = 6460.0f;
   const float horizonLimit = std::sqrt(atmosphereRadius * atmosphereRadius - planetRadius * planetRadius);
   const float rho = std::sqrt(r * r - planetRadius * planetRadius);
   const float rayLength = -r * mu + std::sqrt(r * r * (mu * mu - 1.0f) + atmosphereRadius * atmosphereRadius);
   const float minDistance = atmosphereRadius - r;
   const float maxDistance = rho + horizonLimit;
   return {(rayLength - minDistance) / (maxDistance - minDistance), rho / horizonLimit};
}

}


TEST_CASE("The sun's transmittance computed on the CPU matches the GPU's transmittance table", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::Atmosphere atmosphere(*device);
   const pk::AtmosphereSettings settings = {.airDensity = 1.5f, .haze = 2.0f};
   const pk::Texture& lut = atmosphere.GetTransmittanceLut();
   const uint32_t width = lut.GetWidth();
   const uint32_t height = lut.GetHeight();
   const uint32_t alignment = device->GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (width * 8 + alignment - 1) / alignment * alignment;
   const pk::Buffer readback(*device, pk::BufferSettings{.size = rowPitch * height, .isHostReadable = true});
   device->RunCommands([&](pk::CommandList& commands) {
      atmosphere.Update(commands, settings, SunDirectionAt(30.0f), {100000.0f, 100000.0f, 100000.0f});
      commands.TransitionTexture(lut, pk::TextureState::ShaderResource, pk::TextureState::CopySource);
      commands.CopyTextureToBuffer(lut, {.width = width, .height = height}, readback, rowPitch);
      commands.TransitionTexture(lut, pk::TextureState::CopySource, pk::TextureState::ShaderResource);
   });
   std::vector<std::byte> bytes(rowPitch * height);
   readback.Read(bytes);
   const auto texel = [&](const uint32_t x, const uint32_t y) {
      std::array<uint16_t, 4> half = {};
      std::memcpy(half.data(), bytes.data() + y * rowPitch + x * 8, sizeof(half));
      return Rgb{HalfToFloat(half[0]), HalfToFloat(half[1]), HalfToFloat(half[2])};
   };

   // Samples the table as the skybox's linear sampler does, clamped at its edges.
   const auto sample = [&](const std::array<float, 2>& uv) {
      const float x = std::clamp(uv[0] * static_cast<float>(width) - 0.5f, 0.0f, static_cast<float>(width - 1));
      const float y = std::clamp(uv[1] * static_cast<float>(height) - 0.5f, 0.0f, static_cast<float>(height - 1));
      const uint32_t x0 = static_cast<uint32_t>(x);
      const uint32_t y0 = static_cast<uint32_t>(y);
      const uint32_t x1 = std::min(x0 + 1, width - 1);
      const uint32_t y1 = std::min(y0 + 1, height - 1);
      const float fx = x - static_cast<float>(x0);
      const float fy = y - static_cast<float>(y0);
      Rgb result = {};
      for (std::size_t channel = 0; channel < 3; ++channel) {
         const float top = std::lerp(texel(x0, y0)[channel], texel(x1, y0)[channel], fx);
         const float bottom = std::lerp(texel(x0, y1)[channel], texel(x1, y1)[channel], fx);
         result[channel] = std::lerp(top, bottom, fy);
      }
      return result;
   };

   for (const float elevation : {90.0f, 45.0f, 20.0f, 10.0f, 5.0f, 2.0f}) {
      const std::array<float, 3> sunDirection = SunDirectionAt(elevation);
      const Rgb cpu = pk::ComputeSunTransmittance(settings, sunDirection);
      const Rgb gpu = sample(TransmittanceLutUv(6360.0f + 0.01f, sunDirection[1]));
      INFO(std::format("{} degrees: CPU ({:.4f}, {:.4f}, {:.4f}), GPU ({:.4f}, {:.4f}, {:.4f})", elevation, cpu[0], cpu[1], cpu[2], gpu[0], gpu[1], gpu[2]));
      for (std::size_t channel = 0; channel < 3; ++channel) {
         // Half floats, and the table's interpolation between texels.
         CHECK(std::abs(cpu[channel] - gpu[channel]) <= 0.005f + 0.03f * gpu[channel]);
      }
   }
}
