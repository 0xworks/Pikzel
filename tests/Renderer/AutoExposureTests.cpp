#include "Pikzel/Renderer/AutoExposure.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Renderer/Texture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace pk = Pikzel;
using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-4f;

// The histogram with count pixels in each listed bin.
std::array<uint32_t, pk::ExposureHistogramBinCount>
MakeHistogram(std::initializer_list<std::pair<uint32_t, uint32_t>> binCounts) {
   std::array<uint32_t, pk::ExposureHistogramBinCount> histogram = {};
   for (const auto& [bin, count] : binCounts) {
      histogram[bin] = count;
   }
   return histogram;
}

}


TEST_CASE("Luminance is sorted into the histogram's bins by its logarithm", "[renderer][exposure]") {
   // Black, negative and NaN pixels count as the darkest.
   CHECK(pk::GetExposureHistogramBin(0.0f) == 0);
   CHECK(pk::GetExposureHistogramBin(-1.0f) == 0);
   CHECK(pk::GetExposureHistogramBin(std::numeric_limits<float>::quiet_NaN()) == 0);
   // Beyond the range, values are clamped into the end bins.
   CHECK(pk::GetExposureHistogramBin(1e-30f) == 0);
   CHECK(pk::GetExposureHistogramBin(std::numeric_limits<float>::infinity()) == pk::ExposureHistogramBinCount - 1);
   // The range covers everything half floats hold.
   CHECK(pk::ExposureHistogramMaxLog2 >= std::log2(65504.0f));
   CHECK(pk::GetExposureHistogramBin(std::exp2(-24.0f)) == 0);
   CHECK(pk::GetExposureHistogramBin(std::exp2(-23.0f)) > 0);

   // Each bin's centre falls in that bin, and the bins are evenly spaced in stops.
   for (uint32_t bin = 0; bin < pk::ExposureHistogramBinCount; ++bin) {
      CHECK(pk::GetExposureHistogramBin(std::exp2(pk::GetExposureHistogramBinLog2(bin))) == bin);
   }
   const float binWidth = (pk::ExposureHistogramMaxLog2 - pk::ExposureHistogramMinLog2) / static_cast<float>(pk::ExposureHistogramBinCount);
   CHECK_THAT(pk::GetExposureHistogramBinLog2(1) - pk::GetExposureHistogramBinLog2(0), WithinAbs(binWidth, s_Tolerance));
}


TEST_CASE("The histogram's mean leaves out the darkest and brightest pixels", "[renderer][exposure]") {
   CHECK_FALSE(pk::ComputeHistogramMeanLog2(MakeHistogram({}), 0.1f, 0.9f));

   // Every pixel in one bin: its centre, whatever the percentiles.
   CHECK_THAT(*pk::ComputeHistogramMeanLog2(MakeHistogram({{100, 50}}), 0.1f, 0.9f), WithinAbs(pk::GetExposureHistogramBinLog2(100), s_Tolerance));

   // A tenth of the pixels black and a tenth as bright as the sun: both left out.
   const auto withOutliers = MakeHistogram({{0, 10}, {100, 80}, {255, 10}});
   CHECK_THAT(*pk::ComputeHistogramMeanLog2(withOutliers, 0.1f, 0.9f), WithinAbs(pk::GetExposureHistogramBinLog2(100), s_Tolerance));
   // With every pixel counted, they pull the mean apart in proportion.
   const float all = (10.0f * pk::GetExposureHistogramBinLog2(0) + 80.0f * pk::GetExposureHistogramBinLog2(100) + 10.0f * pk::GetExposureHistogramBinLog2(255)) / 100.0f;
   CHECK_THAT(*pk::ComputeHistogramMeanLog2(withOutliers, 0.0f, 1.0f), WithinAbs(all, s_Tolerance));

   // A bin straddling a percentile counts in part: of 50 dark and 50 bright pixels, the window
   // from 25% to 100% holds 25 dark and 50 bright.
   const auto twoBins = MakeHistogram({{40, 50}, {160, 50}});
   const float partial = (25.0f * pk::GetExposureHistogramBinLog2(40) + 50.0f * pk::GetExposureHistogramBinLog2(160)) / 75.0f;
   CHECK_THAT(*pk::ComputeHistogramMeanLog2(twoBins, 0.25f, 1.0f), WithinAbs(partial, s_Tolerance));

   // Equal percentiles still give the luminance there.
   CHECK_THAT(*pk::ComputeHistogramMeanLog2(twoBins, 0.75f, 0.75f), WithinAbs(pk::GetExposureHistogramBinLog2(160), s_Tolerance));
}


