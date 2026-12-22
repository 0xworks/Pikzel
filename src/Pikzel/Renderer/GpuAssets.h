#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Texture.h"

#include <rtm/types.h>

#include <array>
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
//    ranges of them, each naming its material by asset id. A skinned mesh also gets a
//    GpuSkin, which the renderer's skinning pass reads.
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
   // Alpha blended by opacity (AlphaMode::Blend): drawn without writing depth.
   bool isBlended = false;
   // Refracts the scene behind it (MaterialFeatureTransmission), which it reads from the copy of
   // the opaque scene, so it is drawn after the copy, with the blended surfaces. Unless it is also
   // blended, it is drawn as an opaque surface there, writing depth.
   bool isTransmissive = false;
   bool isAlphaTested = false;
   bool isDoubleSided = false;
   // Not a cut-out, and without optional layers or a grid (see PlainFragmentMain in Model.slang).
   bool isPlain = false;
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
   // See MeshSubmesh.
   std::vector<MeshLod> lods;
   std::vector<MeshLod> shadowLods;
};

// What the skinning pass needs of a skinned mesh (see MeshSkin).
//
// The joint data stays on the CPU: each instance's joint matrices are made there, from its
// skeleton's pose (SkeletonPose), and written to the frame's joint buffer. Only the per-vertex data, which
// never changes, lives on the GPU.
struct GpuSkin {
   AssetId skeleton;
   // Each vertex's joints and weights (SkinVertex), parallel to the mesh's vertex buffer.
   Buffer vertexBuffer;
   uint32_t vertexCount = 0;
   // The skeleton joint for each of the mesh's joint indices, and its inverse bind matrix.
   std::vector<uint16_t> joints;
   std::vector<rtm::matrix3x4f> inverseBindMatrices;
   // For each of the mesh's joints, the box around the vertices it moves, in the joint's own
   // space (each vertex taken there by the joint's inverse bind matrix), or nothing if it
   // moves none. Wherever the joints go, the skinned mesh lies within these boxes moved with
   // them, which gives the mesh's bounds without looking at its vertices.
   std::vector<std::optional<BoundingBox>> jointBounds;
};

struct GpuMesh {
   // A skinned mesh's vertex buffer is also a structured buffer of MeshVertex, which the
   // skinning pass reads.
   Buffer vertexBuffer;
   Buffer indexBuffer;
   std::vector<GpuSubmesh> submeshes;
   std::optional<GpuSkin> skin;
};

// The textures a material's descriptor set binds, one per slot of MaterialBinding. Slots
// a material has no texture for are given a white texture, which leaves the matching
// factor unchanged, except the normal slots, which are given a flat normal.
struct MaterialTextures {
   const Texture& baseColor;
   const Texture& metalnessRoughness;
   const Texture& occlusion;
   const Texture& emissionColor;
   const Texture& normal;
   const Texture& specularWeight;
   const Texture& specularColor;
   const Texture& coatWeight;
   const Texture& coatRoughness;
   const Texture& coatNormal;
   const Texture& fuzzColor;
   const Texture& fuzzRoughness;
   const Texture& specularAnisotropy;
   const Texture& thinFilmWeight;
   const Texture& thinFilmThickness;
   const Texture& transmissionWeight;
   const Texture& transmissionThickness;
};

// Positions of the material descriptor set's ranges (see GetMaterialSetLayout), which is how
// DescriptorSet refers to them.
enum MaterialBinding : uint32_t {
   MaterialBindingConstants,
   MaterialBindingBaseColor,
   MaterialBindingMetalnessRoughness,
   MaterialBindingOcclusion,
   MaterialBindingEmissionColor,
   MaterialBindingNormal,
   MaterialBindingSpecularWeight,
   MaterialBindingSpecularColor,
   MaterialBindingCoatWeight,
   MaterialBindingCoatRoughness,
   MaterialBindingCoatNormal,
   MaterialBindingFuzzColor,
   MaterialBindingFuzzRoughness,
   MaterialBindingSpecularAnisotropy,
   MaterialBindingThinFilmWeight,
   MaterialBindingThinFilmThickness,
   MaterialBindingTransmissionWeight,
   MaterialBindingTransmissionThickness,
   MaterialBindingSampler,
};

