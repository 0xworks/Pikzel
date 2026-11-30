#include "Pikzel/Renderer/Atmosphere.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GpuProfiler.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Shader.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace Pikzel {


namespace {

// Hillaire's sizes. Transmittance changes fastest near the horizon and the ground, which its
// mapping spends most texels on (see Atmosphere.slang); multiple scattering varies slowly. The
// sky view is a little over one texel per degree of azimuth and zenith angle on average, more
// near the horizon, and its bilinear filtering hides the rest.
constexpr uint32_t s_TransmittanceWidth = 256;
constexpr uint32_t s_TransmittanceHeight = 64;
constexpr uint32_t s_MultipleScatteringSize = 32;
constexpr uint32_t s_SkyViewWidth = 192;
constexpr uint32_t s_SkyViewHeight = 108;

// 16-bit floats: transmittance is between 0 and 1, and the sky view, which includes the sun's
// illuminance, ranges from fractions of a cd/m^2 at twilight to tens of thousands near the sun.
constexpr Format s_Format = Format::RGBA16Float;

// AtmosphereLuts.slang declares a group size of 8x8 threads.
constexpr uint32_t s_GroupSize = 8;

// Mirrors AtmosphereConstants in AtmosphereLuts.slang: the push constants of every pass.
struct AtmosphereConstants {
   std::array<float, 3> groundAlbedo = {};
   float airDensity = 1.0f;
   std::array<float, 3> sunIlluminance = {};
   float haze = 1.0f;
   float cosSunZenith = 1.0f;
   float padding0 = 0.0f;
   float padding1 = 0.0f;
   float padding2 = 0.0f;
};

static_assert(offsetof(AtmosphereConstants, airDensity) == 12);
static_assert(offsetof(AtmosphereConstants, sunIlluminance) == 16);
static_assert(offsetof(AtmosphereConstants, haze) == 28);
static_assert(offsetof(AtmosphereConstants, cosSunZenith) == 32);
static_assert(sizeof(AtmosphereConstants) == 48);

// The positions of the ranges in each pass's descriptor set: the output first, then the tables it
// reads (registers t0 and t1 in AtmosphereLuts.slang), then the sampler.
constexpr uint32_t s_OutputRange = 0;
constexpr uint32_t s_TransmittanceRange = 1;
constexpr uint32_t s_MultipleScatteringRange = 2;

// The atmosphere's constants that transmittance depends on, as in Atmosphere.slang (which explains
// them): kilometres, and coefficients per kilometre. Scattering by air is per channel (red, green,
// blue), and so is the ozone's absorption.
constexpr float s_PlanetRadius = 6360.0f;
constexpr float s_AtmosphereRadius = 6460.0f;
constexpr float s_ViewerAltitude = 0.01f;
constexpr std::array<float, 3> s_RayleighScattering = {5.802e-3f, 13.558e-3f, 33.1e-3f};
constexpr float s_RayleighScaleHeight = 8.0f;
constexpr float s_MieExtinction = 3.996e-3f + 0.444e-3f;
constexpr float s_MieScaleHeight = 1.2f;
constexpr std::array<float, 3> s_OzoneAbsorption = {0.650e-3f, 1.881e-3f, 0.085e-3f};
constexpr float s_OzoneCentreAltitude = 25.0f;
constexpr float s_OzoneHalfWidth = 15.0f;
constexpr float s_SunAngularRadius = 0.004654f;
// TRANSMITTANCE_STEP_COUNT in AtmosphereLuts.slang.
constexpr uint32_t s_TransmittanceStepCount = 40;


// A pass that writes one table and reads inputCount others (0 to 2), in the order above.
Pipeline
CreatePassPipeline(GraphicsDevice& device, const char* entryPoint, const uint32_t inputCount) {
   const Shader shader(device, "AtmosphereLuts", entryPoint);
   DescriptorSetLayout set = {.registerSpace = 1};
   set.ranges.push_back({.type = DescriptorType::StorageTexture, .baseRegister = 0});
   for (uint32_t input = 0; input < inputCount; ++input) {
      set.ranges.push_back({.type = DescriptorType::Texture, .baseRegister = input});
   }
   if (inputCount > 0) {
      set.ranges.push_back({.type = DescriptorType::Sampler, .baseRegister = 0});
   }
   return Pipeline(device, ComputePipelineSettings{.computeShader = &shader, .descriptorSets = {set}, .pushConstantsSize = sizeof(AtmosphereConstants)});
}


Texture
CreateLut(GraphicsDevice& device, const uint32_t width, const uint32_t height) {
   return Texture(device, {.width = width, .height = height, .format = s_Format, .usage = TextureUsage::ShaderResource | TextureUsage::Storage});
}


uint32_t
GroupCount(const uint32_t size) {
   return (size + s_GroupSize - 1) / s_GroupSize;
}


// Writes texture from pipeline: from the ShaderResource state the previous frame (or the
// constructor) left it in, which makes the writes wait for earlier reads, and back to it, which
// makes later reads wait for the writes.
void
RunPass(CommandList& commandList, const Pipeline& pipeline, const DescriptorSet& set, const Texture& texture, const AtmosphereConstants& constants) {
   commandList.TransitionTexture(texture, TextureState::ShaderResource, TextureState::Storage);
   commandList.BindPipeline(pipeline);
   commandList.BindDescriptorSet(0, set);
   commandList.PushConstants(constants);
   commandList.Dispatch(GroupCount(texture.GetWidth()), GroupCount(texture.GetHeight()));
   commandList.TransitionTexture(texture, TextureState::Storage, TextureState::ShaderResource);
}

}


