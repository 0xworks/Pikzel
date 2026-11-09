#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Texture.h"

#include <cstdint>
#include <optional>
#include <vector>

// Renderer internal: the GPU side of assets, as SceneRenderer keeps them.
//
//  - A TextureAsset becomes a Texture, with its mip chain, sRGB or linear as the importer
//    decided.
//  - A MaterialAsset becomes a GpuMaterial: a small constant buffer of its factors and a
//    descriptor set binding its textures, created once.
//  - A MeshAsset becomes a GpuMesh: a vertex and an index buffer, and its submeshes as
//    ranges of them, each naming its material by asset id.
//
// A mesh names its materials, and a material its textures, by id rather than by pointer:
// each is loaded, and may be reloaded, on its own, and the renderer looks the current one
// up as it draws.
namespace Pikzel {

class GraphicsDevice;
class Sampler;

// A material's GPU resources, and the pipeline state it needs.
struct GpuMaterial {
   Buffer constants;
   DescriptorSet descriptorSet;
   // The textures the descriptor set binds, so that reloading one also rebuilds this.
   std::vector<AssetId> textures;
   bool isBlended = false;
   bool isAlphaTested = false;
   bool isDoubleSided = false;
};

// One submesh: a range of its mesh's buffers, drawn with one material.
struct GpuSubmesh {
   uint32_t firstIndex = 0;
   uint32_t indexCount = 0;
   uint32_t baseVertex = 0;
   // Empty means the renderer's default material.
   std::optional<AssetId> material;
   // In the mesh's local space.
   BoundingBox bounds;
};

struct GpuMesh {
   Buffer vertexBuffer;
   Buffer indexBuffer;
   std::vector<GpuSubmesh> submeshes;
};

// The textures a material's descriptor set binds, one per slot of MaterialBinding. Slots
// a material has no texture for are given a white texture, which leaves the matching
// factor unchanged.
struct MaterialTextures {
   const Texture& baseColor;
   const Texture& metallicRoughness;
   const Texture& occlusion;
   const Texture& emissive;
   const Texture& normal;
};

// Positions of the material descriptor set's ranges (see GetMaterialSetLayout), which is how
// DescriptorSet refers to them.
enum MaterialBinding : uint32_t {
   MaterialBindingConstants,
   MaterialBindingBaseColor,
   MaterialBindingMetallicRoughness,
   MaterialBindingOcclusion,
   MaterialBindingEmissive,
   MaterialBindingNormal,
   MaterialBindingSampler,
};

// The material descriptor set: constants b0, textures t0-t4 and sampler s0, in space2, in
// the order of MaterialBinding. The main and shadow pipelines both use this layout, so one
// descriptor set per material serves both.
DescriptorSetLayout GetMaterialSetLayout();

Texture UploadTexture(GraphicsDevice& device, const TextureAsset& texture);

GpuMesh UploadMesh(GraphicsDevice& device, const MeshAsset& mesh);

// Creates a material's constants and descriptor set, made for set setIndex of pipeline.
// A default-constructed MaterialAsset is glTF's default material (white, opaque,
// single-sided), for submeshes that have none.
GpuMaterial CreateMaterial(GraphicsDevice& device, const Pipeline& pipeline, uint32_t setIndex, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler);

}
