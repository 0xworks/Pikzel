#include "Pikzel/Renderer/EnvironmentMaps.h"

#include "Pikzel/Asset/Image.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DescriptorPool.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Shader.h"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace Pikzel {


namespace {

// Texture sizes. The environment cube is what reflections in smooth surfaces and the
// skybox show, so it is the largest. Rough reflections are blurry and need fewer texels,
// so the specular cube's mip levels shrink as roughness grows; six levels go from a mirror
// (256x256 per face) to fully rough (8x8). Irradiance varies so slowly with direction that
// 32x32 is plenty.
constexpr uint32_t s_EnvironmentSize = 512;
constexpr uint32_t s_SpecularSize = 256;
constexpr uint32_t s_SpecularMipCount = 6;
constexpr uint32_t s_IrradianceSize = 32;
constexpr uint32_t s_BrdfLookupTableSize = 128;

// Samples per texel for the narrow specular lobes. Filtered importance sampling (see
// SampleMipLevel in Ibl.slang) keeps this modest count free of visible noise. Wide lobes and
// irradiance are summed over a whole small environment level instead (see "Summing a whole
// environment level" in Ibl.slang).
constexpr uint32_t s_SpecularSampleCount = 512;

// 16-bit floats cover the range of light in an environment (up to 65504) with about three
// significant digits, at half the memory and bandwidth of 32-bit floats.
constexpr Format s_Format = Format::RGBA16Float;

// Ibl.slang declares a group size of 8x8 threads.
constexpr uint32_t s_GroupSize = 8;

// Mirrors IblConstants in Ibl.slang: the push constants of every IBL pipeline.
struct IblConstants {
   std::array<float, 3> skyLuminance = {};
   float roughness = 0.0f;
   std::array<float, 3> groundLuminance = {};
   uint32_t sampleCount = 0;
};

static_assert(offsetof(IblConstants, roughness) == 12);
static_assert(offsetof(IblConstants, groundLuminance) == 16);
static_assert(offsetof(IblConstants, sampleCount) == 28);
static_assert(sizeof(IblConstants) == 32);

// What a pass reads, and what it writes. The registers match Ibl.slang.
enum class Input : uint8_t {
   None,
   Equirectangular, // Texture2D, t0
   Cube,            // TextureCube, t1
};

enum class Output : uint8_t {
   Cube,    // RWTexture2DArray, u0
   Texture, // RWTexture2D, u1
};

// Positions of the ranges in each pass's descriptor set.
enum PassBinding : uint32_t {
   PassBindingOutput,
   PassBindingInput,
   PassBindingSampler,
};


Pipeline CreatePassPipeline(GraphicsDevice& device, const char* entryPoint, const Input input, const Output output) {
   const Shader shader(device, "Ibl", entryPoint);
   DescriptorSetLayout set = {.registerSpace = 1};
   set.ranges.push_back({.type = DescriptorType::StorageTexture, .baseRegister = output == Output::Cube ? 0u : 1u});
   if (input != Input::None) {
      set.ranges.push_back({.type = DescriptorType::Texture, .baseRegister = input == Input::Equirectangular ? 0u : 1u});
      set.ranges.push_back({.type = DescriptorType::Sampler, .baseRegister = 0});
   }
   return Pipeline(device, ComputePipelineSettings{.computeShader = &shader, .descriptorSets = {set}, .pushConstantsSize = sizeof(IblConstants)});
}


uint32_t GroupCount(const uint32_t size) {
   return (size + s_GroupSize - 1) / s_GroupSize;
}


Texture CreateCube(GraphicsDevice& device, const uint32_t size, const uint32_t mipCount) {
   return Texture(device, {.width = size, .height = size, .format = s_Format, .usage = TextureUsage::ShaderResource | TextureUsage::Storage, .mipCount = mipCount, .isCube = true});
}

}


EnvironmentMaps::EnvironmentMaps(GraphicsDevice& device, const HdrImageData& image)
: EnvironmentMaps(device, &image, {}, {}) {}