// The tables are left in the ShaderResource state, as Update leaves them, so that Update can
// always start from there, and so that the skybox's descriptor set can point at them before the
// first Update (a bound texture must be in the state its descriptor expects, even when it is not
// read). Their contents are undefined until then; the skybox only reads them after an Update.
Atmosphere::Atmosphere(GraphicsDevice& device)
: m_TransmittanceLut(CreateLut(device, s_TransmittanceWidth, s_TransmittanceHeight))
, m_MultipleScatteringLut(CreateLut(device, s_MultipleScatteringSize, s_MultipleScatteringSize))
, m_SkyViewLut(CreateLut(device, s_SkyViewWidth, s_SkyViewHeight))
, m_Sampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::ClampToEdge})
, m_TransmittancePipeline(CreatePassPipeline(device, "TransmittanceLut", 0))
, m_MultipleScatteringPipeline(CreatePassPipeline(device, "MultipleScatteringLut", 1))
, m_SkyViewPipeline(CreatePassPipeline(device, "SkyViewLut", 2))
, m_TransmittanceSet(device, m_TransmittancePipeline, 0)
, m_MultipleScatteringSet(device, m_MultipleScatteringPipeline, 0)
, m_SkyViewSet(device, m_SkyViewPipeline, 0) {
   m_TransmittanceSet.SetStorageTexture(s_OutputRange, m_TransmittanceLut, 0);

   m_MultipleScatteringSet.SetStorageTexture(s_OutputRange, m_MultipleScatteringLut, 0);
   m_MultipleScatteringSet.SetTexture(s_TransmittanceRange, m_TransmittanceLut);
   m_MultipleScatteringSet.SetSampler(s_TransmittanceRange + 1, m_Sampler);

   m_SkyViewSet.SetStorageTexture(s_OutputRange, m_SkyViewLut, 0);
   m_SkyViewSet.SetTexture(s_TransmittanceRange, m_TransmittanceLut);
   m_SkyViewSet.SetTexture(s_MultipleScatteringRange, m_MultipleScatteringLut);
   m_SkyViewSet.SetSampler(s_MultipleScatteringRange + 1, m_Sampler);

   device.RunCommands([&](CommandList& commandList) {
      for (const Texture* texture : {&m_TransmittanceLut, &m_MultipleScatteringLut, &m_SkyViewLut}) {
         commandList.TransitionTexture(*texture, TextureState::Undefined, TextureState::ShaderResource);
      }
   });
}


bool
Atmosphere::Update(CommandList& commandList, const AtmosphereSettings& settings, const std::array<float, 3>& sunDirection, const std::array<float, 3>& sunIlluminance) {
   PKZL_PROFILE_FUNCTION();
   const bool isSettingsChanged = m_Settings != settings;
   if (!isSettingsChanged && m_SunDirection == sunDirection && m_SunIlluminance == sunIlluminance) {
      return false;
   }
   PKZL_PROFILE_GPU_SCOPE(commandList, "Atmosphere");
   const AtmosphereConstants constants = {
      .groundAlbedo = settings.groundAlbedo,
      .airDensity = settings.airDensity,
      .sunIlluminance = sunIlluminance,
      .haze = settings.haze,
      // The tables are made for a viewer whose up is the world's y axis.
      .cosSunZenith = sunDirection[1],
   };

   // Transmittance first: the multiple scattering table reads it, and the sky view reads both.
   if (isSettingsChanged) {
      RunPass(commandList, m_TransmittancePipeline, m_TransmittanceSet, m_TransmittanceLut, constants);
      RunPass(commandList, m_MultipleScatteringPipeline, m_MultipleScatteringSet, m_MultipleScatteringLut, constants);
      m_Settings = settings;
   }
   RunPass(commandList, m_SkyViewPipeline, m_SkyViewSet, m_SkyViewLut, constants);
   m_SunDirection = sunDirection;
   m_SunIlluminance = sunIlluminance;
   return true;
}


