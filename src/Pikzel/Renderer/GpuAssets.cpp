#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Sampler.h"

#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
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
   uint32_t features;
   std::array<float, 3> coatColor;
   float coatWeight;
   std::array<float, 3> fuzzColor;
   float fuzzWeight;
   float coatRoughness;
   float coatIor;
   float coatDarkening;
   float coatNormalScale;
   float fuzzRoughness;
   float specularRoughnessAnisotropy;
   std::array<float, 2> tangentRotation;
   float thinFilmWeight;
   float thinFilmThickness;
   float thinFilmThicknessMin;
   float thinFilmIor;
   std::array<float, 3> transmissionColor;
   float transmissionWeight;
   float transmissionDepth;
   float transmissionThickness;
   float gridCellSize;
   float gridSubdivisions;
   std::array<float, 3> gridLineColor;
   float gridLineWidth;
   std::array<float, 3> gridFloorColor;
   float gridSecondaryLineWidth;
   std::array<float, 3> gridWallColor;
   float gridSecondaryStrength;
   float gridCheckerStrength;
   float gridBlendSharpness;
   uint32_t gridSpace;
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
static_assert(offsetof(MaterialConstants, features) == 76);
static_assert(offsetof(MaterialConstants, coatColor) == 80);
static_assert(offsetof(MaterialConstants, coatWeight) == 92);
static_assert(offsetof(MaterialConstants, fuzzColor) == 96);
static_assert(offsetof(MaterialConstants, fuzzWeight) == 108);
static_assert(offsetof(MaterialConstants, coatRoughness) == 112);
static_assert(offsetof(MaterialConstants, coatIor) == 116);
static_assert(offsetof(MaterialConstants, coatDarkening) == 120);
static_assert(offsetof(MaterialConstants, coatNormalScale) == 124);
static_assert(offsetof(MaterialConstants, fuzzRoughness) == 128);
static_assert(offsetof(MaterialConstants, specularRoughnessAnisotropy) == 132);
// A float2 must not straddle a 16-byte row: at 136 it ends its row exactly.
static_assert(offsetof(MaterialConstants, tangentRotation) == 136);
static_assert(offsetof(MaterialConstants, thinFilmWeight) == 144);
static_assert(offsetof(MaterialConstants, thinFilmThickness) == 148);
static_assert(offsetof(MaterialConstants, thinFilmThicknessMin) == 152);
static_assert(offsetof(MaterialConstants, thinFilmIor) == 156);
static_assert(offsetof(MaterialConstants, transmissionColor) == 160);
static_assert(offsetof(MaterialConstants, transmissionWeight) == 172);
static_assert(offsetof(MaterialConstants, transmissionDepth) == 176);
static_assert(offsetof(MaterialConstants, transmissionThickness) == 180);
static_assert(offsetof(MaterialConstants, gridCellSize) == 184);
static_assert(offsetof(MaterialConstants, gridSubdivisions) == 188);
static_assert(offsetof(MaterialConstants, gridLineColor) == 192);
static_assert(offsetof(MaterialConstants, gridLineWidth) == 204);
static_assert(offsetof(MaterialConstants, gridFloorColor) == 208);
static_assert(offsetof(MaterialConstants, gridSecondaryLineWidth) == 220);
static_assert(offsetof(MaterialConstants, gridWallColor) == 224);
static_assert(offsetof(MaterialConstants, gridSecondaryStrength) == 236);
static_assert(offsetof(MaterialConstants, gridCheckerStrength) == 240);
static_assert(offsetof(MaterialConstants, gridBlendSharpness) == 244);
static_assert(offsetof(MaterialConstants, gridSpace) == 248);
// Padded to whole 16-byte rows, as constant buffers are.
static_assert(sizeof(MaterialConstants) == 256);

}


uint32_t
GetMaterialFeatures(const MaterialAsset& material) {
   uint32_t features = 0;
   if (material.coatWeight > 0.0f) {
      features |= MaterialFeatureCoat;
   }
   if (material.fuzzWeight > 0.0f) {
      features |= MaterialFeatureFuzz;
   }
   if (material.specularRoughnessAnisotropy > 0.0f) {
      features |= MaterialFeatureAnisotropy;
      if (material.specularAnisotropyTexture) {
         features |= MaterialFeatureAnisotropyTexture;
      }
   }
   if (material.thinFilmWeight > 0.0f) {
      features |= MaterialFeatureThinFilm;
   }
   // A wholly metallic surface transmits nothing. A metalness texture can lower the metalness
   // below its factor (glTF's factor defaults to 1 and is usually left there when the texture
   // holds the metalness), so only a factor of 1 with no texture rules transmission out.
   const bool isWhollyMetallic = material.baseMetalness >= 1.0f && !material.metalnessRoughnessTexture;
   if (material.grid.isEnabled) {
      features |= MaterialFeatureGrid;
   }
   if (material.transmissionWeight > 0.0f && !isWhollyMetallic) {
      features |= MaterialFeatureTransmission;
   }
   if (material.emissionColorTexture) {
      features |= MaterialFeatureEmissionTexture;
   }
   if (material.specularWeightTexture) {
      features |= MaterialFeatureSpecularWeightTexture;
   }
   if (material.specularColorTexture) {
      features |= MaterialFeatureSpecularColorTexture;
   }
   if (material.occlusionTexture) {
      const bool isPacked = material.occlusionTexture == material.metalnessRoughnessTexture;
      features |= isPacked ? MaterialFeaturePackedOcclusion : MaterialFeatureOcclusionTexture;
   }
   return features;
}


