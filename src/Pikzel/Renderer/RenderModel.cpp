#include "Pikzel/Renderer/RenderModel.h"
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


RenderModel UploadModel(GraphicsDevice& device, const ModelData& model) {
   // A buffer cannot be empty, so a model without geometry gets a placeholder (which
   // nothing draws from).
   const MeshVertex placeholderVertex = {};
   const uint32_t placeholderIndex = 0;
   const auto vertexData = model.vertices.empty() ? std::as_bytes(std::span(&placeholderVertex, 1)) : std::as_bytes(std::span(model.vertices));
   const auto indexData = model.indices.empty() ? std::as_bytes(std::span(&placeholderIndex, 1)) : std::as_bytes(std::span(model.indices));

   std::vector<Texture> textures;
   textures.reserve(model.images.size());
   for (const ImageData& image : model.images) {
      const auto format = image.colorSpace == ColorSpace::Srgb ? Format::RGBA8Srgb : Format::RGBA8Unorm;
      textures.emplace_back(device, TextureSettings{.width = image.width, .height = image.height, .format = format, .mipCount = image.mipCount}, image.texels);
   }

   return RenderModel{
      .vertexBuffer = Buffer(device, BufferUsage::Vertex, vertexData),
      .indexBuffer = Buffer(device, BufferUsage::Index, indexData),
      .textures = std::move(textures),
   };
}


std::vector<GpuMaterial> CreateMaterials(GraphicsDevice& device, const Pipeline& pipeline, const uint32_t setIndex, const ModelData& model, const std::vector<Texture>& textures, const Texture& whiteTexture, const Sampler& sampler) {
   std::vector<MaterialData> materials = model.materials;
   materials.emplace_back().name = "default";

   std::vector<GpuMaterial> gpuMaterials;
   gpuMaterials.reserve(materials.size());
   for (const MaterialData& material : materials) {
      // Only cut-out materials discard fragments. For the others a cutoff of 0 never does,
      // whatever the texture's alpha.
      const MaterialConstants constants = {
         .baseColorFactor = material.baseColorFactor,
         .emissiveFactor = material.emissiveFactor,
         .metallicFactor = material.metallicFactor,
         .roughnessFactor = material.roughnessFactor,
         .occlusionStrength = material.occlusionImage ? material.occlusionStrength : 0.0f,
         .alphaCutoff = material.alphaMode == AlphaMode::Mask ? material.alphaCutoff : 0.0f,
         // Without a normal map, a scale of 0 makes the white placeholder decode to the
         // unperturbed surface normal (see Model.slang).
         .normalScale = material.normalImage ? material.normalScale : 0.0f,
      };

      GpuMaterial& gpuMaterial = gpuMaterials.emplace_back(GpuMaterial{
         .constants = Buffer(device, BufferUsage::Constant, std::as_bytes(std::span(&constants, 1))),
         .descriptorSet = DescriptorSet(device, pipeline, setIndex),
         .isBlended = material.alphaMode == AlphaMode::Blend,
         .isAlphaTested = material.alphaMode == AlphaMode::Mask,
         .isDoubleSided = material.isDoubleSided,
      });
      // A missing texture is replaced by white, which leaves its factor unchanged. White is
      // 1.0 whether the texture is read as sRGB or linear, so one placeholder serves both.
      const auto textureOrWhite = [&](const std::optional<uint32_t> image) -> const Texture& {
         return image ? textures[*image] : whiteTexture;
      };
      DescriptorSet& set = gpuMaterial.descriptorSet;
      set.SetConstantBuffer(MaterialBindingConstants, gpuMaterial.constants);
      set.SetTexture(MaterialBindingBaseColor, textureOrWhite(material.baseColorImage));
      set.SetTexture(MaterialBindingMetallicRoughness, textureOrWhite(material.metallicRoughnessImage));
      set.SetTexture(MaterialBindingOcclusion, textureOrWhite(material.occlusionImage));
      set.SetTexture(MaterialBindingEmissive, textureOrWhite(material.emissiveImage));
      set.SetTexture(MaterialBindingNormal, textureOrWhite(material.normalImage));
      set.SetSampler(MaterialBindingSampler, sampler);
   }
   return gpuMaterials;
}

}