TEST_CASE("The metered exposure matches a reflected-light meter", "[renderer][exposure]") {
   // log2(L * 100 / 12.5) = log2(8 L): a sunlit scene averaging 4096 cd/m^2 is EV100 15.
   CHECK_THAT(pk::ComputeAverageLuminanceEv100(4096.0f), WithinAbs(15.0f, s_Tolerance));
   CHECK_THAT(pk::ComputeAverageLuminanceEv100(0.125f), WithinAbs(0.0f, s_Tolerance));
   // Twice the light is one stop more.
   CHECK_THAT(pk::ComputeAverageLuminanceEv100(100.0f) - pk::ComputeAverageLuminanceEv100(50.0f), WithinAbs(1.0f, s_Tolerance));

   // The average shows at about 0.1 before tone mapping.
   const float luminance = 300.0f;
   CHECK_THAT(luminance * pk::ComputeExposure(pk::ComputeAverageLuminanceEv100(luminance)), WithinAbs(12.5f / 120.0f, s_Tolerance));
}


TEST_CASE("The exposure adapts towards its target over time", "[renderer][exposure]") {
   const pk::AutoExposureSettings settings = {.brighteningSpeed = 3.0f, .darkeningSpeed = 1.0f};

   CHECK(pk::AdaptEv100(10.0f, 14.0f, 0.0f, settings) == 10.0f);
   CHECK_THAT(pk::AdaptEv100(10.0f, 14.0f, 100.0f, settings), WithinAbs(14.0f, s_Tolerance));
   // After one second, exp(-speed) of the gap is left.
   CHECK_THAT(pk::AdaptEv100(10.0f, 14.0f, 1.0f, settings), WithinAbs(14.0f - 4.0f * std::exp(-3.0f), s_Tolerance));
   CHECK_THAT(pk::AdaptEv100(14.0f, 10.0f, 1.0f, settings), WithinAbs(10.0f + 4.0f * std::exp(-1.0f), s_Tolerance));

   // The same time gives the same result, however it is divided into frames.
   float stepped = 10.0f;
   for (int frame = 0; frame < 60; ++frame) {
      stepped = pk::AdaptEv100(stepped, 14.0f, 1.0f / 60.0f, settings);
   }
   CHECK_THAT(stepped, WithinAbs(pk::AdaptEv100(10.0f, 14.0f, 1.0f, settings), s_Tolerance));

   // Never past the target.
   CHECK(pk::AdaptEv100(10.0f, 14.0f, 0.5f, settings) < 14.0f);
   CHECK(pk::AdaptEv100(14.0f, 10.0f, 0.5f, settings) > 10.0f);
}


namespace {

std::unique_ptr<pk::GraphicsDevice>
TryCreateDevice() {
   try {
      return std::make_unique<pk::GraphicsDevice>();
   } catch (const std::exception&) {
      return nullptr;
   }
}


// Mirrors HistogramConstants in ExposureHistogram.slang.
struct HistogramConstants {
   float minLog2 = pk::ExposureHistogramMinLog2;
   float binsPerLog2 = static_cast<float>(pk::ExposureHistogramBinCount) / (pk::ExposureHistogramMaxLog2 - pk::ExposureHistogramMinLog2);
};


// The pipelines and layout SceneRenderer makes for the histogram passes.
pk::Pipeline
CreateHistogramPipeline(pk::GraphicsDevice& device, const char* entryPoint) {
   const pk::Shader shader(device, "ExposureHistogram", entryPoint);
   return pk::Pipeline(
      device,
      pk::ComputePipelineSettings{
         .computeShader = &shader,
         .descriptorSets = {
            {.registerSpace = 1,
             .ranges = {
                {.type = pk::DescriptorType::StorageTexture, .baseRegister = 0},
                {.type = pk::DescriptorType::Texture, .baseRegister = 0},
             }},
         },
         .pushConstantsSize = sizeof(HistogramConstants),
      }
   );
}

}


