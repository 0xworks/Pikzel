#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <string>
#include <unordered_set>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

using Vector3 = std::array<float, 3>;

Vector3
Subtract(const Vector3& a, const Vector3& b) {
   return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}


Vector3
Cross(const Vector3& a, const Vector3& b) {
   return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}


float
Dot(const Vector3& a, const Vector3& b) {
   return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}


// The bounds each primitive should have, as half sizes along X, Y and Z.
Vector3
ExpectedHalfSize(const pk::PrimitiveShape shape) {
   using Size = pk::PrimitiveDimensions;
   switch (shape) {
      case pk::PrimitiveShape::Box:
      case pk::PrimitiveShape::Ramp:
         return {0.5f, 0.5f, 0.5f};
      case pk::PrimitiveShape::Sphere:
         return {Size::Radius, Size::Radius, Size::Radius};
      case pk::PrimitiveShape::Capsule:
         return {Size::Radius, 0.5f * Size::CapsuleHeight, Size::Radius};
      case pk::PrimitiveShape::Cylinder:
         return {Size::Radius, 0.5f * Size::CylinderHeight, Size::Radius};
      case pk::PrimitiveShape::Cone:
         return {Size::Radius, 0.5f * Size::ConeHeight, Size::Radius};
      case pk::PrimitiveShape::Torus:
         return {Size::TorusRadius + Size::TorusTubeRadius, Size::TorusTubeRadius, Size::TorusRadius + Size::TorusTubeRadius};
      case pk::PrimitiveShape::Plane:
         return {0.5f * Size::PlaneSize, 0.0f, 0.5f * Size::PlaneSize};
   }
   return {};
}

}


TEST_CASE("Primitive meshes are valid, sized and face outwards", "[asset][primitive]") {
   const pk::PrimitiveShape shape = GENERATE(Catch::Generators::from_range(pk::AllPrimitiveShapes));
   INFO(std::string(pk::GetPrimitiveName(shape)));
   const pk::MeshAsset mesh = pk::CreatePrimitiveMesh(shape);

   REQUIRE_FALSE(mesh.vertices.empty());
   REQUIRE(mesh.indices.size() % 3 == 0);
   REQUIRE(mesh.submeshes.size() == 1);
   CHECK(mesh.submeshes[0].indexCount == mesh.indices.size());
   CHECK(mesh.submeshes[0].vertexCount == mesh.vertices.size());
   CHECK(mesh.submeshes[0].material == pk::GetPrimitiveMaterialId());
   CHECK_FALSE(mesh.skin);

   for (const uint32_t index : mesh.indices) {
      REQUIRE(index < mesh.vertices.size());
   }

   for (const pk::MeshVertex& vertex : mesh.vertices) {
      REQUIRE_THAT(std::sqrt(Dot(vertex.normal, vertex.normal)), WithinAbs(1.0f, 1e-4f));
      const Vector3 tangent = {vertex.tangent[0], vertex.tangent[1], vertex.tangent[2]};
      CHECK_THAT(std::abs(vertex.tangent[3]), WithinAbs(1.0f, 1e-6f));
      CHECK_THAT(Dot(tangent, vertex.normal), WithinAbs(0.0f, 1e-3f));
   }

   // Every triangle is wound counter-clockwise seen from outside, the way its vertices' normals
   // face, and has some area.
   for (size_t i = 0; i < mesh.indices.size(); i += 3) {
      const pk::MeshVertex& a = mesh.vertices[mesh.indices[i]];
      const pk::MeshVertex& b = mesh.vertices[mesh.indices[i + 1]];
      const pk::MeshVertex& c = mesh.vertices[mesh.indices[i + 2]];
      const Vector3 faceNormal = Cross(Subtract(b.position, a.position), Subtract(c.position, a.position));
      REQUIRE(Dot(faceNormal, faceNormal) > 0.0f);
      const Vector3 vertexNormal = {a.normal[0] + b.normal[0] + c.normal[0], a.normal[1] + b.normal[1] + c.normal[1], a.normal[2] + b.normal[2] + c.normal[2]};
      REQUIRE(Dot(faceNormal, vertexNormal) > 0.0f);
   }

   const Vector3 half = ExpectedHalfSize(shape);
   CHECK_THAT(rtm::vector_get_x(mesh.bounds.max), WithinAbs(half[0], 1e-4f));
   CHECK_THAT(rtm::vector_get_y(mesh.bounds.max), WithinAbs(half[1], 1e-4f));
   CHECK_THAT(rtm::vector_get_z(mesh.bounds.max), WithinAbs(half[2], 1e-4f));
   CHECK_THAT(rtm::vector_get_x(mesh.bounds.min), WithinAbs(-half[0], 1e-4f));
   CHECK_THAT(rtm::vector_get_y(mesh.bounds.min), WithinAbs(-half[1], 1e-4f));
   CHECK_THAT(rtm::vector_get_z(mesh.bounds.min), WithinAbs(-half[2], 1e-4f));
}


