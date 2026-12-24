#include "Pikzel/Renderer/EnvironmentMaps.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/Atmosphere.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DescriptorPool.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/GpuProfiler.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Shader.h"

#include <cstddef>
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

// An atmosphere's sky has no sharp detail once the sun's disc is left out, so its maps are a
// quarter the size, which makes remaking them about thirty times cheaper: a fraction of a
// millisecond on a fast GPU, rather than the panorama's quarter of a second. The specular cube
// still has six levels, from 64x64 down to 2x2. The environment cube cannot be smaller than the
// 32x32 level that irradiance and rough reflections are summed over (see Ibl.slang).
constexpr uint32_t s_AtmosphereEnvironmentSize = 128;
constexpr uint32_t s_AtmosphereSpecularSize = 64;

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
   std::array<float, 3> sunDirection = {};
   float padding = 0.0f;
};

static_assert(offsetof(IblConstants, roughness) == 12);
static_assert(offsetof(IblConstants, groundLuminance) == 16);
static_assert(offsetof(IblConstants, sampleCount) == 28);
static_assert(offsetof(IblConstants, sunDirection) == 32);
static_assert(sizeof(IblConstants) == 48);

// What a pass reads, and what it writes. The registers match Ibl.slang.
enum class Input : uint8_t {
   None,
   Texture, // Texture2D, t0: a panorama, or the atmosphere's sky-view table
   Cube,    // TextureCube, t1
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


Pipeline
CreatePassPipeline(GraphicsDevice& device, const char* entryPoint, const Input input, const Output output) {
   const Shader shader(device, "Ibl", entryPoint);
   DescriptorSetLayout set = {.registerSpace = 1};
   set.ranges.push_back({.type = DescriptorType::StorageTexture, .baseRegister = output == Output::Cube ? 0u : 1u});
   if (input != Input::None) {
      set.ranges.push_back({.type = DescriptorType::Texture, .baseRegister = input == Input::Texture ? 0u : 1u});
      set.ranges.push_back({.type = DescriptorType::Sampler, .baseRegister = 0});
   }
   return Pipeline(device, ComputePipelineSettings{.computeShader = &shader, .descriptorSets = {set}, .pushConstantsSize = sizeof(IblConstants)});
}


uint32_t
GroupCount(const uint32_t size) {
   return (size + s_GroupSize - 1) / s_GroupSize;
}


Texture
CreateCube(GraphicsDevice& device, const uint32_t size, const uint32_t mipCount) {
   return Texture(device, {.width = size, .height = size, .format = s_Format, .usage = TextureUsage::ShaderResource | TextureUsage::Storage, .mipCount = mipCount, .isCube = true});
}


// A pass's descriptor set, writing one level of output, from pool if there is one, or else the
// device's pool.
DescriptorSet
MakePassSet(GraphicsDevice& device, const Pipeline& pipeline, const DescriptorPool* pool, const Texture& output, const uint32_t outputMip, const Sampler& sampler) {
   DescriptorSet set = pool ? DescriptorSet(device, pipeline, 0, *pool) : DescriptorSet(device, pipeline, 0);
   set.SetStorageTexture(PassBindingOutput, output, outputMip);
   if (pipeline.GetDescriptorSetLayouts()[0].ranges.size() > PassBindingSampler) {
      set.SetSampler(PassBindingSampler, sampler);
   }
   return set;
}

}


