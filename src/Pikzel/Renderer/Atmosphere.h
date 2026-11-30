#pragma once

#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Texture.h"

#include <array>
#include <optional>

namespace Pikzel {

class CommandList;
class GraphicsDevice;

// What the atmosphere's slow-changing lookup tables depend on (see SkyLight).
struct AtmosphereSettings {
   std::array<float, 3> groundAlbedo = {0.3f, 0.3f, 0.3f};
   float airDensity = 1.0f;
   float haze = 1.0f;

   bool operator==(const AtmosphereSettings&) const = default;
};

// The fraction of the sun's light, per channel, that crosses the atmosphere to the viewer (at
// VIEWER_ALTITUDE in Atmosphere.slang): what the sun lights surfaces with is its illuminance above
// the atmosphere times this. Near 1 with the sun overhead, and small and red near the horizon,
// where its light crosses dozens of times more air. It includes the planet's shadow: it falls to 0
// as the sun's disc sets below the horizon. sunDirection is the unit direction towards the sun, in
// world space (y up).
//
// It is computed on the CPU, by the same march as the transmittance table's (TransmittanceLut in
// AtmosphereLuts.slang), so that the light's colour is known before anything is drawn and needs no
// readback from the GPU. Its constants mirror Atmosphere.slang's, which a test checks against the
// table.
std::array<float, 3> ComputeSunTransmittance(const AtmosphereSettings& settings, const std::array<float, 3>& sunDirection);

// The sky as Earth's atmosphere makes it, from the sun's light scattered by air and haze, after
// Hillaire's "A Scalable and Production Ready Sky and Atmosphere Rendering Technique" (2020).
//
// Marching rays through the atmosphere for every pixel, and for every scattering event along
// them, is far too slow, so the work is split into lookup tables, made by compute shaders
// (AtmosphereLuts.slang):
//
//  - the transmittance table (256 x 64): the fraction of light that survives from a point to the
//    top of the atmosphere, by the point's altitude and the direction;
//  - the multiple scattering table (32 x 32): the light scattered twice or more arriving at a
//    point, by its altitude and the sun's angle from its zenith;
//  - the sky-view table (192 x 108): the sky the viewer sees, by direction.
//
// The first two depend only on the atmosphere, so they are made again only when its settings
// change. The sky view depends on the sun too, and is made again whenever it moves, which is cheap
// at its size; the skybox (Skybox.slang) then reads it, and adds the sun's disc, and the
// atmosphere's environment maps are made from it to light the scene (see EnvironmentMaps).
// See Atmosphere.slang for the model and docs/Lighting.md for the whole technique.
//
// The tables are shared by the frames in flight, like the renderer's shadow maps: Update's
// barriers make each frame's writes wait for the previous frame's reads.
class Atmosphere {
public:
   explicit Atmosphere(GraphicsDevice& device);

   // Records the passes that make the tables for these settings and this sun, if they were made
   // for others, leaving every table in the ShaderResource state. Returns whether the sky changed,
   // so the sky-view table was made again. sunDirection is the unit direction towards the sun, in
   // world space (y up), and sunIlluminance its illuminance above the atmosphere, in lux per
   // channel. Recorded outside any rendering pass, before anything this frame reads the tables.
   bool Update(CommandList& commandList, const AtmosphereSettings& settings, const std::array<float, 3>& sunDirection, const std::array<float, 3>& sunIlluminance);

   const Texture& GetTransmittanceLut() const;
   const Texture& GetSkyViewLut() const;

private:
   Texture m_TransmittanceLut;
   Texture m_MultipleScatteringLut;
   Texture m_SkyViewLut;
   Sampler m_Sampler;
   Pipeline m_TransmittancePipeline;
   Pipeline m_MultipleScatteringPipeline;
   Pipeline m_SkyViewPipeline;
   DescriptorSet m_TransmittanceSet;
   DescriptorSet m_MultipleScatteringSet;
   DescriptorSet m_SkyViewSet;
   // The settings the transmittance and multiple scattering tables were made for, and the sun
   // the sky-view table was made for, if any.
   std::optional<AtmosphereSettings> m_Settings;
   std::optional<std::array<float, 3>> m_SunDirection;
   std::optional<std::array<float, 3>> m_SunIlluminance;
};

}
