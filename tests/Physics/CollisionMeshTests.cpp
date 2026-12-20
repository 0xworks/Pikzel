#include "Pikzel/Physics/CollisionMesh.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_MeshId{.High = 1, .Low = 2};


struct TestMesh {
   std::vector<std::array<float, 3>> positions;
   std::vector<uint32_t> indices;

   // Two triangles facing the side the corners run counter-clockwise seen from. The corners are not
   // shared with other quads, as a renderer's are not.
   void AddQuad(const std::array<float, 3>& a, const std::array<float, 3>& b, const std::array<float, 3>& c, const std::array<float, 3>& d) {
      const auto first = static_cast<uint32_t>(positions.size());
      positions.insert(positions.end(), {a, b, c, d});
      for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
         indices.push_back(first + corner);
      }
   }

   void AddBox(const std::array<float, 3>& lower, const std::array<float, 3>& upper) {
      const auto [x0, y0, z0] = lower;
      const auto [x1, y1, z1] = upper;
      AddQuad({x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1});
      AddQuad({x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0});
      AddQuad({x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1});
      AddQuad({x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0});
      AddQuad({x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0});
      AddQuad({x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1});
   }

   std::shared_ptr<const pk::CollisionMesh> Cook() const {
      return std::make_shared<const pk::CollisionMesh>(pk::CookCollisionMesh(positions, indices));
   }
};


// Two pillars, 1 m square and 2 m tall, with a gap between them from x = -1 to 1. A convex hull
// fills the gap in. The right pillar is taller by a metre, to tell the two apart.
TestMesh
MakePillars() {
   TestMesh mesh;
   mesh.AddBox({-2.0f, 0.0f, -0.5f}, {-1.0f, 2.0f, 0.5f});
   mesh.AddBox({1.0f, 0.0f, -0.5f}, {2.0f, 3.0f, 0.5f});
   return mesh;
}


pk::Entity
AddMeshCollider(PhysicsFixture& fixture, const pk::ColliderShape shape, const rtm::vector4f scale = rtm::vector_set(1.0f)) {
   const pk::Entity entity = fixture.scene.CreateEntity();
   fixture.scene.Get<pk::Transform>(entity).Scale = scale;
   fixture.scene.Add<pk::Collider>(entity, pk::Collider{.Mesh = s_MeshId, .Shape = shape});
   return entity;
}


// The height of whatever a ray cast straight down at (x, 0) hits first, or nothing.
std::optional<float>
HeightAt(const PhysicsFixture& fixture, const float x) {
   const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(rtm::vector_set(x, 10.0f, 0.1f), rtm::vector_set(0.0f, -1.0f, 0.0f), 20.0f);
   return hit ? std::optional(static_cast<float>(rtm::vector_get_y(hit->point))) : std::nullopt;
}

}


TEST_CASE("Cooking a box keeps its triangles, and finds its hull", "[physics][collisionmesh]") {
   TestMesh box;
   box.AddBox({-1.0f, -2.0f, -3.0f}, {1.0f, 2.0f, 3.0f});
   const auto mesh = box.Cook();

   CHECK(mesh->boundsMin == std::array{-1.0f, -2.0f, -3.0f});
   CHECK(mesh->boundsMax == std::array{1.0f, 2.0f, 3.0f});
   CHECK(pk::GetTriangleCount(*mesh) == 12);

   // The hull has a box's edges. The triangles have those and a diagonal across each face, each
   // once: so the corners the faces did not share were joined.
   std::vector<pk::CollisionMeshEdge> hullEdges;
   pk::ListHullEdges(*mesh, hullEdges);
   CHECK(hullEdges.size() == 12);
   std::vector<pk::CollisionMeshEdge> triangleEdges;
   pk::ListTriangleEdges(*mesh, triangleEdges);
   CHECK(triangleEdges.size() == 18);
}


TEST_CASE("A detailed model's hull is simplified to fit, and stays close to it", "[physics][collisionmesh]") {
   // A sphere of 32 by 64 quads, far more vertices than a hull may have.
   constexpr int rings = 32;
   constexpr int segments = 64;
   const auto point = [](const int ring, const int segment) {
      const float polar = std::numbers::pi_v<float> * static_cast<float>(ring) / rings;
      const float around = 2.0f * std::numbers::pi_v<float> * static_cast<float>(segment) / segments;
      return std::array{std::sin(polar) * std::cos(around), std::cos(polar), std::sin(polar) * std::sin(around)};
   };
   TestMesh sphere;
   for (int ring = 0; ring < rings; ++ring) {
      for (int segment = 0; segment < segments; ++segment) {
         sphere.AddQuad(point(ring, segment), point(ring, segment + 1), point(ring + 1, segment + 1), point(ring + 1, segment));
      }
   }
   const auto mesh = sphere.Cook();
   REQUIRE_FALSE(mesh->hull.empty());

   PhysicsFixture fixture;
   fixture.physics.SetCollisionMesh(s_MeshId, mesh);
   AddMeshCollider(fixture, pk::ColliderShape::ConvexHull);
   fixture.physics.Update(fixture.scene, 0.0f);
   CHECK_THAT(HeightAt(fixture, 0.0f).value_or(0.0f), WithinAbs(1.0f, 0.15f));
}


TEST_CASE("A flat model has triangles but no hull, and one too small to matter has neither", "[physics][collisionmesh]") {
   TestMesh plane;
   plane.AddQuad({-1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, -1.0f});
   const auto flat = plane.Cook();
   CHECK(flat->hull.empty());
   CHECK(pk::GetTriangleCount(*flat) == 2);

   const pk::CollisionMesh line = pk::CookCollisionMesh(std::vector<std::array<float, 3>>{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {2.0f, 0.0f, 0.0f}}, std::vector<uint32_t>{0, 1, 2});
   CHECK(line.hull.empty());
   CHECK(line.triangles.empty());
   CHECK(pk::CookCollisionMesh({}, {}).triangles.empty());
}