// The passes that make the three cubes from the environment's source, with the descriptor sets
// they bind. The sets are written up front, since they must not change while the GPU may be
// reading them. A panorama's or gradient's passes are made, run once and thrown away; an
// atmosphere's are kept, and run again whenever its sky changes.
struct EnvironmentMapPasses {
   // toCubeEntryPoint writes the environment cube's level 0, from toCubeInput (a panorama or
   // the sky-view table; null for the gradient, which has none).
   EnvironmentMapPasses(GraphicsDevice& device, const char* toCubeEntryPoint, const Texture* toCubeInput, const Texture& environmentCube, const Texture& specularCube, const Texture& irradianceCube, const DescriptorPool* pool)
   // Repeating, so that a panorama's left and right edges, which meet, filter into each
   // other. Cube maps are filtered across face edges whatever the address mode.
   : sampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::Repeat})
   , toCube(CreatePassPipeline(device, toCubeEntryPoint, toCubeInput ? Input::Texture : Input::None, Output::Cube))
   , downsample(CreatePassPipeline(device, "DownsampleCube", Input::Cube, Output::Cube))
   , prefilter(CreatePassPipeline(device, "PrefilterSpecular", Input::Cube, Output::Cube))
   , irradiance(CreatePassPipeline(device, "ConvolveIrradiance", Input::Cube, Output::Cube))
   , toCubeSet(MakePassSet(device, toCube, pool, environmentCube, 0, sampler))
   , irradianceSet(MakePassSet(device, irradiance, pool, irradianceCube, 0, sampler)) {
      if (toCubeInput) {
         toCubeSet.SetTexture(PassBindingInput, *toCubeInput);
      }

      // Level N is made from level N - 1 alone, through a view of just that level.
      for (uint32_t mip = 1; mip < environmentCube.GetMipCount(); ++mip) {
         downsampleSets.push_back(MakePassSet(device, downsample, pool, environmentCube, mip, sampler));
         downsampleSets.back().SetTextureMipLevel(PassBindingInput, environmentCube, mip - 1);
      }

      // Prefiltering and irradiance read the whole environment chain.
      for (uint32_t mip = 0; mip < specularCube.GetMipCount(); ++mip) {
         prefilterSets.push_back(MakePassSet(device, prefilter, pool, specularCube, mip, sampler));
         prefilterSets.back().SetTexture(PassBindingInput, environmentCube);
      }
      irradianceSet.SetTexture(PassBindingInput, environmentCube);
   }

   // How many descriptor sets the passes need, for sizing a pool of their own.
   static uint32_t CountSets(const uint32_t environmentMipCount, const uint32_t specularMipCount) {
      return 1 + (environmentMipCount - 1) + specularMipCount + 1;
   }

   // Records the passes, the cubes starting in the state before. toCubeConstants are the
   // first pass's push constants.
   void Record(CommandList& commands, const TextureState before, const IblConstants& toCubeConstants, const Texture& environmentCube, const Texture& specularCube, const Texture& irradianceCube) const {
      using enum TextureState;
      const auto dispatchCube = [&](const uint32_t size) {
         commands.Dispatch(GroupCount(size), GroupCount(size), 6);
      };

      // 1. The environment's level 0, from its source.
      commands.TransitionTexture(environmentCube, before, Storage);
      commands.BindPipeline(toCube);
      commands.BindDescriptorSet(0, toCubeSet);
      commands.PushConstants(toCubeConstants);
      dispatchCube(environmentCube.GetWidth());

      // 2. Its mip chain. Each level is written, then turned into a shader resource for the
      // next level to read. The barrier also makes the next pass wait for this one.
      commands.BindPipeline(downsample);
      for (uint32_t mip = 1; mip < environmentCube.GetMipCount(); ++mip) {
         commands.TransitionTexture(environmentCube, Storage, ShaderResource, mip - 1, 1);
         commands.BindDescriptorSet(0, downsampleSets[mip - 1]);
         dispatchCube(GetMipDimension(environmentCube.GetWidth(), mip));
      }
      commands.TransitionTexture(environmentCube, Storage, ShaderResource, environmentCube.GetMipCount() - 1, 1);

      // 3. The specular cube, one roughness per level.
      const uint32_t specularMipCount = specularCube.GetMipCount();
      commands.TransitionTexture(specularCube, before, Storage);
      commands.BindPipeline(prefilter);
      for (uint32_t mip = 0; mip < specularMipCount; ++mip) {
         const float roughness = static_cast<float>(mip) / static_cast<float>(specularMipCount - 1);
         commands.BindDescriptorSet(0, prefilterSets[mip]);
         commands.PushConstants(IblConstants{.roughness = roughness, .sampleCount = s_SpecularSampleCount});
         dispatchCube(GetMipDimension(specularCube.GetWidth(), mip));
      }
      commands.TransitionTexture(specularCube, Storage, ShaderResource);

      // 4. Irradiance.
      commands.TransitionTexture(irradianceCube, before, Storage);
      commands.BindPipeline(irradiance);
      commands.BindDescriptorSet(0, irradianceSet);
      commands.PushConstants(IblConstants{});
      dispatchCube(irradianceCube.GetWidth());
      commands.TransitionTexture(irradianceCube, Storage, ShaderResource);
   }

   Sampler sampler;
   Pipeline toCube;
   Pipeline downsample;
   Pipeline prefilter;
   Pipeline irradiance;
   DescriptorSet toCubeSet;
   DescriptorSet irradianceSet;
   std::vector<DescriptorSet> downsampleSets;
   std::vector<DescriptorSet> prefilterSets;
};


