#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EntityPicking.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <exception>
#include <memory>
#include <span>
#include <unordered_set>
#include <vector>

namespace pk = Pikzel;

namespace {

std::array<uint32_t, 4>
GetRegion(const std::array<float, 2>& from, const std::array<float, 2>& to) {
   const pk::ScissorRect region = pk::GetPickRegion(from, to, 100, 50);
   return {static_cast<uint32_t>(region.x), static_cast<uint32_t>(region.y), region.width, region.height};
}


uint32_t
GetId(const pk::Entity entity) {
   return entity.GetHandle() + 1;
}

}


TEST_CASE("A pick region covers the pixels a drag touches, whichever way it went", "[Editor][Picking]") {
   using Region = std::array<uint32_t, 4>;
   CHECK(GetRegion({10.5f, 20.5f}, {12.5f, 23.5f}) == Region{10, 20, 3, 4});
   CHECK(GetRegion({12.5f, 23.5f}, {10.5f, 20.5f}) == Region{10, 20, 3, 4});
   CHECK(GetRegion({12.5f, 20.5f}, {10.5f, 23.5f}) == Region{10, 20, 3, 4});
   // A click.
   CHECK(GetRegion({10.5f, 20.5f}, {10.5f, 20.5f}) == Region{10, 20, 1, 1});
}


TEST_CASE("A pick region stays inside the image", "[Editor][Picking]") {
   using Region = std::array<uint32_t, 4>;
   CHECK(GetRegion({-30.0f, -5.0f}, {500.0f, 500.0f}) == Region{0, 0, 100, 50});
   CHECK(GetRegion({100.0f, 50.0f}, {100.0f, 50.0f}) == Region{99, 49, 1, 1});
   CHECK(GetRegion({90.0f, 40.0f}, {1e30f, -1e30f}) == Region{90, 0, 10, 41});
   // Entirely outside, as after the image shrank.
   CHECK(GetRegion({200.0f, 10.0f}, {300.0f, 20.0f}) == Region{99, 10, 1, 11});
}


TEST_CASE("Picked ids become entities, each once and in hierarchy order", "[Editor][Picking]") {
   pk::Scene scene(1);
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity first = scene.CreateEntity("First");
   const pk::Entity second = scene.CreateEntity("Second");
   const pk::Entity destroyed = scene.CreateEntity("Destroyed");
   scene.SetParent(first, parent);
   scene.SetParent(second, parent);

   std::unordered_set<uint32_t> ids;
   const std::vector<uint32_t> row = {0, GetId(second), GetId(second), 0, GetId(first), GetId(destroyed), GetId(second)};
   pk::CollectEntityIds(row, ids);
   pk::CollectEntityIds(std::vector{GetId(parent), GetId(first)}, ids);
   CHECK(ids.size() == 4);

   // The entity that takes a destroyed one's slot is not mistaken for it.
   scene.DestroyEntity(destroyed);
   scene.CreateEntity("Replacement");
   CHECK(pk::FindPickedEntities(scene, ids) == std::vector{parent, first, second});
   CHECK(pk::FindPickedEntities(scene, {}).empty());
}


