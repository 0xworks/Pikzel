#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Sampler.h"

#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>

namespace Pikzel {

namespace {

// Mirrors MaterialConstants in Model.slang. Each float3 shares its 16-byte row with the float
// after it (see Packing rules in ShaderTypes.h).
struct MaterialConstants {
   std::array<float, 3> baseColor;
   float baseWeight;
   std::array<float, 3> specularColor;
   float baseMetalness;
   std::array<float, 3> emission;
   float baseDiffuseRoughness;
   float specularWeight;
   float specularRoughness;
   float specularIor;
   float geometryOpacity;
   float occlusionStrength;
   float alphaCutoff;
   float normalScale;
   // Fills the last row, so that the size is a whole number of rows, as constant buffers are.
   float padding;
};

static_assert(offsetof(MaterialConstants, baseColor) == 0);
static_assert(offsetof(MaterialConstants, baseWeight) == 12);
static_assert(offsetof(MaterialConstants, specularColor) == 16);
static_assert(offsetof(MaterialConstants, baseMetalness) == 28);
static_assert(offsetof(MaterialConstants, emission) == 32);
static_assert(offsetof(MaterialConstants, baseDiffuseRoughness) == 44);
static_assert(offsetof(MaterialConstants, specularWeight) == 48);
static_assert(offsetof(MaterialConstants, specularRoughness) == 52);
static_assert(offsetof(MaterialConstants, specularIor) == 56);
static_assert(offsetof(MaterialConstants, geometryOpacity) == 60);
static_assert(offsetof(MaterialConstants, occlusionStrength) == 64);
static_assert(offsetof(MaterialConstants, alphaCutoff) == 68);
static_assert(offsetof(MaterialConstants, normalScale) == 72);
static_assert(sizeof(MaterialConstants) == 80);

}


std::array<std::optional<AssetId>, 7> GetMaterialTextureIds(const MaterialAsset& material) {
   return {material.baseColorTexture, material.metalnessRoughnessTexture, material.occlusionTexture, material.emissionColorTexture, material.normalTexture, material.specularWeightTexture, material.specularColorTexture};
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
         {.type = DescriptorType::Texture, .baseRegister = 5},
         {.type = DescriptorType::Texture, .baseRegister = 6},
         {.type = DescriptorType::Sampler, .baseRegister = 0},
      },
   };
}


Texture UploadTexture(GraphicsDevice& device, const TextureAsset& texture) {
   const bool isSrgb = texture.colorSpace == ColorSpace::Srgb;
   Format format = Format::Unknown;
   switch (texture.format) {
      case ImageFormat::RGBA8:
         format = isSrgb ? Format::RGBA8Srgb : Format::RGBA8Unorm;
         break;
      case ImageFormat::BC1:
         format = isSrgb ? Format::BC1Srgb : Format::BC1Unorm;
         break;
      case ImageFormat::BC3:
         format = isSrgb ? Format::BC3Srgb : Format::BC3Unorm;
         break;
      case ImageFormat::BC7:
         format = isSrgb ? Format::BC7Srgb : Format::BC7Unorm;
         break;
      // One- and two-channel formats have no sRGB variant: they hold data, not colors.
      case ImageFormat::BC4:
         format = Format::BC4Unorm;
         break;
      case ImageFormat::BC5:
         format = Format::BC5Unorm;
         break;
   }
   return Texture(device, TextureSettings{.width = texture.width, .height = texture.height, .format = format, .mipCount = texture.mipCount}, texture.texels);
}


GpuMesh UploadMesh(GraphicsDevice& device, const MeshAsset& mesh) {
   // A buffer cannot be empty, so a mesh without geometry gets a placeholder (which nothing
   // draws from).
   const MeshVertex placeholderVertex = {};
   const uint32_t placeholderIndex = 0;
   const auto vertexData = mesh.vertices.empty() ? std::as_bytes(std::span(&placeholderVertex, 1)) : std::as_bytes(std::span(mesh.vertices));
   const auto indexData = mesh.indices.empty() ? std::as_bytes(std::span(&placeholderIndex, 1)) : std::as_bytes(std::span(mesh.indices));

   // The skinning pass reads a skinned mesh's vertices as a structured buffer.
   const bool isSkinned = mesh.skin.has_value() && !mesh.vertices.empty();
   const BufferUsage vertexUsage = isSkinned ? BufferUsage::Vertex | BufferUsage::ShaderResource : BufferUsage::Vertex;
   GpuMesh result{
      .vertexBuffer = Buffer(device, vertexUsage, vertexData, isSkinned ? sizeof(MeshVertex) : 0),
      .indexBuffer = Buffer(device, BufferUsage::Index, indexData),
   };
   if (isSkinned) {
      const MeshSkin& skin = *mesh.skin;
      GpuSkin& gpuSkin = result.skin.emplace(GpuSkin{
         .skeleton = skin.skeleton,
         .vertexBuffer = Buffer(device, BufferUsage::ShaderResource, std::as_bytes(std::span(skin.vertices)), sizeof(SkinVertex)),
         .vertexCount = static_cast<uint32_t>(skin.vertices.size()),
         .joints = skin.joints,
         .inverseBindMatrices = skin.inverseBindMatrices,
      });

      gpuSkin.jointBounds.resize(skin.joints.size());
      for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
         const rtm::vector4f position = rtm::vector_load3(mesh.vertices[i].position.data());
         const SkinVertex& skinVertex = skin.vertices[i];
         for (std::size_t j = 0; j < skinVertex.joints.size(); ++j) {
            if (skinVertex.weights[j] <= 0.0f) {
               continue;
            }
            const uint16_t joint = skinVertex.joints[j];
            const rtm::vector4f jointPosition = rtm::matrix_mul_point3(position, skin.inverseBindMatrices[joint]);
            std::optional<BoundingBox>& bounds = gpuSkin.jointBounds[joint];
            if (bounds) {
               bounds->min = rtm::vector_min(bounds->min, jointPosition);
               bounds->max = rtm::vector_max(bounds->max, jointPosition);
            } else {
               bounds = BoundingBox{jointPosition, jointPosition};
            }
         }
      }
   }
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


