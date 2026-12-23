#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Scene.h"

#include <catch2/catch_test_macros.hpp>

#include <spdlog/sinks/ringbuffer_sink.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pk = Pikzel;

// How the scene renderer deals with assets it cannot put on the GPU. Skipped without a GPU.

namespace {

std::unique_ptr<pk::GraphicsDevice>
TryCreateDevice(const pk::GraphicsDeviceSettings& settings = {}) {
   try {
      return std::make_unique<pk::GraphicsDevice>(settings);
   } catch (const std::exception&) {
      return nullptr;
   }
}


pk::TextureAsset
MakeTexture(std::string name, const std::size_t byteCount) {
   return {.name = std::move(name), .width = 4, .height = 4, .mipCount = 1, .texels = std::vector<std::byte>(byteCount, std::byte{255})};
}


// A triangle with a submesh for each of the materials.
pk::MeshAsset
MakeMesh(const std::vector<pk::AssetId>& materials) {
   const pk::BoundingBox bounds = {.min = rtm::vector_set(0.0f, 0.0f, 0.0f), .max = rtm::vector_set(1.0f, 1.0f, 0.0f)};
   pk::MeshAsset mesh{
      .name = "Triangle",
      .vertices = {{.position = {0, 0, 0}}, {.position = {1, 0, 0}}, {.position = {0, 1, 0}}},
      .indices = {0, 1, 2},
      .bounds = bounds,
   };
   for (const pk::AssetId material : materials) {
      mesh.submeshes.push_back({.indexCount = 3, .vertexCount = 3, .material = material, .bounds = bounds});
   }
   return mesh;
}


// Calls function, and returns the upload failures logged meanwhile.
std::vector<std::string>
ListFailures(const std::function<void()>& function) {
   const auto sink = std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(8192);
   spdlog::logger& logger = pk::Log::GetCoreLogger();
   logger.sinks().push_back(sink);
   function();
   logger.sinks().pop_back();
   std::vector<std::string> messages = sink->last_formatted();
   std::erase_if(messages, [](const std::string& message) {
      return !message.contains("Failed to upload");
   });
   return messages;
}


std::vector<std::string>
LoadAndListFailures(pk::SceneRenderer& renderer, const pk::Scene& scene) {
   return ListFailures([&] {
      renderer.LoadAssets(scene);
   });
}

}


TEST_CASE("A texture that cannot be uploaded does not stop the rest of the scene", "[renderer][scenerenderer]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::JobPool jobs({.name = "Test worker", .threadCount = 1});
   pk::AssetManager assets({}, jobs);
   const pk::AssetId badTexture = pk::GenerateGuid();
   const pk::AssetId goodTexture = pk::GenerateGuid();
   const pk::AssetId material = pk::GenerateGuid();
   const pk::AssetId mesh = pk::GenerateGuid();
   // Too few texels for its size.
   assets.Add(badTexture, MakeTexture("Bad", 4));
   assets.Add(goodTexture, MakeTexture("Good", 64));
   assets.Add(material, pk::MaterialAsset{.name = "Material", .baseColorTexture = badTexture, .normalTexture = goodTexture});
   assets.Add(mesh, MakeMesh({material}));

   pk::Scene scene;
   scene.Add<pk::MeshInstance>(scene.CreateEntity("Triangle"), pk::MeshInstance{.Mesh = mesh});
   scene.UpdateWorldTransforms();
   pk::SceneRenderer renderer(*device, assets, {.colorFormat = pk::Format::RGBA8Srgb});

   const std::vector<std::string> failures = LoadAndListFailures(renderer, scene);
   REQUIRE(failures.size() == 1);
   CHECK(failures[0].contains("texture 'Bad'"));
   CHECK(renderer.ComputeBounds(scene).has_value());

   // Remembered, rather than tried again.
   CHECK(LoadAndListFailures(renderer, scene).empty());

   // Until it is replaced, by one that works.
   assets.Invalidate(badTexture);
   assets.Add(badTexture, MakeTexture("Mended", 64));
   renderer.InvalidateAssets(std::vector{badTexture});
   CHECK(LoadAndListFailures(renderer, scene).empty());
   CHECK(renderer.ComputeBounds(scene).has_value());
}


TEST_CASE("A panorama that cannot be uploaded is replaced by the simple sky", "[renderer][scenerenderer]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::JobPool jobs({.name = "Test worker", .threadCount = 1});
   pk::AssetManager assets({}, jobs);
   const pk::AssetId panorama = pk::GenerateGuid();
   // Too few texels for its size.
   assets.Add(panorama, pk::EnvironmentAsset{.name = "Bad", .panorama = {.width = 4, .height = 2, .texels = std::vector<float>(4, 1.0f)}});
   pk::Scene scene;
   scene.Add<pk::SkyLight>(scene.CreateEntity("Sky"), pk::SkyLight{.Panorama = panorama});
   scene.UpdateWorldTransforms();
   pk::SceneRenderer renderer(*device, assets, {.colorFormat = pk::Format::RGBA8Srgb});
   renderer.LoadAssets(scene);

   // The start of a frame prepares the environment.
   const auto beginFrame = [&] {
      device->RunCommands([&](pk::CommandList& commands) {
         renderer.BeginFrame(scene, commands, 0);
      });
   };
   const std::vector<std::string> failures = ListFailures(beginFrame);
   REQUIRE(failures.size() == 1);
   CHECK(failures[0].contains("environment 'Bad'"));
   // Remembered, rather than tried again every frame.
   CHECK(ListFailures(beginFrame).empty());
}


// More materials than the descriptor pool holds sets, whatever else is in it (see GraphicsDevice).
// Without validation, as in a release build: with it, NRI ends the program at the first failure.
TEST_CASE("Materials beyond the descriptor pool's capacity fail one by one", "[renderer][scenerenderer]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice({.isApiValidationEnabled = false, .isNriValidationEnabled = false, .isSyncValidationEnabled = false});
   if (!device) {
      SKIP("No GPU");
   }
   pk::JobPool jobs({.name = "Test worker", .threadCount = 1});
   pk::AssetManager assets({}, jobs);
   std::vector<pk::AssetId> materials(4200);
   for (pk::AssetId& material : materials) {
      material = pk::GenerateGuid();
      assets.Add(material, pk::MaterialAsset{.name = "Material"});
   }
   const pk::AssetId mesh = pk::GenerateGuid();
   assets.Add(mesh, MakeMesh(materials));
   pk::Scene scene;
   scene.Add<pk::MeshInstance>(scene.CreateEntity("Triangle"), pk::MeshInstance{.Mesh = mesh});
   scene.UpdateWorldTransforms();
   pk::SceneRenderer renderer(*device, assets, {.colorFormat = pk::Format::RGBA8Srgb});

   const std::vector<std::string> failures = LoadAndListFailures(renderer, scene);
   REQUIRE_FALSE(failures.empty());
   CHECK(failures.size() < materials.size());
   CHECK(failures[0].contains("material 'Material'"));
   CHECK(renderer.ComputeBounds(scene).has_value());

   // The sets of released materials are used again, so a scene within the limit then loads whole.
   renderer.ReleaseAssets();
   assets.Add(mesh, MakeMesh({materials.back()}));
   CHECK(LoadAndListFailures(renderer, scene).empty());
}
