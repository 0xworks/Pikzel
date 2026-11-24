#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Renderer/Texture.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <vector>

namespace pk = Pikzel;

// Multisampled rendering and alpha to coverage, on the GPU: draws a flat triangle into a
// multisampled colour and depth target, resolves both as the pass ends (see
// RenderPassSettings), and reads the resolved colour back. Skipped without a GPU, or one that
// cannot multisample and resolve the targets 4 times.

namespace {

constexpr uint32_t s_Size = 16;
constexpr uint32_t s_SampleCount = 4;

// Mirrors Constants in Multisample.slang.
struct Constants {
   std::array<float, 4> color = {};
   uint32_t shape = 0;
};

std::unique_ptr<pk::GraphicsDevice>
TryCreateDevice() {
   try {
      return std::make_unique<pk::GraphicsDevice>();
   } catch (const std::exception&) {
      return nullptr;
   }
}


bool
CanMultisample(const pk::GraphicsDevice& device) {
   return device.GetDepthResolveOp() && device.IsSampleCountSupported(pk::Format::RGBA8Unorm, s_SampleCount) && device.IsSampleCountSupported(pk::Format::D32Float, s_SampleCount);
}


// The red channel of every pixel of the resolved image, row by row.
std::vector<uint8_t>
Draw(pk::GraphicsDevice& device, const uint32_t sampleCount, const bool isAlphaToCoverageEnabled, const Constants& constants) {
   const pk::Shader vertexShader(device, "Multisample", "VertexMain");
   const pk::Shader fragmentShader(device, "Multisample", "FragmentMain");
   const pk::Pipeline pipeline(
      device,
      pk::GraphicsPipelineSettings{
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .pushConstantsSize = sizeof(Constants),
         .cullMode = pk::CullMode::None,
         .colorFormat = pk::Format::RGBA8Unorm,
         .depthFormat = pk::Format::D32Float,
         .sampleCount = sampleCount,
         .isAlphaToCoverageEnabled = isAlphaToCoverageEnabled,
      }
   );

   const pk::Texture color(device, {.width = s_Size, .height = s_Size, .format = pk::Format::RGBA8Unorm, .usage = pk::TextureUsage::ColorAttachment});
   const pk::Texture depth(device, {.width = s_Size, .height = s_Size, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment});
   std::optional<pk::Texture> multisampledColor;
   std::optional<pk::Texture> multisampledDepth;
   if (sampleCount > 1) {
      multisampledColor.emplace(device, pk::TextureSettings{.width = s_Size, .height = s_Size, .format = pk::Format::RGBA8Unorm, .usage = pk::TextureUsage::ColorAttachment, .sampleCount = sampleCount});
      multisampledDepth.emplace(device, pk::TextureSettings{.width = s_Size, .height = s_Size, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment, .sampleCount = sampleCount});
   }

   const uint32_t alignment = device.GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (s_Size * 4 + alignment - 1) / alignment * alignment;
   const pk::Buffer readback(device, pk::BufferSettings{.size = rowPitch * s_Size, .isHostReadable = true});

   device.RunCommands([&](pk::CommandList& commands) {
      using enum pk::TextureState;
      commands.TransitionTexture(color, Undefined, ColorAttachment);
      commands.TransitionTexture(depth, Undefined, DepthAttachment);
      const pk::RenderTarget colorTarget = color.GetRenderTarget();
      const pk::RenderTarget depthTarget = depth.GetRenderTarget();
      pk::RenderPassSettings pass = {.colorTarget = &colorTarget, .clearColor = pk::Color{0.0f, 0.0f, 0.0f, 0.0f}, .depthTarget = &depthTarget, .clearDepth = 0.0f};
      std::optional<pk::RenderTarget> multisampledColorTarget;
      std::optional<pk::RenderTarget> multisampledDepthTarget;
      if (multisampledColor) {
         commands.TransitionTexture(*multisampledColor, Undefined, ColorAttachment);
         commands.TransitionTexture(*multisampledDepth, Undefined, DepthAttachment);
         multisampledColorTarget = multisampledColor->GetRenderTarget();
         multisampledDepthTarget = multisampledDepth->GetRenderTarget();
         pass.colorTarget = &*multisampledColorTarget;
         pass.colorResolveTarget = &colorTarget;
         pass.depthTarget = &*multisampledDepthTarget;
         pass.depthResolveTarget = &depthTarget;
         pass.depthResolveOp = *device.GetDepthResolveOp();
      }
      commands.BeginRendering(pass);
      commands.BindPipeline(pipeline);
      commands.PushConstants(constants);
      commands.Draw(3);
      commands.EndRendering();
      commands.TransitionTexture(color, ColorAttachment, CopySource);
      commands.CopyTextureToBuffer(color, {.width = s_Size, .height = s_Size}, readback, rowPitch);
   });

   std::vector<std::byte> bytes(rowPitch * s_Size);
   readback.Read(bytes);
   std::vector<uint8_t> red;
   for (uint32_t y = 0; y < s_Size; ++y) {
      for (uint32_t x = 0; x < s_Size; ++x) {
         red.push_back(static_cast<uint8_t>(bytes[y * rowPitch + x * 4]));
      }
   }
   return red;
}


// Pixels that are neither empty nor fully covered: the anti-aliased ones.
std::size_t
CountPartialPixels(const std::vector<uint8_t>& red) {
   std::size_t count = 0;
   for (const uint8_t value : red) {
      if (value > 8 && value < 247) {
         ++count;
      }
   }
   return count;
}

}


TEST_CASE("Multisampling anti-aliases a triangle's edge once resolved", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU: the test renders on the GPU.");
   }
   if (!CanMultisample(*device)) {
      SKIP("The GPU cannot multisample and resolve the test's targets.");
   }
   const Constants white = {.color = {1.0f, 1.0f, 1.0f, 1.0f}, .shape = 1};

   // With one sample a pixel is either inside the triangle or not.
   CHECK(CountPartialPixels(Draw(*device, 1, false, white)) == 0);
   // With four, pixels the diagonal crosses are covered in part, and resolve to grey.
   CHECK(CountPartialPixels(Draw(*device, s_SampleCount, false, white)) >= s_Size / 2);
}


TEST_CASE("Alpha to coverage covers samples in proportion to alpha", "[renderer][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU: the test renders on the GPU.");
   }
   if (!CanMultisample(*device)) {
      SKIP("The GPU cannot multisample and resolve the test's targets.");
   }
   const Constants halfAlpha = {.color = {1.0f, 1.0f, 1.0f, 0.5f}, .shape = 0};

   // Without alpha to coverage, alpha is just stored: every sample is white.
   const std::vector<uint8_t> opaque = Draw(*device, s_SampleCount, false, halfAlpha);
   CHECK(opaque[opaque.size() / 2] == 255);

   // With it, about half of each pixel's samples are covered, so the resolved image is about
   // half white. Hardware may dither the pattern between pixels, so the average is checked.
   const std::vector<uint8_t> covered = Draw(*device, s_SampleCount, true, halfAlpha);
   uint32_t sum = 0;
   for (const uint8_t value : covered) {
      sum += value;
   }
   const float average = static_cast<float>(sum) / static_cast<float>(covered.size()) / 255.0f;
   CHECK(average > 0.3f);
   CHECK(average < 0.7f);
}