TEST_CASE("Primitive assets have fixed, distinct ids", "[asset][primitive]") {
   std::unordered_set<pk::AssetId> ids = {pk::GetPrimitiveMaterialId()};
   for (const pk::PrimitiveShape shape : pk::AllPrimitiveShapes) {
      const pk::AssetId id = pk::GetPrimitiveMeshId(shape);
      CHECK_FALSE(id.IsNull());
      CHECK(id == pk::GetPrimitiveMeshId(shape));
      CHECK(ids.insert(id).second);
      CHECK(pk::FindPrimitiveAssetName(id) == pk::GetPrimitiveName(shape));
   }
   CHECK(pk::FindPrimitiveAssetName(pk::GetPrimitiveMaterialId()));
   CHECK_FALSE(pk::FindPrimitiveAssetName(pk::AssetId{.High = 1, .Low = 2}));
}


TEST_CASE("Primitive assets load from an asset manager once added", "[asset][primitive]") {
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   pk::AddPrimitiveAssets(assets);

   const pk::AssetHandle<pk::MeshAsset> torus = assets.Load<pk::MeshAsset>(pk::GetPrimitiveMeshId(pk::PrimitiveShape::Torus));
   CHECK(torus.Wait().name == "Torus");
   const pk::AssetHandle<pk::MaterialAsset> material = assets.Load<pk::MaterialAsset>(pk::GetPrimitiveMaterialId());
   CHECK(material.Wait().baseMetalness == 0.0f);
}


// A sphere, capsule, cylinder, cone or torus repeats a column (and the torus a row) of vertices
// where its texture wraps. Each twin must have the same tangent as the other, or an anisotropic
// highlight, which follows the tangent, breaks along the seam.
TEST_CASE("Primitive meshes have the same tangents on both sides of a texture seam", "[asset][primitive]") {
   const pk::PrimitiveShape shape = GENERATE(pk::PrimitiveShape::Sphere, pk::PrimitiveShape::Capsule, pk::PrimitiveShape::Cylinder, pk::PrimitiveShape::Cone, pk::PrimitiveShape::Torus);
   INFO(std::string(pk::GetPrimitiveName(shape)));
   const pk::MeshAsset mesh = pk::CreatePrimitiveMesh(shape);

   int twinCount = 0;
   for (size_t a = 0; a < mesh.vertices.size(); ++a) {
      for (size_t b = a + 1; b < mesh.vertices.size(); ++b) {
         const pk::MeshVertex& first = mesh.vertices[a];
         const pk::MeshVertex& second = mesh.vertices[b];
         if (first.position != second.position || first.normal != second.normal || first.uv == second.uv) {
            continue;
         }
         // Twins across a seam, rather than the many vertices that meet at a pole: their texture
         // coordinates differ by one whole wrap in u or in v.
         const bool isUSeam = std::abs(std::abs(first.uv[0] - second.uv[0]) - 1.0f) < 1e-5f && first.uv[1] == second.uv[1];
         const bool isVSeam = std::abs(std::abs(first.uv[1] - second.uv[1]) - 1.0f) < 1e-5f && first.uv[0] == second.uv[0];
         if (!isUSeam && !isVSeam) {
            continue;
         }
         ++twinCount;
         for (int i = 0; i < 4; ++i) {
            CHECK_THAT(first.tangent[i], WithinAbs(second.tangent[i], 1e-5));
         }
      }
   }
   CHECK(twinCount > 0);
}
