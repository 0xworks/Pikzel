#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <catch2/catch_test_macros.hpp>

#include <spdlog/sinks/ringbuffer_sink.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pk = Pikzel;

// How the scene renderer deals with assets it cannot put on the GPU, and with more lights than it has
// room for. Skipped without a GPU.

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


// A lamp close to a wall, among more distant lights than there is room for, each brighter than the
// lamp but far too far away to show. Which lights to use is tested in LightSelectionTests; this is
// that the ones chosen are those drawn with, and those given shadows.
TEST_CASE("A nearby lamp lights the scene, and casts shadows, among many distant lights", "[renderer][scenerenderer][light]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::JobPool jobs({.name = "Test worker", .threadCount = 1});
   pk::AssetManager assets({}, jobs);
   const pk::AssetId mesh = pk::GenerateGuid();
   const pk::BoundingBox bounds = {.min = rtm::vector_set(-1.0f, -1.0f, 0.0f), .max = rtm::vector_set(3.0f, 3.0f, 0.0f)};
   assets.Add(
      mesh,
      pk::MeshAsset{
         .name = "Wall",
         .vertices = {{.position = {-1, -1, 0}, .normal = {0, 0, 1}}, {.position = {3, -1, 0}, .normal = {0, 0, 1}}, {.position = {-1, 3, 0}, .normal = {0, 0, 1}}},
         .indices = {0, 1, 2},
         .submeshes = {{.indexCount = 3, .vertexCount = 3, .bounds = bounds}},
         .bounds = bounds,
      }
   );

   pk::Scene scene;
   scene.Add<pk::SkyLight>(scene.CreateEntity("Sky"), pk::SkyLight{.Intensity = 0.0f});
   const auto addMesh = [&](const rtm::vector4f position, const float scale) {
      const pk::Entity entity = scene.CreateEntity("Mesh");
      scene.Get<pk::Transform>(entity) = {.Translation = position, .Scale = rtm::vector_set(scale)};
      scene.Add<pk::MeshInstance>(entity, pk::MeshInstance{.Mesh = mesh});
   };
   const auto addLight = [&](const rtm::vector4f position, const float intensity) {
      const pk::Entity entity = scene.CreateEntity("Light");
      scene.Get<pk::Transform>(entity).Translation = position;
      scene.Add<pk::Light>(entity, pk::Light{.Type = pk::LightType::Point, .Intensity = intensity});
      return entity;
   };
   // The camera is at the origin, looking down -Z at the wall.
   addMesh(rtm::vector_set(0.0f, 0.0f, -3.0f), 5.0f);
   // The lamp is between lights added before and after it, whichever the scene lists first.
   pk::Entity lamp;
   for (int i = 0; i < 40; ++i) {
      if (i == 20) {
         lamp = addLight(rtm::vector_set(0.0f, 2.0f, -1.0f), 100.0f);
      }
      addLight(rtm::vector_set(0.0f, 0.0f, 10'000.0f + static_cast<float>(i)), 200.0f);
   }

   pk::SceneRenderer renderer(*device, assets, {.colorFormat = pk::Format::RGBA8Unorm});
   renderer.LoadAssets(scene);
   constexpr uint32_t size = 16;
   const pk::Texture color(*device, {.width = size, .height = size, .format = pk::Format::RGBA8Unorm, .usage = pk::TextureUsage::ColorAttachment});
   const pk::Texture depth(*device, {.width = size, .height = size, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment});
   const uint32_t alignment = device->GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (size * 4 + alignment - 1) / alignment * alignment;
   const pk::Buffer readback(*device, pk::BufferSettings{.size = rowPitch * size, .isHostReadable = true});
   // How bright the middle of the image is, from 0 to 255.
   const auto draw = [&] {
      scene.UpdateWorldTransforms();
      device->RunCommands([&](pk::CommandList& commands) {
         using enum pk::TextureState;
         commands.TransitionTexture(color, Undefined, ColorAttachment);
         commands.TransitionTexture(depth, Undefined, DepthAttachment);
         renderer.BeginFrame(scene, commands, 0);
         renderer.Render(scene, {.ev100 = 0.0f, .bloomStrength = 0.0f, .isAmbientOcclusionEnabled = false}, commands, color.GetRenderTarget(), depth.GetRenderTarget());
         commands.TransitionTexture(color, ColorAttachment, CopySource);
         commands.CopyTextureToBuffer(color, {.width = size, .height = size}, readback, rowPitch);
      });
      std::vector<std::byte> bytes(rowPitch * size);
      readback.Read(bytes);
      return static_cast<int>(bytes[size / 2 * rowPitch + size / 2 * 4]);
   };

   CHECK(draw() > 50);

   SECTION("The light is the lamp's") {
      scene.Get<pk::Light>(lamp).Intensity = 0.0f;
      CHECK(draw() < 10);
   }

   SECTION("It casts shadows") {
      // Something small half way from the lamp to the middle of the wall, out of the camera's way.
      addMesh(rtm::vector_set(0.0f, 1.0f, -2.0f), 0.3f);
      CHECK(draw() < 10);
   }
}


// A floor meeting a wall, with a panel well in front of the crease between them. Seen with ambient
// occlusion alone, the crease is dark, and the panel, which nothing is near, is white, right up to its
// edges: at half resolution, enlarging must not bring the crease's darkness over them.
TEST_CASE("Half-resolution ambient occlusion matches full resolution, and keeps edges sharp", "[renderer][scenerenderer][quality]") {
   const std::unique_ptr<pk::GraphicsDevice> device = TryCreateDevice();
   if (!device) {
      SKIP("No GPU");
   }
   pk::JobPool jobs({.name = "Test worker", .threadCount = 1});
   pk::AssetManager assets({}, jobs);
   const pk::AssetId mesh = pk::GenerateGuid();
   const pk::BoundingBox bounds = {.min = rtm::vector_set(-9.0f, -1.0f, -4.0f), .max = rtm::vector_set(9.0f, 9.0f, 0.0f)};
   assets.Add(
      mesh,
      pk::MeshAsset{
         .name = "Corner",
         .vertices = {
            {.position = {-9, -1, 0}, .normal = {0, 1, 0}},
            {.position = {9, -1, 0}, .normal = {0, 1, 0}},
            {.position = {9, -1, -4}, .normal = {0, 1, 0}},
            {.position = {-9, -1, -4}, .normal = {0, 1, 0}},
            {.position = {-9, -1, -4}, .normal = {0, 0, 1}},
            {.position = {9, -1, -4}, .normal = {0, 0, 1}},
            {.position = {9, 9, -4}, .normal = {0, 0, 1}},
            {.position = {-9, 9, -4}, .normal = {0, 0, 1}},
            {.position = {-0.2f, -0.4f, -1}, .normal = {0, 0, 1}},
            {.position = {0.2f, -0.4f, -1}, .normal = {0, 0, 1}},
            {.position = {0.2f, 0.2f, -1}, .normal = {0, 0, 1}},
            {.position = {-0.2f, 0.2f, -1}, .normal = {0, 0, 1}},
         },
         .indices = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11},
         .submeshes = {{.indexCount = 18, .vertexCount = 12, .bounds = bounds}},
         .bounds = bounds,
      }
   );
   pk::Scene scene;
   scene.Add<pk::MeshInstance>(scene.CreateEntity("Corner"), pk::MeshInstance{.Mesh = mesh});
   scene.UpdateWorldTransforms();
   pk::SceneRenderer renderer(*device, assets, {.colorFormat = pk::Format::RGBA8Unorm});
   renderer.LoadAssets(scene);

   // Odd, so that the half-size image does not cover the last row and column.
   constexpr uint32_t size = 201;
   const pk::Texture color(*device, {.width = size, .height = size, .format = pk::Format::RGBA8Unorm, .usage = pk::TextureUsage::ColorAttachment});
   const pk::Texture depth(*device, {.width = size, .height = size, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment});
   const uint32_t alignment = device->GetTextureCopyRowAlignment();
   const uint32_t rowPitch = (size * 4 + alignment - 1) / alignment * alignment;
   const pk::Buffer readback(*device, pk::BufferSettings{.size = rowPitch * size, .isHostReadable = true});
   // Less than the panel's distance from the floor.
   constexpr float radius = 0.5f;
   // The ambient occlusion of each pixel, row by row, from 0 to 255.
   const auto draw = [&](const bool isHalfResolution) {
      device->RunCommands([&](pk::CommandList& commands) {
         using enum pk::TextureState;
         commands.TransitionTexture(color, Undefined, ColorAttachment);
         commands.TransitionTexture(depth, Undefined, DepthAttachment);
         renderer.BeginFrame(scene, commands, 0);
         renderer.Render(scene, {.bloomStrength = 0.0f, .isAmbientOcclusionHalfResolution = isHalfResolution, .ambientOcclusionRadius = radius, .isAmbientOcclusionViewEnabled = true}, commands, color.GetRenderTarget(), depth.GetRenderTarget());
         commands.TransitionTexture(color, ColorAttachment, CopySource);
         commands.CopyTextureToBuffer(color, {.width = size, .height = size}, readback, rowPitch);
      });
      std::vector<std::byte> bytes(rowPitch * size);
      readback.Read(bytes);
      std::vector<int> pixels;
      for (uint32_t y = 0; y < size; ++y) {
         for (uint32_t x = 0; x < size; ++x) {
            pixels.push_back(static_cast<int>(bytes[y * rowPitch + x * 4]));
         }
      }
      return pixels;
   };

   const std::vector<int> full = draw(false);
   const std::vector<int> half = draw(true);
   // In brackets, so that a failure does not print every pixel.
   CHECK((half != full));

   int64_t difference = 0;
   for (std::size_t i = 0; i < full.size(); ++i) {
      difference += std::abs(half[i] - full[i]);
   }
   CHECK(static_cast<double>(difference) / static_cast<double>(full.size()) < 3.0);
   CHECK(*std::ranges::min_element(full) < 190);
   CHECK(*std::ranges::min_element(half) < 190);

   // The panel's pixels, from the camera at the origin: its corners over its distance, times the
   // projection's scale. Those the edge crosses are left out.
   const float scale = 1.0f / std::tan(pk::SceneView{}.verticalFov * 0.5f);
   const auto toPixel = [&](const float tangent) {
      return (tangent * scale * 0.5f + 0.5f) * static_cast<float>(size);
   };
   int darkest = 255;
   for (int y = static_cast<int>(toPixel(-0.2f)) + 1; y < static_cast<int>(toPixel(0.4f)); ++y) {
      for (int x = static_cast<int>(toPixel(-0.2f)) + 1; x < static_cast<int>(toPixel(0.2f)); ++x) {
         darkest = std::min(darkest, half[static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x)]);
      }
   }
   CHECK(darkest > 245);

   // Changed back, it is as it was.
   CHECK((draw(false) == full));
}