// The number of texture slots in the material descriptor set.
inline constexpr size_t s_MaterialTextureCount = MaterialBindingSampler - MaterialBindingBaseColor;

// The optional parts of OpenPBR a material uses, as bits of the shader's
// MaterialConstants::features. The shader skips each part's code, and the renderer skips
// loading its textures, when its bit is clear. Must match MATERIAL_FEATURE_* in Pbr.slang and
// Model.slang.
enum MaterialFeature : uint32_t {
   MaterialFeatureCoat = 1,
   MaterialFeatureFuzz = 2,
   MaterialFeatureAnisotropy = 4,
   MaterialFeatureThinFilm = 8,
   // The material has an anisotropy texture. Only set with MaterialFeatureAnisotropy.
   MaterialFeatureAnisotropyTexture = 16,
   MaterialFeatureTransmission = 32,
   // The procedural grid pattern (MaterialGrid), drawn over the base color. Not part of OpenPBR:
   // only Model.slang reads it.
   MaterialFeatureGrid = 64,
   // Which of the textures few materials have are there to be read. A material without one is given
   // a white placeholder, which changes nothing but costs a lookup in every pixel, so the shader
   // skips it. The textures nearly every material has are always read.
   MaterialFeatureEmissionTexture = 128,
   MaterialFeatureSpecularWeightTexture = 256,
   MaterialFeatureSpecularColorTexture = 512,
   // At most one of these two. glTF keeps occlusion in the red channel of its texture, and roughness
   // and metalness in green and blue, so that one texture can hold all three. When it does, the
   // lookup for roughness and metalness has already read the occlusion.
   MaterialFeatureOcclusionTexture = 1024,
   MaterialFeaturePackedOcclusion = 2048,
};

// The features that are more than another texture to read: a material with any is not plain (see
// GpuMaterial::isPlain).
inline constexpr uint32_t s_MaterialLayerFeatures = MaterialFeatureCoat | MaterialFeatureFuzz | MaterialFeatureAnisotropy | MaterialFeatureThinFilm | MaterialFeatureTransmission | MaterialFeatureGrid;

// Which features a material uses: the textures it has, as above, and each layer whose weight (for anisotropy, its strength) is
// above 0. Transmission also needs a dielectric: a fully metallic material has none. A layer of weight 0 has no effect, so leaving its bit clear changes only the cost.
uint32_t GetMaterialFeatures(const MaterialAsset& material);

// The textures a material uses, in the order of MaterialBinding's texture slots, empty where
// it has none. The textures of a layer the material does not use (see GetMaterialFeatures)
// are left out, so that they are neither loaded nor bound.
std::array<std::optional<AssetId>, s_MaterialTextureCount> GetMaterialTextureIds(const MaterialAsset& material);

// The material descriptor set: constants b0, textures t0-t16 and sampler s0, in space2, in
// the order of MaterialBinding. The main and shadow pipelines both use this layout, so one
// descriptor set per material serves both.
DescriptorSetLayout GetMaterialSetLayout();

Texture UploadTexture(GraphicsDevice& device, const TextureAsset& texture);

GpuMesh UploadMesh(GraphicsDevice& device, const MeshAsset& mesh);

// Creates a material's constants and descriptor set, made for set setIndex of pipeline.
GpuMaterial CreateMaterial(GraphicsDevice& device, const Pipeline& pipeline, uint32_t setIndex, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler);

// Gives an existing material new values and textures, keeping its descriptor set, which is
// rewritten. For previewing a material as it is edited, where a new material for every step of
// a dragged slider would allocate and release a set each time for nothing. The GPU must not be
// using the material: wait for it first.
void UpdateMaterial(GraphicsDevice& device, GpuMaterial& gpuMaterial, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler);

}