namespace {

MaterialConstants MakeMaterialConstants(const MaterialAsset& material) {
   // Only cut-out materials discard fragments. For the others a cutoff of 0 never does,
   // whatever the texture's alpha.
   //
   // Emission's luminance and color are combined here: the shader only needs their product,
   // in nits, which the emission color texture then tints.
   const auto& color = material.emissionColor;
   const float luminance = material.emissionLuminance;
   return {
      .baseColor = material.baseColor,
      .baseWeight = material.baseWeight,
      .specularColor = material.specularColor,
      .baseMetalness = material.baseMetalness,
      .emission = {color[0] * luminance, color[1] * luminance, color[2] * luminance},
      .baseDiffuseRoughness = material.baseDiffuseRoughness,
      .specularWeight = material.specularWeight,
      .specularRoughness = material.specularRoughness,
      .specularIor = material.specularIor,
      .geometryOpacity = material.geometryOpacity,
      .occlusionStrength = material.occlusionTexture ? material.occlusionStrength : 0.0f,
      .alphaCutoff = material.alphaMode == AlphaMode::Mask ? material.alphaCutoff : 0.0f,
      // Without a normal map, a scale of 0 makes the flat placeholder decode to exactly the
      // unperturbed surface normal (see Model.slang).
      .normalScale = material.normalTexture ? material.normalScale : 0.0f,
      .padding = 0.0f,
   };
}


Buffer CreateMaterialConstants(GraphicsDevice& device, const MaterialAsset& material) {
   const MaterialConstants constants = MakeMaterialConstants(material);
   return Buffer(device, BufferUsage::Constant, std::as_bytes(std::span(&constants, 1)));
}


// Everything about a GPU material that follows from the material asset, other than its constant
// buffer: the flags that choose its pipeline, the textures it uses, and its descriptor set.
void BindMaterial(GpuMaterial& gpuMaterial, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler) {
   gpuMaterial.isBlended = material.alphaMode == AlphaMode::Blend;
   gpuMaterial.isAlphaTested = material.alphaMode == AlphaMode::Mask;
   gpuMaterial.isDoubleSided = material.isDoubleSided;
   gpuMaterial.textures.clear();
   for (const std::optional<AssetId>& texture : GetMaterialTextureIds(material)) {
      if (texture) {
         gpuMaterial.textures.push_back(*texture);
      }
   }

   DescriptorSet& set = gpuMaterial.descriptorSet;
   set.SetConstantBuffer(MaterialBindingConstants, gpuMaterial.constants);
   set.SetTexture(MaterialBindingBaseColor, textures.baseColor);
   set.SetTexture(MaterialBindingMetalnessRoughness, textures.metalnessRoughness);
   set.SetTexture(MaterialBindingOcclusion, textures.occlusion);
   set.SetTexture(MaterialBindingEmissionColor, textures.emissionColor);
   set.SetTexture(MaterialBindingNormal, textures.normal);
   set.SetTexture(MaterialBindingSpecularWeight, textures.specularWeight);
   set.SetTexture(MaterialBindingSpecularColor, textures.specularColor);
   set.SetSampler(MaterialBindingSampler, sampler);
}

}


GpuMaterial CreateMaterial(GraphicsDevice& device, const Pipeline& pipeline, const uint32_t setIndex, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler) {
   GpuMaterial gpuMaterial{
      .constants = CreateMaterialConstants(device, material),
      .descriptorSet = DescriptorSet(device, pipeline, setIndex),
   };
   BindMaterial(gpuMaterial, material, textures, sampler);
   return gpuMaterial;
}


// The constants are in device-local memory, which the CPU cannot write, so a new buffer is made
// for them. Buffers, unlike descriptor sets, are freed when destroyed.
void UpdateMaterial(GraphicsDevice& device, GpuMaterial& gpuMaterial, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler) {
   gpuMaterial.constants = CreateMaterialConstants(device, material);
   BindMaterial(gpuMaterial, material, textures, sampler);
}

}
