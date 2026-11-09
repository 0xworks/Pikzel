#pragma once

#include "Pikzel/Renderer/Texture.h"

#include <array>
#include <cstdint>

namespace Pikzel {

class GraphicsDevice;
struct HdrImageData;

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
// See docs/Lighting.md for the maths.
//
// The maps hold relative values. The renderer scales them to luminance as it shades, by the
// Environment component's intensity, and rotates them to the component's entity as it looks
// them up (see SceneRenderer). Both are cheap there, while baking the maps is not, so
// brightening or turning an environment never needs the maps made again.
class EnvironmentMaps {
public:
   // An environment from an HDR panorama (equirectangular projection).
   EnvironmentMaps(GraphicsDevice& device, const HdrImageData& image);

   // A simple environment of a sky above the horizon and ground below it, for when there is
   // no panorama. The colors are linear RGB.
   EnvironmentMaps(GraphicsDevice& device, const std::array<float, 3>& skyColor, const std::array<float, 3>& groundColor);

   const Texture& GetEnvironmentCube() const;
   const Texture& GetSpecularCube() const;
   const Texture& GetIrradianceCube() const;
   const Texture& GetBrdfLookupTable() const;

private:
   // Builds everything from the environment cube's level 0, which the constructors fill.
   EnvironmentMaps(GraphicsDevice& device, const HdrImageData* image, const std::array<float, 3>& skyLuminance, const std::array<float, 3>& groundLuminance);

   Texture m_EnvironmentCube;
   Texture m_SpecularCube;
   Texture m_IrradianceCube;
   Texture m_BrdfLookupTable;
};

}
