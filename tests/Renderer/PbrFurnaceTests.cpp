#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DescriptorPool.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/EnvironmentMaps.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Renderer/Texture.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <memory>
#include <span>
#include <vector>

namespace pk = Pikzel;

// The white furnace test: runs the shading functions of Pbr.slang on the GPU, through the test
// shader PbrFurnace.slang, which explains the method. It needs a GPU, and is skipped without
// one, so that the other tests still run on machines (such as build servers) that have none.

namespace {

// Must match PbrFurnace.slang.
constexpr uint32_t s_CaseCount = 54;
constexpr uint32_t s_ViewCount = 3;
constexpr uint32_t s_AbsorptionCaseCount = 4;
constexpr uint32_t s_OutputRowCount = 3;

// The materials PbrFurnace.slang makes, in its order, and how close to 1 each must reflect.
struct FurnaceMaterial {
   const char* name;
   // How far a white material's albedo may be from 1, and how far the environment lighting may
   // be from the integral. Layers whose albedo the shading approximates get more room.
   float tolerance;
   bool isWhite = true;
   // How far above 1 the albedo may go. A Monte Carlo estimate is allowed its noise (about
   // 0.1%) above 1; an approximation known to gain energy is allowed what it gains.
   float maxAlbedo = 1.005f;
};

constexpr std::array<FurnaceMaterial, s_CaseCount / s_ViewCount> s_Materials = {{
   {"dielectric", 0.02f},
   {"rough diffuse dielectric", 0.02f},
   {"metal", 0.02f},
   {"rough metal", 0.02f},
   {"coat over dielectric", 0.02f},
   {"half coat over metal", 0.02f},
   {"fuzz over dielectric", 0.02f},
   {"fuzz and coat over metal", 0.02f},
   // An anisotropic lobe's albedo is taken from the isotropic table at its average roughness,
   // which overshoots seen at grazing angles along the tangent (see "Anisotropy" in Pbr.slang).
   {"anisotropic metal", 0.04f, true, 1.03f},
   // A thin film's albedo is approximated from its reflectance towards the eye (see
   // GetDielectricSpecularAlbedo).
   {"thin film over dielectric", 0.05f},
   {"thin film over metal", 0.05f},
   // Transmissive: what each reflects plus what it lets through must make 1.
   {"glass", 0.02f},
   {"smooth water", 0.02f},
   {"rough diamond", 0.02f},
   {"half transmissive dielectric", 0.02f},
   {"coat over glass", 0.02f},
   {"fuzz and half coat over glass", 0.02f},
   {"colored coat and fuzz over dielectric", 0.05f, false},
}};

constexpr std::array<float, s_ViewCount> s_ViewCosines = {0.95f, 0.6f, 0.25f};

struct FurnaceResult {
   // The integral of f cos over the hemisphere: the material's albedo towards the eye.
   std::array<float, 3> albedo;
   // What environment lighting gives for a white environment, which should be the same.
   std::array<float, 3> environment;
};

struct FurnaceOutput {
   std::vector<FurnaceResult> results;
   std::array<std::array<float, 3>, s_AbsorptionCaseCount> absorption;
};

std::unique_ptr<pk::GraphicsDevice> TryCreateDevice() {
   try {
      return std::make_unique<pk::GraphicsDevice>();
   } catch (const std::exception&) {
      return nullptr;
   }
}


FurnaceOutput RunFurnace(pk::GraphicsDevice& device) {
   // A white sky and ground: radiance 1 from every direction.
   const pk::EnvironmentMaps environment(device, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f});

   const pk::Shader shader(device, "PbrFurnace", "IntegrateFurnace");
   pk::DescriptorSetLayout layout = {.registerSpace = 0};
   layout.ranges = {
      {.type = pk::DescriptorType::Texture, .baseRegister = 0},
      {.type = pk::DescriptorType::Texture, .baseRegister = 1},
      {.type = pk::DescriptorType::Texture, .baseRegister = 2},
      {.type = pk::DescriptorType::Sampler, .baseRegister = 0},
      {.type = pk::DescriptorType::StorageTexture, .baseRegister = 0},
   };
   const pk::Pipeline pipeline(device, pk::ComputePipelineSettings{.computeShader = &shader, .descriptorSets = {layout}});

   const pk::Texture output(device, {.width = s_CaseCount, .height = s_OutputRowCount, .format = pk::Format::RGBA32Float, .usage = pk::TextureUsage::Storage});
   const pk::Sampler sampler(device, {.filter = pk::Filter::Linear, .addressMode = pk::AddressMode::ClampToEdge});

