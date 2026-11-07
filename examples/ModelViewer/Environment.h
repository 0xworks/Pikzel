#pragma once

#include "Pikzel/Renderer/Texture.h"

#include <array>
#include <cstdint>

namespace Pikzel {
class GraphicsDevice;
struct HdrImageData;
}

// The light surrounding the scene, prepared for image-based lighting (IBL).
//
// An environment is everything visible from a point: sky, ground, distant surroundings.
// Image-based lighting lights surfaces with it, so that every direction contributes light,
// not just a handful of punctual lights. That is what makes metals look like metal: a
// smooth metal shows nothing but its reflection of the environment.
//
// Evaluating that integral per pixel is far too slow, so it is precomputed, on the GPU with
// compute shaders (Ibl.slang), when the environment is created:
//
//  - the environment cube: the environment itself, with a full mip chain. The skybox shows
//    it, and the other textures are made from it;
//  - the specular cube: the environment blurred by the GGX specular lobe, one mip level per
//    roughness, from a mirror in level 0 to fully rough in the last;
//  - the irradiance cube: for each normal, the light a diffuse surface facing that way
//    receives (divided by pi, ready to multiply by albedo);
//  - the BRDF lookup table: the specular BRDF integrated over the hemisphere, as a scale
//    and bias to F0, by N.V and roughness. It does not depend on the environment at all,
//    but is computed alongside the rest.
//
// See docs/Lighting.md for the maths. Values are luminance, in candela per square metre.
class Environment {
public:
   // An environment from an HDR panorama (equirectangular projection), whose texel values
   // are taken as luminance.
   Environment(Pikzel::GraphicsDevice& device, const Pikzel::HdrImageData& image);

   // A simple environment of a sky above the horizon and ground below it, for when there is
   // no panorama. Luminances are linear RGB, in candela per square metre.
   Environment(Pikzel::GraphicsDevice& device, const std::array<float, 3>& skyLuminance, const std::array<float, 3>& groundLuminance);

   const Pikzel::Texture& GetEnvironmentCube() const;
   const Pikzel::Texture& GetSpecularCube() const;
   const Pikzel::Texture& GetIrradianceCube() const;
   const Pikzel::Texture& GetBrdfLookupTable() const;

private:
   // Builds everything from the environment cube's level 0, which the constructors fill.
   Environment(Pikzel::GraphicsDevice& device, const Pikzel::HdrImageData* image, const std::array<float, 3>& skyLuminance, const std::array<float, 3>& groundLuminance);

   Pikzel::Texture m_EnvironmentCube;
   Pikzel::Texture m_SpecularCube;
   Pikzel::Texture m_IrradianceCube;
   Pikzel::Texture m_BrdfLookupTable;
};
