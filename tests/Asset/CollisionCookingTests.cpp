#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/CollisionMeshSystem.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/World.h"
#include "PikzelAssetPipeline/CollisionCooking.h"
#include "PikzelAssetPipeline/ModelSplitter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_ModelId{.High = 1, .Low = 2};


rtm::vqvf
MakeTransform(const rtm::vector4f translation, const rtm::vector4f scale = rtm::vector_set(1.0f)) {
   return rtm::vqv_set(rtm::quat_identity(), translation, scale);
}


// A model of one mesh, a floor panel 2 m square facing up, placed twice: at x = 10, 1 m up, and, by a
// node that mirrors it, at x = -10, 2 m up. The mesh is in two submeshes, a triangle each.
pk::ImportedModel
MakeModel() {
   pk::ModelData model;
   for (const std::array<float, 3>& position : std::vector<std::array<float, 3>>{{-1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, -1.0f}}) {
      model.vertices.push_back({.position = position});
   }
   model.indices = {0, 1, 2, 0, 1, 2};
   model.meshes.push_back({.name = "Panel", .submeshes = {{.firstIndex = 0, .indexCount = 3, .baseVertex = 0, .vertexCount = 3}, {.firstIndex = 3, .indexCount = 3, .baseVertex = 3, .vertexCount = 3}}});
   model.nodes.push_back({.name = "Root", .localTransform = MakeTransform(rtm::vector_set(0.0f, 1.0f, 0.0f)), .children = {1, 2}});
   model.nodes.push_back({.name = "Right", .localTransform = MakeTransform(rtm::vector_set(10.0f, 0.0f, 0.0f)), .mesh = 0, .parent = 0});
   model.nodes.push_back({.name = "Left", .localTransform = MakeTransform(rtm::vector_set(-10.0f, 1.0f, 0.0f), rtm::vector_set(-1.0f, 1.0f, 1.0f)), .mesh = 0, .parent = 0});
   model.rootNodes = {0};
   pk::ImportedModel imported = pk::SplitModel(std::move(model), s_ModelId, "Panels", {});
   pk::CookModelCollision(imported);
   return imported;
}


const pk::CollisionMeshAsset*
FindCollision(const pk::ImportedModel& model, const pk::AssetId source) {
   const auto found = std::ranges::find(model.collisionMeshes, pk::GetCollisionMeshId(source), &pk::ImportedAsset<pk::CollisionMeshAsset>::id);
   return found != model.collisionMeshes.end() ? &found->asset : nullptr;
}


std::optional<float>
HeightAt(const pk::World& world, const float x) {
   const std::optional<pk::PhysicsHit> hit = world.GetPhysics().CastRay(rtm::vector_set(x, 10.0f, 0.1f), rtm::vector_set(0.0f, -1.0f, 0.0f), 20.0f);
   return hit ? std::optional(static_cast<float>(rtm::vector_get_y(hit->point))) : std::nullopt;
}

}


TEST_CASE("A model gets a collision mesh for each mesh, and one for the whole of it", "[asset][collisionmesh]") {
   const pk::ImportedModel model = MakeModel();
   REQUIRE(model.collisionMeshes.size() == 2);

   const pk::CollisionMeshAsset* mesh = FindCollision(model, model.meshes[0].id);
   REQUIRE(mesh != nullptr);
   CHECK(mesh->name == "Panel");
   CHECK(mesh->mesh.boundsMin == std::array{-1.0f, 0.0f, -1.0f});
   CHECK(pk::GetTriangleCount(mesh->mesh) == 2);

   const pk::CollisionMeshAsset* whole = FindCollision(model, s_ModelId);
   REQUIRE(whole != nullptr);
   CHECK(whole->name == "Panels (whole model)");
   CHECK(whole->mesh.boundsMin == std::array{-11.0f, 1.0f, -1.0f});
   CHECK(whole->mesh.boundsMax == std::array{11.0f, 2.0f, 1.0f});
   CHECK(pk::GetTriangleCount(whole->mesh) == 4);
}


TEST_CASE("Skinned meshes get no collision mesh", "[asset][collisionmesh]") {
   pk::ImportedModel model = MakeModel();
   model.collisionMeshes.clear();
   model.meshes[0].asset.skin.emplace();
   pk::CookModelCollision(model);
   CHECK(model.collisionMeshes.empty());
}


TEST_CASE("A collision mesh is read back from its compiled file as it was cooked", "[asset][collisionmesh]") {
   const pk::ImportedModel model = MakeModel();
   const pk::ImportedAsset<pk::CollisionMeshAsset>& source = model.collisionMeshes.front();
   std::vector<std::byte> data = pk::SerializeAsset(source.id, source.asset);

   const auto read = pk::DeserializeAsset<pk::CollisionMeshAsset>(data, source.id);
   CHECK(read.name == source.asset.name);
   CHECK(read.mesh.boundsMin == source.asset.mesh.boundsMin);
   CHECK(read.mesh.boundsMax == source.asset.mesh.boundsMax);
   CHECK(read.mesh.hull == source.asset.mesh.hull);
   CHECK(read.mesh.triangles == source.asset.mesh.triangles);

   data.pop_back();
   CHECK_THROWS(pk::DeserializeAsset<pk::CollisionMeshAsset>(data, source.id));
}


TEST_CASE("A world loads its colliders' collision meshes, before anything can fall through them", "[scene][collisionmesh]") {
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::JobPool jobs;
   pk::AssetManager assets{{}, backgroundJobs};
   const pk::ImportedModel model = MakeModel();
   for (const auto& mesh : model.collisionMeshes) {
      assets.Add(mesh.id, mesh.asset);
   }
   const pk::AssetId whole = pk::GetCollisionMeshId(s_ModelId);

   pk::Scene scene;
   const pk::Entity root = pk::InstantiateModel(scene, model.model.asset);
   scene.Add<pk::Collider>(root, pk::Collider{.Mesh = whole, .Shape = pk::ColliderShape::Mesh});
   pk::World world{assets, jobs, {}};
   world.SetScene(std::move(scene));
   world.SetSimulating(true);
   world.Update({}, 1.0f / 60.0f);

   // Both panels are where the model draws them. The mirrored one still faces up, so is hit from
   // above.
   CHECK_THAT(HeightAt(world, 10.0f).value_or(0.0f), WithinAbs(1.0f, 1e-3f));
   CHECK_THAT(HeightAt(world, -10.0f).value_or(0.0f), WithinAbs(2.0f, 1e-3f));
   CHECK_FALSE(HeightAt(world, 0.0f));

   // Compiled again, as a single panel at the origin: the next frame collides with that.
   assets.Add(whole, *FindCollision(model, model.meshes[0].id));
   world.GetCollisionMeshes().InvalidateAssets(std::array{whole});
   world.Update({}, 1.0f / 60.0f);
   CHECK_THAT(HeightAt(world, 0.0f).value_or(-1.0f), WithinAbs(0.0f, 1e-3f));
   CHECK_FALSE(HeightAt(world, 10.0f));
}