namespace {

// Records the BRDF lookup table's pass, from the Undefined state.
void
RecordBrdf(CommandList& commands, const Pipeline& pipeline, const DescriptorSet& set, const Texture& table) {
   commands.TransitionTexture(table, TextureState::Undefined, TextureState::Storage);
   commands.BindPipeline(pipeline);
   commands.BindDescriptorSet(0, set);
   commands.PushConstants(IblConstants{});
   commands.Dispatch(GroupCount(s_BrdfLookupTableSize), GroupCount(s_BrdfLookupTableSize));
   commands.TransitionTexture(table, TextureState::Storage, TextureState::ShaderResource);
}


// Makes a panorama's or gradient's maps at once: makes the passes, runs them and waits.
//
// The passes' descriptor sets come from a pool of their own, destroyed with them once the GPU
// has finished, so the dozen or so sets the passes need at once never take room in the device's
// fixed-size pool (see DescriptorPool). Each pass's set holds at most one output, one input and
// one sampler, so a pool with that many of each per set always has room.
void
MakeOnce(GraphicsDevice& device, const char* toCubeEntryPoint, const Texture* toCubeInput, const IblConstants& toCubeConstants, const Texture& environmentCube, const Texture& specularCube, const Texture& irradianceCube, const Texture& brdfLookupTable) {
   const uint32_t setCount = EnvironmentMapPasses::CountSets(environmentCube.GetMipCount(), specularCube.GetMipCount()) + 1;
   const DescriptorPool pool(device, {.setCount = setCount, .textureCount = setCount, .samplerCount = setCount, .storageTextureCount = setCount});
   const EnvironmentMapPasses passes(device, toCubeEntryPoint, toCubeInput, environmentCube, specularCube, irradianceCube, &pool);
   const Pipeline brdf = CreatePassPipeline(device, "IntegrateBrdf", Input::None, Output::Texture);
   const DescriptorSet brdfSet = MakePassSet(device, brdf, &pool, brdfLookupTable, 0, passes.sampler);
   device.RunCommands([&](CommandList& commands) {
      passes.Record(commands, TextureState::Undefined, toCubeConstants, environmentCube, specularCube, irradianceCube);
      RecordBrdf(commands, brdf, brdfSet, brdfLookupTable);
   },
                      &pool);
}

}


EnvironmentMaps::EnvironmentMaps(GraphicsDevice& device, const uint32_t environmentSize, const uint32_t specularSize)
: m_EnvironmentCube(CreateCube(device, environmentSize, GetFullMipCount(environmentSize, environmentSize)))
, m_SpecularCube(CreateCube(device, specularSize, s_SpecularMipCount))
, m_IrradianceCube(CreateCube(device, s_IrradianceSize, 1))
, m_BrdfLookupTable(device, {.width = s_BrdfLookupTableSize, .height = s_BrdfLookupTableSize, .format = s_Format, .usage = TextureUsage::ShaderResource | TextureUsage::Storage}) {}