// Three triangles side by side in front of the camera, and one hidden behind the middle one. The
// region starts away from the image's corner, and its rows are padded in the buffer, as a box
// dragged in the viewport's are.
TEST_CASE("Reading back a region of entity ids finds what is visible in it", "[Editor][Picking][renderer]") {
   std::unique_ptr<pk::GraphicsDevice> device;
   try {
      device = std::make_unique<pk::GraphicsDevice>(pk::GraphicsDeviceSettings{});
   } catch (const std::exception&) {
      SKIP("No GPU");
   }
   pk::JobPool jobs({.name = "Test worker", .threadCount = 1});
   pk::AssetManager assets({}, jobs);
   const pk::AssetId mesh = pk::GenerateGuid();
   const pk::BoundingBox bounds = {.min = rtm::vector_set(-0.5f, -0.5f, 0.0f), .max = rtm::vector_set(0.5f, 0.5f, 0.0f)};
   assets.Add(
      mesh,
      pk::MeshAsset{
         .name = "Triangle",
         .vertices = {{.position = {-0.5f, -0.5f, 0}, .normal = {0, 0, 1}}, {.position = {0.5f, -0.5f, 0}, .normal = {0, 0, 1}}, {.position = {0, 0.5f, 0}, .normal = {0, 0, 1}}},
         .indices = {0, 1, 2},
         .submeshes = {{.indexCount = 3, .vertexCount = 3, .bounds = bounds}},
         .bounds = bounds,
      }
   );
   pk::Scene scene;
   const auto addMesh = [&](const float x, const float z, const float scale) {
      const pk::Entity entity = scene.CreateEntity("Triangle");
      scene.Get<pk::Transform>(entity) = {.Translation = rtm::vector_set(x, 0.0f, z), .Scale = rtm::vector_set(scale)};
      scene.Add<pk::MeshInstance>(entity, pk::MeshInstance{.Mesh = mesh});
      return entity;
   };
   // The camera is at the origin, looking down -Z.
   const pk::Entity left = addMesh(-1.5f, -5.0f, 1.0f);
   const pk::Entity middle = addMesh(0.0f, -5.0f, 1.0f);
   const pk::Entity right = addMesh(1.5f, -5.0f, 1.0f);
   addMesh(0.0f, -6.0f, 0.5f);
   scene.UpdateWorldTransforms();

   pk::SceneRenderer renderer(*device, assets, {.colorFormat = pk::Format::RGBA8Unorm});
   renderer.LoadAssets(scene);
   constexpr uint32_t size = 128;
   const pk::Texture idTexture(*device, {.width = size, .height = size, .format = pk::SceneRenderer::EntityIdFormat, .usage = pk::TextureUsage::ColorAttachment});
   const pk::Texture depth(*device, {.width = size, .height = size, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment});
   const auto pick = [&](const pk::ScissorRect& region) {
      const uint32_t alignment = device->GetTextureCopyRowAlignment();
      const uint32_t rowPitch = (region.width * static_cast<uint32_t>(sizeof(uint32_t)) + alignment - 1) / alignment * alignment;
      const pk::Buffer readback(*device, pk::BufferSettings{.size = static_cast<uint64_t>(rowPitch) * region.height, .isHostReadable = true});
      device->RunCommands([&](pk::CommandList& commands) {
         using enum pk::TextureState;
         commands.TransitionTexture(idTexture, Undefined, ColorAttachment);
         commands.TransitionTexture(depth, Undefined, DepthAttachment);
         renderer.BeginFrame(scene, commands, 0);
         renderer.RenderEntityIds(scene, {}, commands, idTexture.GetRenderTarget(), depth.GetRenderTarget(), region);
         commands.TransitionTexture(idTexture, ColorAttachment, CopySource);
         commands.CopyTextureToBuffer(idTexture, region, readback, rowPitch);
      });
      std::unordered_set<uint32_t> ids;
      std::vector<uint32_t> row(region.width);
      for (uint32_t y = 0; y < region.height; ++y) {
         readback.Read(std::as_writable_bytes(std::span(row)), static_cast<uint64_t>(y) * rowPitch);
         pk::CollectEntityIds(row, ids);
      }
      return ids;
   };
   using Ids = std::unordered_set<uint32_t>;

   // Everything but the hidden one.
   CHECK(pick({.width = size, .height = size}) == Ids{GetId(left), GetId(middle), GetId(right)});
   // The right part of the image, an odd number of pixels wide, and then only empty space.
   CHECK(pick({.x = 51, .y = 33, .width = 77, .height = 61}) == Ids{GetId(middle), GetId(right)});
   CHECK(pick({.x = 90, .y = 2, .width = 37, .height = 5}).empty());
}