EnvironmentMaps::EnvironmentMaps(GraphicsDevice& device, const std::array<float, 3>& skyLuminance, const std::array<float, 3>& groundLuminance)
: EnvironmentMaps(device, nullptr, skyLuminance, groundLuminance) {}


EnvironmentMaps::EnvironmentMaps(GraphicsDevice& device, const HdrImageData* image, const std::array<float, 3>& skyLuminance, const std::array<float, 3>& groundLuminance)
: m_EnvironmentCube(CreateCube(device, s_EnvironmentSize, GetFullMipCount(s_EnvironmentSize, s_EnvironmentSize)))
, m_SpecularCube(CreateCube(device, s_SpecularSize, s_SpecularMipCount))
, m_IrradianceCube(CreateCube(device, s_IrradianceSize, 1))
, m_BrdfLookupTable(device, {.width = s_BrdfLookupTableSize, .height = s_BrdfLookupTableSize, .format = s_Format, .usage = TextureUsage::ShaderResource | TextureUsage::Storage}) {
   // The panorama is only needed while the environment cube is made from it. 32-bit floats
   // keep the full range of the file. Linear filtering of them is supported by every
   // desktop GPU, though not guaranteed on mobile ones.
   std::optional<Texture> equirectangular;
   if (image) {
      equirectangular.emplace(device, TextureSettings{.width = image->width, .height = image->height, .format = Format::RGBA32Float}, std::as_bytes(std::span(image->texels)));
   }
   // Repeating, so that the panorama's left and right edges, which meet, filter into each
   // other. Cube maps are filtered across face edges whatever the address mode.
   const Sampler sampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::Repeat});

   const Pipeline toCube = image ? CreatePassPipeline(device, "EquirectangularToCube", Input::Equirectangular, Output::Cube) : CreatePassPipeline(device, "HemisphereToCube", Input::None, Output::Cube);
   const Pipeline downsample = CreatePassPipeline(device, "DownsampleCube", Input::Cube, Output::Cube);
   const Pipeline prefilter = CreatePassPipeline(device, "PrefilterSpecular", Input::Cube, Output::Cube);
   const Pipeline irradiance = CreatePassPipeline(device, "ConvolveIrradiance", Input::Cube, Output::Cube);
   const Pipeline brdf = CreatePassPipeline(device, "IntegrateBrdf", Input::None, Output::Texture);

   // Descriptor sets are written before recording starts and must stay alive until the GPU
   // has finished, so one is made for every pass up front.
   //
   // They come from a pool of their own, destroyed with them once the GPU has finished. Made
   // from the device's pool they could never be given back, and since the sky's maps are
   // made again whenever its colors are edited (every frame while a color is dragged), the
   // device's pool would soon run out. Each pass's set holds at most one output, one input
   // and one sampler, so a pool with that many of each per set always has room.
   const uint32_t setCount = 1 + (m_EnvironmentCube.GetMipCount() - 1) + s_SpecularMipCount + 1 + 1;
   const DescriptorPool pool(device, {.setCount = setCount, .textureCount = setCount, .samplerCount = setCount, .storageTextureCount = setCount});

   const auto makeSet = [&](const Pipeline& pipeline, const Texture& output, const uint32_t outputMip) {
      DescriptorSet set(device, pipeline, 0, pool);
      set.SetStorageTexture(PassBindingOutput, output, outputMip);
      if (pipeline.GetDescriptorSetLayouts()[0].ranges.size() > PassBindingSampler) {
         set.SetSampler(PassBindingSampler, sampler);
      }
      return set;
   };

   DescriptorSet toCubeSet = makeSet(toCube, m_EnvironmentCube, 0);
   if (equirectangular) {
      toCubeSet.SetTexture(PassBindingInput, *equirectangular);
   }

   // Level N is made from level N - 1 alone, through a view of just that level.
   std::vector<DescriptorSet> downsampleSets;
   for (uint32_t mip = 1; mip < m_EnvironmentCube.GetMipCount(); ++mip) {
      downsampleSets.push_back(makeSet(downsample, m_EnvironmentCube, mip));
      downsampleSets.back().SetTextureMipLevel(PassBindingInput, m_EnvironmentCube, mip - 1);
   }

   // Prefiltering and irradiance read the whole environment chain.
   std::vector<DescriptorSet> prefilterSets;
   for (uint32_t mip = 0; mip < s_SpecularMipCount; ++mip) {
      prefilterSets.push_back(makeSet(prefilter, m_SpecularCube, mip));
      prefilterSets.back().SetTexture(PassBindingInput, m_EnvironmentCube);
   }
   DescriptorSet irradianceSet = makeSet(irradiance, m_IrradianceCube, 0);
   irradianceSet.SetTexture(PassBindingInput, m_EnvironmentCube);
   const DescriptorSet brdfSet = makeSet(brdf, m_BrdfLookupTable, 0);

   device.RunCommands([&](CommandList& commands) {
      using enum TextureState;
      const auto dispatchCube = [&](const uint32_t size) {
         commands.Dispatch(GroupCount(size), GroupCount(size), 6);
      };

      // 1. The environment's level 0, from the panorama or the sky colours.
      commands.TransitionTexture(m_EnvironmentCube, Undefined, Storage);
      commands.BindPipeline(toCube);
      commands.BindDescriptorSet(0, toCubeSet);
      commands.PushConstants(IblConstants{.skyLuminance = skyLuminance, .groundLuminance = groundLuminance});
      dispatchCube(s_EnvironmentSize);

      // 2. Its mip chain. Each level is written, then turned into a shader resource for the
      // next level to read. The barrier also makes the next pass wait for this one.
      commands.BindPipeline(downsample);
      for (uint32_t mip = 1; mip < m_EnvironmentCube.GetMipCount(); ++mip) {
         commands.TransitionTexture(m_EnvironmentCube, Storage, ShaderResource, mip - 1, 1);
         commands.BindDescriptorSet(0, downsampleSets[mip - 1]);
         dispatchCube(GetMipDimension(s_EnvironmentSize, mip));
      }
      commands.TransitionTexture(m_EnvironmentCube, Storage, ShaderResource, m_EnvironmentCube.GetMipCount() - 1, 1);

      // 3. The specular cube, one roughness per level.
      commands.TransitionTexture(m_SpecularCube, Undefined, Storage);
      commands.BindPipeline(prefilter);
      for (uint32_t mip = 0; mip < s_SpecularMipCount; ++mip) {
         const float roughness = static_cast<float>(mip) / static_cast<float>(s_SpecularMipCount - 1);
         commands.BindDescriptorSet(0, prefilterSets[mip]);
         commands.PushConstants(IblConstants{.roughness = roughness, .sampleCount = s_SpecularSampleCount});
         dispatchCube(GetMipDimension(s_SpecularSize, mip));
      }
      commands.TransitionTexture(m_SpecularCube, Storage, ShaderResource);

      // 4. Irradiance.
      commands.TransitionTexture(m_IrradianceCube, Undefined, Storage);
      commands.BindPipeline(irradiance);
      commands.BindDescriptorSet(0, irradianceSet);
      commands.PushConstants(IblConstants{});
      dispatchCube(s_IrradianceSize);
      commands.TransitionTexture(m_IrradianceCube, Storage, ShaderResource);

      // 5. The BRDF lookup table.
      commands.TransitionTexture(m_BrdfLookupTable, Undefined, Storage);
      commands.BindPipeline(brdf);
      commands.BindDescriptorSet(0, brdfSet);
      commands.PushConstants(IblConstants{});
      commands.Dispatch(GroupCount(s_BrdfLookupTableSize), GroupCount(s_BrdfLookupTableSize));
      commands.TransitionTexture(m_BrdfLookupTable, Storage, ShaderResource);
   },
                      &pool);
}


const Texture& EnvironmentMaps::GetEnvironmentCube() const {
   return m_EnvironmentCube;
}


const Texture& EnvironmentMaps::GetSpecularCube() const {
   return m_SpecularCube;
}


const Texture& EnvironmentMaps::GetIrradianceCube() const {
   return m_IrradianceCube;
}


const Texture& EnvironmentMaps::GetBrdfLookupTable() const {
   return m_BrdfLookupTable;
}

}
