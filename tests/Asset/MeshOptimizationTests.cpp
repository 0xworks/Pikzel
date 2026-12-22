#include "PikzelAssetPipeline/MeshOptimization.h"
#include "Pikzel/Core/Guid.h"

#include <catch2/catch_test_macros.hpp>
#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <span>
#include <vector>

namespace pk = Pikzel;

namespace {

using Triangle = std::array<std::array<float, 3>, 3>;


// The triangles of a submesh, by the positions of their corners, in the order stored. Each starts
// from its least corner, which keeps its winding but not which corner came first: that
// means nothing, and optimising may change it.
std::vector<Triangle>
GetTriangles(const pk::MeshAsset& mesh, const pk::MeshSubmesh& submesh) {
   std::vector<Triangle> triangles;
   for (uint32_t i = 0; i < submesh.indexCount; i += 3) {
      Triangle triangle;
      for (uint32_t corner = 0; corner < 3; ++corner) {
         const uint32_t index = mesh.indices[submesh.firstIndex + i + corner];
         REQUIRE(index < submesh.vertexCount);
         triangle[corner] = mesh.vertices[submesh.baseVertex + index].position;
      }
      std::ranges::rotate(triangle, std::ranges::min_element(triangle));
      triangles.push_back(triangle);
   }
   return triangles;
}


// Adds a submesh that is a flat grid of size x size quads at height z, as a careless exporter
// might write it: no vertex shared between triangles, and the triangles in random order.
void
AddGrid(pk::MeshAsset& mesh, const uint32_t size, const float z, const std::optional<pk::AssetId> material) {
   std::vector<std::array<std::array<uint32_t, 2>, 3>> triangles;
   for (uint32_t y = 0; y < size; ++y) {
      for (uint32_t x = 0; x < size; ++x) {
         triangles.push_back({{{x, y}, {x + 1, y}, {x + 1, y + 1}}});
         triangles.push_back({{{x, y}, {x + 1, y + 1}, {x, y + 1}}});
      }
   }
   std::mt19937 random(1);
   std::ranges::shuffle(triangles, random);

   pk::MeshSubmesh submesh{
      .firstIndex = static_cast<uint32_t>(mesh.indices.size()),
      .baseVertex = static_cast<uint32_t>(mesh.vertices.size()),
      .material = material,
   };
   for (const auto& triangle : triangles) {
      for (const auto& [x, y] : triangle) {
         mesh.indices.push_back(submesh.vertexCount++);
         mesh.vertices.push_back({.position = {static_cast<float>(x), static_cast<float>(y), z}, .normal = {0.0f, 0.0f, 1.0f}});
      }
   }
   submesh.indexCount = submesh.vertexCount;
   mesh.submeshes.push_back(submesh);
}


// Vertices transformed per triangle, on a typical GPU's vertex cache.
float
GetCacheMissRatio(const pk::MeshAsset& mesh, const pk::MeshSubmesh& submesh) {
   return meshopt_analyzeVertexCache(mesh.indices.data() + submesh.firstIndex, submesh.indexCount, submesh.vertexCount, 16, 0, 0).acmr;
}

}


TEST_CASE("Optimising a mesh keeps its triangles and makes them cheaper to draw", "[asset][mesh]") {
   constexpr uint32_t size = 32;
   pk::MeshAsset mesh;
   AddGrid(mesh, size, 0.0f, std::nullopt);
   AddGrid(mesh, size, 5.0f, std::nullopt);
   const pk::MeshAsset original = mesh;
   REQUIRE(GetCacheMissRatio(original, original.submeshes[0]) == 3.0f);

   pk::OptimizeMesh(mesh, {});

   REQUIRE(mesh.submeshes.size() == 2);
   CHECK(mesh.vertices.size() == 2 * (size + 1) * (size + 1));
   CHECK(mesh.submeshes[1].baseVertex == mesh.submeshes[0].vertexCount);
   for (std::size_t i = 0; i < 2; ++i) {
      const pk::MeshSubmesh& submesh = mesh.submeshes[i];
      CHECK(submesh.firstIndex == original.submeshes[i].firstIndex);
      CHECK(submesh.indexCount == original.submeshes[i].indexCount);
      CHECK(submesh.vertexCount == (size + 1) * (size + 1));
      CHECK(GetCacheMissRatio(mesh, submesh) < 0.9f);

      std::vector<Triangle> before = GetTriangles(original, original.submeshes[i]);
      std::vector<Triangle> after = GetTriangles(mesh, submesh);
      std::ranges::sort(before);
      std::ranges::sort(after);
      CHECK(before == after);

      // Vertices are stored in the order they are first used.
      uint32_t usedCount = 0;
      bool isInOrder = true;
      for (const uint32_t index : std::span(mesh.indices).subspan(submesh.firstIndex, submesh.indexCount)) {
         isInOrder = isInOrder && index <= usedCount;
         usedCount = std::max(usedCount, index + 1);
      }
      CHECK(isInOrder);
   }
}


TEST_CASE("Optimising a mesh keeps the order of blended triangles", "[asset][mesh]") {
   const pk::AssetId glass = pk::GenerateGuid();
   pk::MeshAsset mesh;
   AddGrid(mesh, 8, 0.0f, glass);
   const pk::MeshAsset original = mesh;

   pk::OptimizeMesh(mesh, std::array{glass});

   CHECK(GetTriangles(mesh, mesh.submeshes[0]) == GetTriangles(original, original.submeshes[0]));
   // Identical vertices are merged all the same.
   CHECK(mesh.vertices.size() == 9 * 9);
}


