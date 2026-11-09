#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Sampler.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>

namespace Pikzel {

namespace {

// Mirrors MaterialConstants in Model.slang.
struct MaterialConstants {
   std::array<float, 4> baseColorFactor;
   std::array<float, 3> emissiveFactor;
   float metallicFactor;
   float roughnessFactor;
   float occlusionStrength;
   float alphaCutoff;
   float normalScale;
};

static_assert(offsetof(MaterialConstants, baseColorFactor) == 0);
static_assert(offsetof(MaterialConstants, emissiveFactor) == 16);
static_assert(offsetof(MaterialConstants, metallicFactor) == 28);
static_assert(offsetof(MaterialConstants, roughnessFactor) == 32);
static_assert(offsetof(MaterialConstants, occlusionStrength) == 36);
static_assert(offsetof(MaterialConstants, alphaCutoff) == 40);
static_assert(offsetof(MaterialConstants, normalScale) == 44);
static_assert(sizeof(MaterialConstants) == 48);

}


DescriptorSetLayout GetMaterialSetLayout() {
   return {
      .registerSpace = 2,
      .ranges = {
         {.type = DescriptorType::ConstantBuffer, .baseRegister = 0},
         {.type = DescriptorType::Texture, .baseRegister = 0},
         {.type = DescriptorType::Texture, .baseRegister = 1},
         {.type = DescriptorType::Texture, .baseRegister = 2},
         {.type = DescriptorType::Texture, .baseRegister = 3},
         {.type = DescriptorType::Texture, .baseRegister = 4},
         {.type = DescriptorType::Sampler, .baseRegister = 0},
      },
   };
}


Texture UploadTexture(GraphicsDevice& device, const TextureAsset& texture) {
   const auto format = texture.colorSpace == ColorSpace::Srgb ? Format::RGBA8Srgb : Format::RGBA8Unorm;
   return Texture(device, TextureSettings{.width = texture.width, .height = texture.height, .format = format, .mipCount = texture.mipCount}, texture.texels);
}


GpuMesh UploadMesh(GraphicsDevice& device, const MeshAsset& mesh) {
   // A buffer cannot be empty, so a mesh without geometry gets a placeholder (which nothing
   // draws from).
   const MeshVertex placeholderVertex = {};
   const uint32_t placeholderIndex = 0;
   const auto vertexData = mesh.vertices.empty() ? std::as_bytes(std::span(&placeholderVertex, 1)) : std::as_bytes(std::span(mesh.vertices));
   const auto indexData = mesh.indices.empty() ? std::as_bytes(std::span(&placeholderIndex, 1)) : std::as_bytes(std::span(mesh.indices));

   GpuMesh result{
      .vertexBuffer = Buffer(device, BufferUsage::Vertex, vertexData),
      .indexBuffer = Buffer(device, BufferUsage::Index, indexData),
   };
   result.submeshes.reserve(mesh.submeshes.size());
   for (const MeshSubmesh& submesh : mesh.submeshes) {
      result.submeshes.push_back({
         .firstIndex = submesh.firstIndex,
         .indexCount = submesh.indexCount,
         .baseVertex = submesh.baseVertex,
         .material = submesh.material,
         .bounds = submesh.bounds,
      });
   }
   return result;
}


GpuMaterial CreateMaterial(GraphicsDevice& device, const Pipeline& pipeline, const uint32_t setIndex, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler) {
   // Only cut-out materials discard fragments. For the others a cutoff of 0 never does,
   // whatever the texture's alpha.
   const MaterialConstants constants = {
      .baseColorFactor = material.baseColorFactor,
      .emissiveFactor = material.emissiveFactor,
      .metallicFactor = material.metallicFactor,
      .roughnessFactor = material.roughnessFactor,
      .occlusionStrength = material.occlusionTexture ? material.occlusionStrength : 0.0f,
      .alphaCutoff = material.alphaMode == AlphaMode::Mask ? material.alphaCutoff : 0.0f,
      // Without a normal map, a scale of 0 makes the white placeholder decode to the
      // unperturbed surface normal (see Model.slang).
      .normalScale = material.normalTexture ? material.normalScale : 0.0f,
   };

   GpuMaterial gpuMaterial{
      .constants = Buffer(device, BufferUsage::Constant, std::as_bytes(std::span(&constants, 1))),
      .descriptorSet = DescriptorSet(device, pipeline, setIndex),
      .isBlended = material.alphaMode == AlphaMode::Blend,
      .isAlphaTested = material.alphaMode == AlphaMode::Mask,
      .isDoubleSided = material.isDoubleSided,
   };
   for (const std::optional<AssetId>& texture : {material.baseColorTexture, material.metallicRoughnessTexture, material.occlusionTexture, material.emissiveTexture, material.normalTexture}) {
      if (texture) {
         gpuMaterial.textures.push_back(*texture);
      }
   }

   DescriptorSet& set = gpuMaterial.descriptorSet;
   set.SetConstantBuffer(MaterialBindingConstants, gpuMaterial.constants);
   set.SetTexture(MaterialBindingBaseColor, textures.baseColor);
   set.SetTexture(MaterialBindingMetallicRoughness, textures.metallicRoughness);
   set.SetTexture(MaterialBindingOcclusion, textures.occlusion);
   set.SetTexture(MaterialBindingEmissive, textures.emissive);
   set.SetTexture(MaterialBindingNormal, textures.normal);
   set.SetSampler(MaterialBindingSampler, sampler);
   return gpuMaterial;
}

}