// The march is TransmittanceLut's in AtmosphereLuts.slang: optical depth summed over steps that
// grow with the square of their index, each sampled at its midpoint, in the plane of the viewer's
// up (y) and the sun, where the viewer is at (0, r) and the ray goes along (sin, cos) of its angle
// from the zenith. Only the sun's elevation matters, since the atmosphere is the same all around
// the vertical.
std::array<float, 3>
ComputeSunTransmittance(const AtmosphereSettings& settings, const std::array<float, 3>& sunDirection) {
   const float r = s_PlanetRadius + s_ViewerAltitude;

   // The sun's disc is half a degree across, so it does not vanish at once: it sinks below the
   // horizon over about two minutes of a real sunset. The fraction of it still above the horizon
   // is taken as linear in its centre's elevation, which is close enough for a disc this small,
   // and keeps the light from popping off as the sun crosses the horizon. The horizon is a little
   // below horizontal, by the angle the planet's curve leaves from VIEWER_ALTITUDE.
   const float cosHorizonZenith = -std::sqrt(r * r - s_PlanetRadius * s_PlanetRadius) / r;
   const float sunElevation = std::asin(std::clamp(sunDirection[1], -1.0f, 1.0f));
   const float horizonElevation = std::asin(cosHorizonZenith);
   const float visibleFraction = std::clamp((sunElevation - horizonElevation) / (2.0f * s_SunAngularRadius) + 0.5f, 0.0f, 1.0f);
   if (visibleFraction == 0.0f) {
      return {0.0f, 0.0f, 0.0f};
   }

   // While the disc is setting, the light that is left comes from just above the horizon.
   const float mu = std::max(sunDirection[1], cosHorizonZenith);
   const float sinZenith = std::sqrt(std::max(1.0f - mu * mu, 0.0f));
   // Where the ray leaves the atmosphere: the far root of |(0, r) + t (sin, mu)| = top radius.
   const float rayLength = -r * mu + std::sqrt(std::max(r * r * (mu * mu - 1.0f) + s_AtmosphereRadius * s_AtmosphereRadius, 0.0f));

   std::array<float, 3> opticalDepth = {};
   float previousDistance = 0.0f;
   for (uint32_t stepIndex = 0; stepIndex < s_TransmittanceStepCount; ++stepIndex) {
      const float fraction = static_cast<float>(stepIndex + 1) / static_cast<float>(s_TransmittanceStepCount);
      const float stepEnd = rayLength * fraction * fraction;
      const float stepLength = stepEnd - previousDistance;
      const float distance = previousDistance + 0.5f * stepLength;
      previousDistance = stepEnd;

      const float x = distance * sinZenith;
      const float y = r + distance * mu;
      const float altitude = std::sqrt(x * x + y * y) - s_PlanetRadius;
      const float rayleighDensity = settings.airDensity * std::exp(-altitude / s_RayleighScaleHeight);
      const float mieDensity = settings.haze * std::exp(-altitude / s_MieScaleHeight);
      const float ozoneDensity = std::max(0.0f, 1.0f - std::abs(altitude - s_OzoneCentreAltitude) / s_OzoneHalfWidth);
      for (std::size_t channel = 0; channel < 3; ++channel) {
         const float extinction = s_RayleighScattering[channel] * rayleighDensity + s_MieExtinction * mieDensity + s_OzoneAbsorption[channel] * ozoneDensity;
         opticalDepth[channel] += extinction * stepLength;
      }
   }

   std::array<float, 3> transmittance = {};
   for (std::size_t channel = 0; channel < 3; ++channel) {
      transmittance[channel] = visibleFraction * std::exp(-opticalDepth[channel]);
   }
   return transmittance;
}


const Texture&
Atmosphere::GetTransmittanceLut() const {
   return m_TransmittanceLut;
}


const Texture&
Atmosphere::GetSkyViewLut() const {
   return m_SkyViewLut;
}

}