std::array<std::optional<AssetId>, s_MaterialTextureCount>
GetMaterialTextureIds(const MaterialAsset& material) {
   const uint32_t features = GetMaterialFeatures(material);
   const auto ifUsed = [features](const uint32_t feature, const std::optional<AssetId>& texture) -> std::optional<AssetId> {
      return (features & feature) != 0 ? texture : std::nullopt;
   };
   return {
      material.baseColorTexture,
      material.metalnessRoughnessTexture,
      material.occlusionTexture,
      material.emissionColorTexture,
      material.normalTexture,
      material.specularWeightTexture,
      material.specularColorTexture,
      ifUsed(MaterialFeatureCoat, material.coatWeightTexture),
      ifUsed(MaterialFeatureCoat, material.coatRoughnessTexture),
      ifUsed(MaterialFeatureCoat, material.coatNormalTexture),
      ifUsed(MaterialFeatureFuzz, material.fuzzColorTexture),
      ifUsed(MaterialFeatureFuzz, material.fuzzRoughnessTexture),
      ifUsed(MaterialFeatureAnisotropy, material.specularAnisotropyTexture),
      ifUsed(MaterialFeatureThinFilm, material.thinFilmWeightTexture),
      ifUsed(MaterialFeatureThinFilm, material.thinFilmThicknessTexture),
      ifUsed(MaterialFeatureTransmission, material.transmissionWeightTexture),
      ifUsed(MaterialFeatureTransmission, material.isThinWalled ? std::nullopt : material.transmissionThicknessTexture),
   };
}


DescriptorSetLayout
GetMaterialSetLayout() {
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
         {.type = DescriptorType::Texture, .baseRegister = 7},
         {.type = DescriptorType::Texture, .baseRegister = 8},
         {.type = DescriptorType::Texture, .baseRegister = 9},
         {.type = DescriptorType::Texture, .baseRegister = 10},
         {.type = DescriptorType::Texture, .baseRegister = 11},
         {.type = DescriptorType::Texture, .baseRegister = 12},
         {.type = DescriptorType::Texture, .baseRegister = 13},
         {.type = DescriptorType::Texture, .baseRegister = 14},
         {.type = DescriptorType::Texture, .baseRegister = 15},
         {.type = DescriptorType::Texture, .baseRegister = 16},
         {.type = DescriptorType::Sampler, .baseRegister = 0},
      },
   };
}


Texture
UploadTexture(GraphicsDevice& device, const TextureAsset& texture) {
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


GpuMesh
UploadMesh(GraphicsDevice& device, const MeshAsset& mesh) {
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
         .lods = submesh.lods,
         .shadowLods = submesh.shadowLods,
      });
   }
   return result;
}