// The GPU's histogram must match GetExposureHistogramBin pixel for pixel, or the CPU's averages
// would be of something else. The image is bigger than one 16 x 16 group, and not a multiple of
// it, so that groups add into the same bins and the edge groups skip their missing pixels.
TEST_CASE("The GPU's exposure histogram counts each pixel in the bin the CPU expects", "[renderer][exposure][gpu]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU available");
   }

   constexpr uint32_t width = 37;
   constexpr uint32_t height = 21;
   std::vector<float> pixels;
   std::vector<uint32_t> expected(pk::ExposureHistogramBinCount, 0);
   for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
         const uint32_t index = y * width + x;
         // Greys at the centres of every bin in turn, far from their edges, where rounding in the
         // shader's log2 cannot move them, with some black pixels and a NaN.
         float value = std::exp2(pk::GetExposureHistogramBinLog2(index % pk::ExposureHistogramBinCount));
         if (index % 13 == 0) {
            value = 0.0f;
         } else if (index == 5) {
            value = std::numeric_limits<float>::quiet_NaN();
         }
         // A grey's luminance is its value, give or take rounding of the weights.
         const std::array<float, 4> color = {value, value, value, 1.0f};
         pixels.insert(pixels.end(), color.begin(), color.end());
         ++expected[pk::GetExposureHistogramBin(value)];
      }
   }

   const pk::Texture scene(*device, {.width = width, .height = height, .format = pk::Format::RGBA32Float}, std::as_bytes(std::span(pixels)));
   const pk::Texture histogram(*device, {.width = pk::ExposureHistogramBinCount, .height = 1, .format = pk::Format::R32Uint, .usage = pk::TextureUsage::Storage});
   const pk::Pipeline clear = CreateHistogramPipeline(*device, "Clear");
   const pk::Pipeline accumulate = CreateHistogramPipeline(*device, "Accumulate");
   pk::DescriptorSet set(*device, accumulate, 0);
   set.SetStorageTexture(0, histogram, 0);
   set.SetTexture(1, scene);

   const uint32_t alignment = device->GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (pk::ExposureHistogramBinCount * 4 + alignment - 1) / alignment * alignment;
   const pk::Buffer readback(*device, pk::BufferSettings{.size = rowPitch, .isHostReadable = true});

   device->RunCommands([&](pk::CommandList& commands) {
      using enum pk::TextureState;
      const HistogramConstants constants;
      commands.TransitionTexture(histogram, Undefined, Storage);
      commands.BindPipeline(clear);
      commands.BindDescriptorSet(0, set);
      commands.PushConstants(constants);
      commands.Dispatch(1);
      commands.TransitionTexture(histogram, Storage, Storage);
      commands.BindPipeline(accumulate);
      commands.BindDescriptorSet(0, set);
      commands.PushConstants(constants);
      commands.Dispatch((width + 15) / 16, (height + 15) / 16);
      commands.TransitionTexture(histogram, Storage, CopySource);
      commands.CopyTextureToBuffer(histogram, {.width = pk::ExposureHistogramBinCount, .height = 1}, readback, rowPitch);
   });

   std::vector<uint32_t> counts(pk::ExposureHistogramBinCount);
   readback.Read(std::as_writable_bytes(std::span(counts)));
   uint32_t total = 0;
   for (uint32_t bin = 0; bin < pk::ExposureHistogramBinCount; ++bin) {
      INFO("bin " << bin);
      CHECK(counts[bin] == expected[bin]);
      total += counts[bin];
   }
   CHECK(total == width * height);
}
