#pragma once

#include "Pikzel/Renderer/Texture.h"

#include <array>
#include <cstdint>
#include <memory>

namespace Pikzel {

class Atmosphere;
class CommandList;
class GraphicsDevice;
struct EnvironmentMapPasses;
struct HdrImageData;

// The light surrounding the scene, prepared for image-based lighting (IBL).
//
// An environment is everything visible from a point: sky, ground, distant surroundings.
// Image-based lighting lights surfaces with it, so that every direction contributes light,
// not just a handful of punctual lights. That is what makes metals look like metal: a
// smooth metal shows nothing but its reflection of the environment.
//
// Evaluating that integral per pixel is far too slow, so it is precomputed, on the GPU with
// compute shaders (Ibl.slang):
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
// A panorama or a gradient sky is prepared once, when the maps are made, which waits for the
// GPU. An atmosphere changes whenever its sun moves, so its maps are made smaller (its sky is
// smooth) and are remade by Update, recorded into a frame like any other pass.
//
// The maps hold relative values. The renderer scales them to luminance as it shades, by the
// SkyLight component's intensity, and rotates them to the component's entity as it looks
// them up (see SceneRenderer). Both are cheap there, while baking the maps is not, so
// brightening or turning an environment never needs the maps made again. An atmosphere's maps
// are already in luminance and world space.
class EnvironmentMaps {
public:
   // An environment from an HDR panorama (equirectangular projection).
   EnvironmentMaps(GraphicsDevice& device, const HdrImageData& image);

   // A simple environment of a sky above the horizon and ground below it, for when there is
   // no panorama. The colors are linear RGB.
   EnvironmentMaps(GraphicsDevice& device, const std::array<float, 3>& skyColor, const std::array<float, 3>& groundColor);

   // An environment of the atmosphere's sky, as its sky-view table holds it (see Atmosphere),
   // without the sun's disc: the scene's directional light is the sun's direct light already,
   // and the disc would add it again. The maps hold nothing until the first Update.
   EnvironmentMaps(GraphicsDevice& device, const Atmosphere& atmosphere);

   ~EnvironmentMaps();
   EnvironmentMaps(EnvironmentMaps&& other) noexcept;
   EnvironmentMaps& operator=(EnvironmentMaps&& other) noexcept;

   // For an atmosphere's maps only: records the passes that remake the maps from the sky-view
   // table, which must be up to date by then (Atmosphere::Update recorded before this).
   // sunDirection is the unit direction towards the sun, in world space, which the table's
   // azimuths are measured from. The maps are left in the ShaderResource state; barriers make
   // the writes wait for earlier frames' reads, so the maps can be shared by frames in flight.
   void Update(CommandList& commandList, const std::array<float, 3>& sunDirection);

   const Texture& GetEnvironmentCube() const;
   const Texture& GetSpecularCube() const;
   const Texture& GetIrradianceCube() const;
   const Texture& GetBrdfLookupTable() const;

private:
   // Makes the textures, with undefined contents. The public constructors fill them.
   EnvironmentMaps(GraphicsDevice& device, uint32_t environmentSize, uint32_t specularSize);

   Texture m_EnvironmentCube;
   Texture m_SpecularCube;
   Texture m_IrradianceCube;
   Texture m_BrdfLookupTable;
   // For an atmosphere's maps, the passes Update records, kept between updates. Null for the
   // others, whose passes are thrown away once the maps are made.
   std::unique_ptr<EnvironmentMapPasses> m_Passes;
};

}