TEST_CASE("Optimising a skinned mesh keeps each vertex with its skinning", "[asset][mesh]") {
   pk::MeshAsset mesh;
   AddGrid(mesh, 8, 0.0f, std::nullopt);
   mesh.skin.emplace();
   // Bound by position, but for one vertex: it can no longer merge with those it coincides with.
   const auto getJoint = [](const pk::MeshVertex& vertex) {
      return static_cast<uint16_t>(vertex.position[0] + vertex.position[1] * 100.0f);
   };
   for (const pk::MeshVertex& vertex : mesh.vertices) {
      mesh.skin->vertices.push_back({.joints = {getJoint(vertex)}, .weights = {1.0f}});
   }
   const auto center = std::ranges::find(mesh.vertices, std::array{4.0f, 4.0f, 0.0f}, &pk::MeshVertex::position);
   REQUIRE(center != mesh.vertices.end());
   mesh.skin->vertices[center - mesh.vertices.begin()].joints[0] = 9999;
   // A vertex no triangle uses.
   mesh.vertices.push_back({.position = {50.0f, 0.0f, 0.0f}});
   mesh.skin->vertices.push_back({});
   ++mesh.submeshes[0].vertexCount;

   pk::OptimizeMesh(mesh, {});

   CHECK(mesh.vertices.size() == 9 * 9 + 1);
   REQUIRE(mesh.skin->vertices.size() == mesh.vertices.size());
   uint32_t oddCount = 0;
   for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
      const uint16_t joint = mesh.skin->vertices[i].joints[0];
      if (joint == 9999) {
         ++oddCount;
         CHECK(mesh.vertices[i].position == std::array{4.0f, 4.0f, 0.0f});
      } else {
         CHECK(joint == getJoint(mesh.vertices[i]));
      }
   }
   CHECK(oddCount == 1);
}


TEST_CASE("Levels of detail are simpler, within their error, and leave the mesh as it was", "[asset][mesh]") {
   // A gently rolling surface, 32 m across and up to 0.5 m high.
   constexpr uint32_t size = 32;
   pk::MeshAsset mesh;
   AddGrid(mesh, size, 0.0f, std::nullopt);
   for (pk::MeshVertex& vertex : mesh.vertices) {
      vertex.position[2] = 0.25f * std::sin(0.3f * vertex.position[0]) + 0.25f * std::cos(0.2f * vertex.position[1]);
   }
   pk::OptimizeMesh(mesh, {});
   const pk::MeshAsset original = mesh;

   pk::AddLevelsOfDetail(mesh, {});

   CHECK(mesh.vertices.size() == original.vertices.size());
   CHECK(std::ranges::equal(std::span(mesh.indices).first(original.indices.size()), original.indices));
   const pk::MeshSubmesh& submesh = mesh.submeshes[0];
   CHECK(submesh.indexCount == original.submeshes[0].indexCount);
   for (const std::vector<pk::MeshLod>* lods : {&submesh.lods, &submesh.shadowLods}) {
      REQUIRE(lods->size() >= 2);
      uint32_t previousCount = submesh.indexCount;
      float previousError = 0.0f;
      for (const pk::MeshLod& lod : *lods) {
         CHECK(lod.indexCount > 0);
         CHECK(lod.indexCount % 3 == 0);
         CHECK(lod.indexCount < previousCount);
         CHECK(lod.error > previousError);
         REQUIRE(lod.firstIndex + lod.indexCount <= mesh.indices.size());
         bool areIndicesValid = true;
         for (const uint32_t index : std::span(mesh.indices).subspan(lod.firstIndex, lod.indexCount)) {
            areIndicesValid = areIndicesValid && index < submesh.vertexCount;
         }
         CHECK(areIndicesValid);
         previousCount = lod.indexCount;
         previousError = lod.error;
      }
      // 4% of 32 m is more than the height of the surface, so little of it is left.
      CHECK(lods->back().indexCount < submesh.indexCount / 20);
   }
}


TEST_CASE("Skinned, blended and small submeshes have no levels of detail", "[asset][mesh]") {
   const pk::AssetId glass = pk::GenerateGuid();
   pk::MeshAsset mesh;
   AddGrid(mesh, 16, 0.0f, glass);
   AddGrid(mesh, 2, 0.0f, std::nullopt);
   AddGrid(mesh, 16, 0.0f, std::nullopt);
   SECTION("blended and small") {
      pk::AddLevelsOfDetail(mesh, std::array{glass});
      CHECK(mesh.submeshes[0].lods.empty());
      CHECK(mesh.submeshes[0].shadowLods.empty());
      CHECK(mesh.submeshes[1].lods.empty());
      CHECK_FALSE(mesh.submeshes[2].lods.empty());
   }
   SECTION("skinned") {
      mesh.skin.emplace();
      mesh.skin->vertices.resize(mesh.vertices.size());
      pk::AddLevelsOfDetail(mesh, {});
      CHECK(mesh.submeshes[2].lods.empty());
      CHECK(mesh.submeshes[2].shadowLods.empty());
   }
}


TEST_CASE("Optimising copes with empty meshes and submeshes", "[asset][mesh]") {
   pk::MeshAsset empty;
   pk::OptimizeMesh(empty, {});
   CHECK(empty.vertices.empty());

   pk::MeshAsset mesh;
   mesh.submeshes.emplace_back();
   AddGrid(mesh, 2, 0.0f, std::nullopt);
   pk::OptimizeMesh(mesh, {});
   CHECK(mesh.submeshes[0].vertexCount == 0);
   CHECK(mesh.submeshes[1].vertexCount == 9);
}
