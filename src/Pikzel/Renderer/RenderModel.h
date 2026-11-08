#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Texture.h"

#include <cstdint>
#include <vector>

// Renderer internal: the GPU side of imported models, as SceneRenderer keeps them.
//
// SceneRenderer::AddModel turns a ModelData into these pieces:
//
//  - a RenderModel per model: one vertex buffer and one index buffer holding all of the
//    model's geometry, so geometry is bound once per model rather than once per submesh,
//    and the model's textures, with full mip chains, sRGB or linear as the importer decided;
//  - a GpuMaterial per material (plus glTF's default material): a small constant buffer
//    and a descriptor set, created once;
//  - a GpuMesh per mesh, which is what a MeshHandle refers to: the mesh's submeshes as
//    ranges of its model's buffers, each with the index of its GpuMaterial.
//
// Materials and meshes are kept in tables of their own, shared by all models, rather than
// inside each RenderModel, so that a draw refers to its material by one index.
namespace Pikzel {

class GraphicsDevice;
class Sampler;

// A model's buffers and textures.
struct RenderModel {
   Buffer vertexBuffer;
   Buffer indexBuffer;
   std::vector<Texture> textures;
};

// A material's GPU resources, and the pipeline state it needs.
struct GpuMaterial {
   Buffer constants;
   DescriptorSet descriptorSet;
   bool isBlended = false;
   bool isAlphaTested = false;
   bool isDoubleSided = false;
};

// One submesh: a range of its model's buffers, drawn with one material.
struct GpuSubmesh {
   uint32_t firstIndex = 0;
   uint32_t indexCount = 0;
   uint32_t baseVertex = 0;
   // Index into SceneRenderer's material table.
   uint32_t material = 0;
   // In the mesh's local space.
   BoundingBox bounds;
};

// What a MeshHandle refers to.
struct GpuMesh {
   // Index into SceneRenderer's model table: whose buffers the submeshes are ranges of.
   uint32_t model = 0;
   std::vector<GpuSubmesh> submeshes;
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

// Uploads a model's geometry and images.
RenderModel UploadModel(GraphicsDevice& device, const ModelData& model);

// Creates the GPU side of every material of model, plus glTF's default material (white,
// opaque, single-sided) at the end, for submeshes that have none. The descriptor sets are
// made for set setIndex of pipeline. Textures missing from a material are replaced by
// whiteTexture.
std::vector<GpuMaterial> CreateMaterials(GraphicsDevice& device, const Pipeline& pipeline, uint32_t setIndex, const ModelData& model, const std::vector<Texture>& textures, const Texture& whiteTexture, const Sampler& sampler);

}