// The panorama is only needed while the environment cube is made from it. 32-bit floats keep
// the full range of the file. Linear filtering of them is supported by every desktop GPU,
// though not guaranteed on mobile ones.
EnvironmentMaps::EnvironmentMaps(GraphicsDevice& device, const HdrImageData& image)
: EnvironmentMaps(device, s_EnvironmentSize, s_SpecularSize) {
   const Texture equirectangular(device, TextureSettings{.width = image.width, .height = image.height, .format = Format::RGBA32Float}, std::as_bytes(std::span(image.texels)));
   MakeOnce(device, "EquirectangularToCube", &equirectangular, {}, m_EnvironmentCube, m_SpecularCube, m_IrradianceCube, m_BrdfLookupTable);
}


EnvironmentMaps::EnvironmentMaps(GraphicsDevice& device, const std::array<float, 3>& skyColor, const std::array<float, 3>& groundColor)
: EnvironmentMaps(device, s_EnvironmentSize, s_SpecularSize) {
   MakeOnce(device, "HemisphereToCube", nullptr, {.skyLuminance = skyColor, .groundLuminance = groundColor}, m_EnvironmentCube, m_SpecularCube, m_IrradianceCube, m_BrdfLookupTable);
}


// The passes are kept, with their descriptor sets in the device's pool, for Update to record.
// The cubes are moved to the ShaderResource state, where Update expects them, and the BRDF
// table, which never changes, is made now.
EnvironmentMaps::EnvironmentMaps(GraphicsDevice& device, const Atmosphere& atmosphere)
: EnvironmentMaps(device, s_AtmosphereEnvironmentSize, s_AtmosphereSpecularSize) {
   m_Passes = std::make_unique<EnvironmentMapPasses>(device, "AtmosphereToCube", &atmosphere.GetSkyViewLut(), m_EnvironmentCube, m_SpecularCube, m_IrradianceCube, nullptr);
   const Pipeline brdf = CreatePassPipeline(device, "IntegrateBrdf", Input::None, Output::Texture);
   const DescriptorSet brdfSet = MakePassSet(device, brdf, nullptr, m_BrdfLookupTable, 0, m_Passes->sampler);
   device.RunCommands([&](CommandList& commands) {
      for (const Texture* cube : {&m_EnvironmentCube, &m_SpecularCube, &m_IrradianceCube}) {
         commands.TransitionTexture(*cube, TextureState::Undefined, TextureState::ShaderResource);
      }
      RecordBrdf(commands, brdf, brdfSet, m_BrdfLookupTable);
   });
}


EnvironmentMaps::~EnvironmentMaps() = default;
EnvironmentMaps::EnvironmentMaps(EnvironmentMaps&& other) noexcept = default;
EnvironmentMaps& EnvironmentMaps::operator=(EnvironmentMaps&& other) noexcept = default;


void
EnvironmentMaps::Update(CommandList& commandList, const std::array<float, 3>& sunDirection) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "Atmosphere environment");
   PKZL_CORE_ASSERT(m_Passes, "Only an atmosphere's environment maps can be updated");
   m_Passes->Record(commandList, TextureState::ShaderResource, IblConstants{.sunDirection = sunDirection}, m_EnvironmentCube, m_SpecularCube, m_IrradianceCube);
}


const Texture&
EnvironmentMaps::GetEnvironmentCube() const {
   return m_EnvironmentCube;
}


const Texture&
EnvironmentMaps::GetSpecularCube() const {
   return m_SpecularCube;
}


const Texture&
EnvironmentMaps::GetIrradianceCube() const {
   return m_IrradianceCube;
}


const Texture&
EnvironmentMaps::GetBrdfLookupTable() const {
   return m_BrdfLookupTable;
}

}