namespace {

MaterialConstants
MakeMaterialConstants(const MaterialAsset& material) {
   // Only cut-out materials discard fragments. For the others a cutoff of 0 never does,
   // whatever the texture's alpha.
   //
   // Emission's luminance and color are combined here: the shader only needs their product,
   // in nits, which the emission color texture then tints.
   const auto& color = material.emissionColor;
   const float luminance = material.emissionLuminance;
   const bool hasThickness = !material.isThinWalled && material.transmissionThickness > 0.0f;
   // The shader measures line widths as fractions of their cells, which is what the pristine
   // grid works in (see GridPattern.slang). One subdivision would draw the finer lines over the
   // main ones, so it turns them off instead.
   const MaterialGrid& grid = material.grid;
   const float secondaryCellSize = grid.cellSize / static_cast<float>(std::max(grid.subdivisions, 1u));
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
      .features = GetMaterialFeatures(material),
      .coatColor = material.coatColor,
      .coatWeight = material.coatWeight,
      .fuzzColor = material.fuzzColor,
      .fuzzWeight = material.fuzzWeight,
      .coatRoughness = material.coatRoughness,
      .coatIor = material.coatIor,
      .coatDarkening = material.coatDarkening,
      // As for normalScale.
      .coatNormalScale = material.coatNormalTexture ? material.coatNormalScale : 0.0f,
      .fuzzRoughness = material.fuzzRoughness,
      .specularRoughnessAnisotropy = material.specularRoughnessAnisotropy,
      .tangentRotation = {std::cos(material.tangentRotation), std::sin(material.tangentRotation)},
      .thinFilmWeight = material.thinFilmWeight,
      .thinFilmThickness = material.thinFilmThickness,
      // Without a thickness texture, the white placeholder picks thinFilmThickness itself.
      .thinFilmThicknessMin = material.thinFilmThicknessMin,
      .thinFilmIor = material.thinFilmIor,
      .transmissionColor = material.transmissionColor,
      .transmissionWeight = material.transmissionWeight,
      // A thin-walled surface has no thickness: light crosses it without travelling inside, so
      // there is no distance to absorb over, and the color is a plain tint, as a depth of 0
      // makes it (see EvaluateTransmissionAbsorption). So is a solid's without a thickness yet.
      .transmissionDepth = hasThickness ? material.transmissionDepth : 0.0f,
      .transmissionThickness = hasThickness ? material.transmissionThickness : 0.0f,
      .gridCellSize = grid.cellSize,
      .gridSubdivisions = static_cast<float>(grid.subdivisions),
      .gridLineColor = grid.lineColor,
      .gridLineWidth = grid.lineWidth / grid.cellSize,
      .gridFloorColor = grid.floorColor,
      .gridSecondaryLineWidth = grid.secondaryLineWidth / secondaryCellSize,
      .gridWallColor = grid.wallColor,
      .gridSecondaryStrength = grid.subdivisions > 1 ? grid.secondaryStrength : 0.0f,
      .gridCheckerStrength = grid.checkerStrength,
      .gridBlendSharpness = grid.blendSharpness,
      .gridSpace = static_cast<uint32_t>(grid.space),
      .padding = 0.0f,
   };
}


Buffer
CreateMaterialConstants(GraphicsDevice& device, const MaterialAsset& material) {
   const MaterialConstants constants = MakeMaterialConstants(material);
   return Buffer(device, BufferUsage::Constant, std::as_bytes(std::span(&constants, 1)));
}


// Everything about a GPU material that follows from the material asset, other than its constant
// buffer: the flags that choose its pipeline, the textures it uses, and its descriptor set.
void
BindMaterial(GpuMaterial& gpuMaterial, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler) {
   gpuMaterial.isBlended = material.alphaMode == AlphaMode::Blend;
   gpuMaterial.isTransmissive = (GetMaterialFeatures(material) & MaterialFeatureTransmission) != 0;
   gpuMaterial.isAlphaTested = material.alphaMode == AlphaMode::Mask;
   gpuMaterial.isDoubleSided = material.isDoubleSided;
   gpuMaterial.isPlain = !gpuMaterial.isAlphaTested && (GetMaterialFeatures(material) & s_MaterialLayerFeatures) == 0;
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
   set.SetTexture(MaterialBindingCoatWeight, textures.coatWeight);
   set.SetTexture(MaterialBindingCoatRoughness, textures.coatRoughness);
   set.SetTexture(MaterialBindingCoatNormal, textures.coatNormal);
   set.SetTexture(MaterialBindingFuzzColor, textures.fuzzColor);
   set.SetTexture(MaterialBindingFuzzRoughness, textures.fuzzRoughness);
   set.SetTexture(MaterialBindingSpecularAnisotropy, textures.specularAnisotropy);
   set.SetTexture(MaterialBindingThinFilmWeight, textures.thinFilmWeight);
   set.SetTexture(MaterialBindingThinFilmThickness, textures.thinFilmThickness);
   set.SetTexture(MaterialBindingTransmissionWeight, textures.transmissionWeight);
   set.SetTexture(MaterialBindingTransmissionThickness, textures.transmissionThickness);
   set.SetSampler(MaterialBindingSampler, sampler);
}

}


GpuMaterial
CreateMaterial(GraphicsDevice& device, const Pipeline& pipeline, const uint32_t setIndex, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler) {
   GpuMaterial gpuMaterial{
      .constants = CreateMaterialConstants(device, material),
      .descriptorSet = DescriptorSet(device, pipeline, setIndex),
   };
   BindMaterial(gpuMaterial, material, textures, sampler);
   return gpuMaterial;
}


// The constants are in device-local memory, which the CPU cannot write, so a new buffer is made
// for them. Buffers, unlike descriptor sets, are freed when destroyed.
void
UpdateMaterial(GraphicsDevice& device, GpuMaterial& gpuMaterial, const MaterialAsset& material, const MaterialTextures& textures, const Sampler& sampler) {
   gpuMaterial.constants = CreateMaterialConstants(device, material);
   BindMaterial(gpuMaterial, material, textures, sampler);
}

}
