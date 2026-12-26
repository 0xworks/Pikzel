#include "PikzelRun/ScreenshotRenderer.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/vector4f.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <utility>

namespace pk = Pikzel;

namespace {

constexpr uint32_t s_Width = 50;
constexpr uint32_t s_Height = 30;


std::unique_ptr<pk::ScreenshotRenderer>
TryCreateRenderer(pk::AssetManager& assets) {
   try {
      return std::make_unique<pk::ScreenshotRenderer>(assets, pk::ScreenshotSettings{.width = s_Width, .height = s_Height});
   } catch (const std::exception&) {
      return nullptr;
   }
}


// A channel (0 red, 1 green, 2 blue) of the texel at (x, y).
int
GetChannel(const pk::ImageData& image, const uint32_t x, const uint32_t y, const std::size_t channel) {
   return static_cast<int>(image.texels[(static_cast<std::size_t>(y) * image.width + x) * 4 + channel]);
}

}


// The sky is blue above and red below, so a picture shows which way it was taken.
TEST_CASE("A screenshot shows what a camera sees", "[tools][renderer]") {
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::JobPool jobs;
   pk::AssetManager assets({}, backgroundJobs);
   const std::unique_ptr<pk::ScreenshotRenderer> renderer = TryCreateRenderer(assets);
   if (!renderer) {
      SKIP("No GPU");
   }
   pk::World world(assets, jobs, {});
   const auto setScene = [&](const bool hasCamera, const bool isAutoExposed) {
      pk::Scene scene;
      scene.Add<pk::SkyLight>(scene.CreateEntity("Sky"), pk::SkyLight{.SkyColor = {0.0f, 0.0f, 1.0f}, .GroundColor = {1.0f, 0.0f, 0.0f}, .Intensity = 6000.0f});
      if (hasCamera) {
         // Automatic exposure starts from this, which is far too dark to show anything.
         scene.Add<pk::Camera>(scene.CreateEntity("Camera"), pk::Camera{.Ev100 = isAutoExposed ? 30.0f : 14.0f, .IsAutoExposureEnabled = isAutoExposed, .IsPrimary = true});
      }
      world.SetScene(std::move(scene));
      world.Update({}, 1.0f / 60.0f);
   };

   SECTION("The game's") {
      setScene(true, false);
      const pk::ImageData image = renderer->Capture(world);
      REQUIRE(image.width == s_Width);
      REQUIRE(image.height == s_Height);
      REQUIRE(image.texels.size() == s_Width * s_Height * 4);
      CHECK(GetChannel(image, 25, 1, 2) > GetChannel(image, 25, 1, 0) + 50);
      CHECK(GetChannel(image, 25, 28, 0) > GetChannel(image, 25, 28, 2) + 50);
      CHECK(GetChannel(image, 25, 15, 3) == 255);
   }

   SECTION("The game's, with its exposure measured") {
      setScene(true, true);
      const pk::ImageData image = renderer->Capture(world);
      CHECK(GetChannel(image, 25, 1, 2) > 50);
   }

   SECTION("One given, looking straight down") {
      setScene(false, false);
      const pk::ImageData image = renderer->Capture(world, pk::ScreenshotCamera{.position = rtm::vector_set(0.0f, 10.0f, 0.0f), .target = rtm::vector_set(0.0f, 0.0f, 0.0f)});
      CHECK(GetChannel(image, 25, 15, 0) > GetChannel(image, 25, 15, 2) + 50);
   }

   SECTION("None, which leaves the picture dark") {
      setScene(false, false);
      const pk::ImageData image = renderer->Capture(world);
      CHECK(GetChannel(image, 25, 15, 0) < 30);
   }
}