   const pk::DescriptorPool pool(device, {.setCount = 1, .textureCount = 3, .samplerCount = 1, .storageTextureCount = 1});
   pk::DescriptorSet set(device, pipeline, 0, pool);
   set.SetTexture(0, environment.GetIrradianceCube());
   set.SetTexture(1, environment.GetSpecularCube());
   set.SetTexture(2, environment.GetBrdfLookupTable());
   set.SetSampler(3, sampler);
   set.SetStorageTexture(4, output, 0);

   constexpr uint32_t texelSize = 4 * sizeof(float);
   const uint32_t alignment = device.GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (s_CaseCount * texelSize + alignment - 1) / alignment * alignment;
   const pk::Buffer readback(device, pk::BufferSettings{.size = rowPitch * s_OutputRowCount, .isHostReadable = true});

   device.RunCommands(
      [&](pk::CommandList& commands) {
         using enum pk::TextureState;
         commands.TransitionTexture(output, Undefined, Storage);
         commands.BindPipeline(pipeline);
         commands.BindDescriptorSet(0, set);
         commands.Dispatch(s_CaseCount);
         commands.TransitionTexture(output, Storage, CopySource);
         commands.CopyTextureToBuffer(output, {.width = s_CaseCount, .height = s_OutputRowCount}, readback, rowPitch);
      },
      &pool
   );

   std::vector<std::byte> bytes(rowPitch * s_OutputRowCount);
   readback.Read(bytes);
   FurnaceOutput furnace;
   std::vector<FurnaceResult>& results = furnace.results;
   results.resize(s_CaseCount);
   for (uint32_t i = 0; i < s_CaseCount; ++i) {
      std::array<float, 4> albedo;
      std::array<float, 4> shaded;
      std::memcpy(albedo.data(), bytes.data() + i * texelSize, texelSize);
      std::memcpy(shaded.data(), bytes.data() + rowPitch + i * texelSize, texelSize);
      results[i] = {{albedo[0], albedo[1], albedo[2]}, {shaded[0], shaded[1], shaded[2]}};
   }
   for (uint32_t i = 0; i < s_AbsorptionCaseCount; ++i) {
      std::array<float, 4> absorption;
      std::memcpy(absorption.data(), bytes.data() + 2 * rowPitch + i * texelSize, texelSize);
      furnace.absorption[i] = {absorption[0], absorption[1], absorption[2]};
   }
   return furnace;
}

}


TEST_CASE("OpenPBR materials pass the white furnace test", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU: the furnace test runs the shaders on the GPU.");
   }
   const FurnaceOutput output = RunFurnace(*device);
   const std::vector<FurnaceResult>& results = output.results;

   for (uint32_t i = 0; i < s_CaseCount; ++i) {
      const FurnaceMaterial& material = s_Materials[i / s_ViewCount];
      const FurnaceResult& result = results[i];
      INFO(std::format("{}, N.V = {}: albedo ({:.4f}, {:.4f}, {:.4f}), environment ({:.4f}, {:.4f}, {:.4f})", material.name, s_ViewCosines[i % s_ViewCount], result.albedo[0], result.albedo[1], result.albedo[2], result.environment[0], result.environment[1], result.environment[2]));
      for (int channel = 0; channel < 3; ++channel) {
         // Energy is conserved: nothing reflects more light than arrives.
         CHECK(result.albedo[channel] <= material.maxAlbedo);
         CHECK(result.environment[channel] <= material.maxAlbedo);
         // A material that absorbs nothing reflects everything.
         if (material.isWhite) {
            CHECK(std::abs(result.albedo[channel] - 1.0f) <= material.tolerance);
         }
         // Environment lighting agrees with the lobes it approximates.
         CHECK(std::abs(result.environment[channel] - result.albedo[channel]) <= material.tolerance);
      }
   }
}


TEST_CASE("Transmission absorbs by the Beer-Lambert law", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU: the test runs the shaders on the GPU.");
   }
   const FurnaceOutput output = RunFurnace(*device);

   // The cases PbrFurnace.slang evaluates for a color of (0.25, 0.5, 0.8) at a depth of 0.1: at
   // distance 0 nothing is absorbed; at the depth the light has the color; at twice the depth,
   // the color squared; and with no depth the color is a tint, whatever the distance.
   constexpr std::array<float, 3> color = {0.25f, 0.5f, 0.8f};
   const std::array<std::array<float, 3>, s_AbsorptionCaseCount> expected = {{
      {1.0f, 1.0f, 1.0f},
      color,
      {color[0] * color[0], color[1] * color[1], color[2] * color[2]},
      color,
   }};
   for (uint32_t i = 0; i < s_AbsorptionCaseCount; ++i) {
      for (int channel = 0; channel < 3; ++channel) {
         INFO(std::format("case {}, channel {}", i, channel));
         CHECK(std::abs(output.absorption[i][channel] - expected[i][channel]) <= 1e-4f);
      }
   }
}