TEST_CASE("A damaged collision mesh is rejected", "[physics][collisionmesh]") {
   pk::CollisionMesh mesh = *MakePillars().Cook();
   CHECK_NOTHROW(pk::CheckCollisionMesh(mesh));

   SECTION("Cut short") {
      mesh.triangles.resize(mesh.triangles.size() - 8);
      CHECK_THROWS_AS(pk::CheckCollisionMesh(mesh), std::runtime_error);
   }
   SECTION("Shorter than its header") {
      mesh.hull.resize(4);
      CHECK_THROWS_AS(pk::CheckCollisionMesh(mesh), std::runtime_error);
   }
   SECTION("Cooked by another version") {
      mesh.hull[0] ^= std::byte{1};
      CHECK_THROWS_AS(pk::CheckCollisionMesh(mesh), std::runtime_error);
   }
}


TEST_CASE("A mesh collider has the model's hollows, and a convex hull fills them in", "[physics][collisionmesh]") {
   PhysicsFixture fixture;
   fixture.physics.SetCollisionMesh(s_MeshId, MakePillars().Cook());

   SECTION("Mesh") {
      AddMeshCollider(fixture, pk::ColliderShape::Mesh);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, -1.5f).value_or(0.0f), WithinAbs(2.0f, 1e-3f));
      CHECK_THAT(HeightAt(fixture, 1.5f).value_or(0.0f), WithinAbs(3.0f, 1e-3f));
      CHECK_FALSE(HeightAt(fixture, 0.0f));
   }
   SECTION("Convex hull") {
      AddMeshCollider(fixture, pk::ColliderShape::ConvexHull);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, 1.5f).value_or(0.0f), WithinAbs(3.0f, 1e-3f));
      // Halfway up the slope from the top of one pillar, at x = -2, to the other's, at x = 1.
      CHECK_THAT(HeightAt(fixture, -0.5f).value_or(0.0f), WithinAbs(2.5f, 1e-2f));
   }
}


TEST_CASE("Collision meshes scale along each axis, and are mirrored", "[physics][collisionmesh]") {
   for (const pk::ColliderShape shape : {pk::ColliderShape::Mesh, pk::ColliderShape::ConvexHull}) {
      PhysicsFixture fixture;
      fixture.physics.SetCollisionMesh(s_MeshId, MakePillars().Cook());
      // Twice as tall, with the taller pillar now on the left.
      AddMeshCollider(fixture, shape, rtm::vector_set(-1.0f, 2.0f, 1.0f));
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, -1.5f).value_or(0.0f), WithinAbs(6.0f, 1e-2f));
   }
}


TEST_CASE("Bodies rest on a mesh, and a convex hull falls and rests on the ground", "[physics][collisionmesh]") {
   PhysicsFixture fixture;

   SECTION("A box on a static mesh") {
      fixture.physics.SetCollisionMesh(s_MeshId, MakePillars().Cook());
      AddMeshCollider(fixture, pk::ColliderShape::Mesh);
      const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(-1.5f, 3.0f, 0.0f), 0.25f);
      fixture.Simulate(2.0f);
      CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(box)), WithinAbs(2.25f, 0.02f));
   }
   SECTION("A dynamic hull, and a mesh that moves, which collides as its hull") {
      fixture.AddGround();
      TestMesh box;
      box.AddBox({-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f});
      fixture.physics.SetCollisionMesh(s_MeshId, box.Cook());
      for (const pk::ColliderShape shape : {pk::ColliderShape::ConvexHull, pk::ColliderShape::Mesh}) {
         const pk::Entity entity = AddMeshCollider(fixture, shape);
         fixture.scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(shape == pk::ColliderShape::Mesh ? 5.0f : 0.0f, 2.0f, 0.0f);
         fixture.scene.Add<pk::RigidBody>(entity);
         fixture.Simulate(2.0f);
         CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(entity)), WithinAbs(0.5f, 0.02f));
         // A cubic metre of water.
         CHECK_THAT(fixture.physics.GetMass(entity), WithinAbs(1000.0f, 1.0f));
      }
   }
}


TEST_CASE("A collider is rebuilt when its collision mesh is replaced, and has no shape without one", "[physics][collisionmesh]") {
   PhysicsFixture fixture;
   AddMeshCollider(fixture, pk::ColliderShape::Mesh);
   fixture.physics.Update(fixture.scene, 0.0f);
   CHECK_FALSE(HeightAt(fixture, 1.5f));

   fixture.physics.SetCollisionMesh(s_MeshId, MakePillars().Cook());
   fixture.physics.Update(fixture.scene, 0.0f);
   CHECK_THAT(HeightAt(fixture, 1.5f).value_or(0.0f), WithinAbs(3.0f, 1e-3f));

   // The world keeps the old mesh alive until the body using it has gone.
   TestMesh box;
   box.AddBox({1.0f, 0.0f, -0.5f}, {2.0f, 1.0f, 0.5f});
   fixture.physics.SetCollisionMesh(s_MeshId, box.Cook());
   CHECK_THAT(HeightAt(fixture, 1.5f).value_or(0.0f), WithinAbs(3.0f, 1e-3f));
   fixture.physics.Update(fixture.scene, 0.0f);
   CHECK_THAT(HeightAt(fixture, 1.5f).value_or(0.0f), WithinAbs(1.0f, 1e-3f));
}
