#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/Tangents.h"

#include <rtm/vector4f.h>

#include <cmath>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr float Pi = std::numbers::pi_v<float>;

// How finely curved surfaces are divided: around the axis of every round shape, from pole to pole
// of the sphere (each of the capsule's ends gets half), and around the torus's tube. Enough that
// the outline looks round at the size they are made, without many vertices.
constexpr uint32_t s_Segments = 32;
constexpr uint32_t s_SphereRings = 16;
constexpr uint32_t s_TorusTubeSegments = 16;

// The root the primitives' ids are derived from. It is arbitrary, but must never change: scenes
// that use the primitives store the ids derived from it.
constexpr Guid s_PrimitiveRootId = {.High = 0x8b1f3c0d5e2a4f61, .Low = 0x9d7e2b4c6a8f0e13};

using Vector3 = std::array<float, 3>;


Vector3 Subtract(const Vector3& a, const Vector3& b) {
   return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}


Vector3 Cross(const Vector3& a, const Vector3& b) {
   return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}


float Dot(const Vector3& a, const Vector3& b) {
   return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}


// Collects a mesh's vertices and triangles as a shape is generated.
//
// Triangles are wound by the normals of their vertices rather than by the order they are given in:
// AddTriangle turns each one to face the way its vertices' normals do, which is the outside of the
// shape. The renderer draws counter-clockwise triangles as front faces (glTF's convention), so the
// generators below only have to get the normals right, not the order of every triangle's corners.
struct MeshBuilder {
   std::vector<MeshVertex> vertices;
   std::vector<uint32_t> indices;

   uint32_t AddVertex(const Vector3& position, const Vector3& normal, const std::array<float, 2>& uv) {
      vertices.push_back({.position = position, .normal = normal, .uv = uv});
      return static_cast<uint32_t>(vertices.size() - 1);
   }

   // Adds the triangle, counter-clockwise as seen from the side its vertices' normals face.
   // Triangles with no area, which the grids below make where a row of vertices meets at a point
   // (a sphere's poles, a cone's tip), are left out.
   void AddTriangle(const uint32_t a, uint32_t b, uint32_t c) {
      const Vector3& pa = vertices[a].position;
      const Vector3 faceNormal = Cross(Subtract(vertices[b].position, pa), Subtract(vertices[c].position, pa));
      if (Dot(faceNormal, faceNormal) < 1e-14f) {
         return;
      }
      const Vector3& na = vertices[a].normal;
      const Vector3& nb = vertices[b].normal;
      const Vector3& nc = vertices[c].normal;
      const Vector3 vertexNormal = {na[0] + nb[0] + nc[0], na[1] + nb[1] + nc[1], na[2] + nb[2] + nc[2]};
      if (Dot(faceNormal, vertexNormal) < 0.0f) {
         std::swap(b, c);
      }
      indices.insert(indices.end(), {a, b, c});
   }

   // Adds a quadrilateral as two triangles. The corners go around its edge, in either direction.
   void AddQuad(const uint32_t a, const uint32_t b, const uint32_t c, const uint32_t d) {
      AddTriangle(a, b, c);
      AddTriangle(a, c, d);
   }
};


// A point of a profile: a curve in a plane through the Y axis, which AddRevolution sweeps around
// the axis to make a surface. radius is the distance from the axis; the normal is the surface's,
// in the same plane, as a distance from the axis and a height.
struct ProfilePoint {
   float radius = 0.0f;
   float y = 0.0f;
   float normalRadius = 0.0f;
   float normalY = 0.0f;
};


// Sweeps a profile once around the Y axis: the side of a cylinder or cone, a whole sphere,
// capsule or torus. This is a grid of vertices, s_Segments + 1 around (the first column is
// repeated at the end, with texture u = 1 rather than 0, so the texture wraps once without a
// seam running back across it), by one row per profile point.
//
// Texture v runs along the profile, by distance along it, so that a texture is not stretched where
// points are far apart (along the straight middle of a capsule). The profile should run from top
// to bottom, so that v increases down the surface, as it does down an image.
void AddRevolution(MeshBuilder& mesh, const std::span<const ProfilePoint> profile) {
   std::vector<float> distances(profile.size(), 0.0f);
   for (size_t j = 1; j < profile.size(); ++j) {
      distances[j] = distances[j - 1] + std::hypot(profile[j].radius - profile[j - 1].radius, profile[j].y - profile[j - 1].y);
   }
   const float length = distances.back();

   const auto first = static_cast<uint32_t>(mesh.vertices.size());
   const auto rows = static_cast<uint32_t>(profile.size());
   for (uint32_t i = 0; i <= s_Segments; ++i) {
      // Around the axis from +X towards -Z, which is left to right seen from outside, so that
      // texture u increases to the right.
      const float u = static_cast<float>(i) / static_cast<float>(s_Segments);
      const float cosine = std::cos(2.0f * Pi * u);
      const float sine = -std::sin(2.0f * Pi * u);
      for (uint32_t j = 0; j < rows; ++j) {
         const ProfilePoint& point = profile[j];
         mesh.AddVertex({point.radius * cosine, point.y, point.radius * sine}, {point.normalRadius * cosine, point.normalY, point.normalRadius * sine}, {u, distances[j] / length});
      }
   }
   for (uint32_t i = 0; i < s_Segments; ++i) {
      for (uint32_t j = 0; j + 1 < rows; ++j) {
         const uint32_t a = first + i * rows + j;
         const uint32_t b = a + rows;
         mesh.AddQuad(a, b, b + 1, a + 1);
      }
   }
}


// A flat disc at height y, facing up (normalY = 1) or down (-1): the end of a cylinder or cone.
// It has vertices of its own rather than sharing the side's, because the surface turns sharply at
// the rim and each side needs its own normal there. The texture is laid flat across it.
void AddDisc(MeshBuilder& mesh, const float y, const float radius, const float normalY) {
   const Vector3 normal = {0.0f, normalY, 0.0f};
   const uint32_t centre = mesh.AddVertex({0.0f, y, 0.0f}, normal, {0.5f, 0.5f});
   const auto first = static_cast<uint32_t>(mesh.vertices.size());
   for (uint32_t i = 0; i < s_Segments; ++i) {
      const float angle = 2.0f * Pi * static_cast<float>(i) / static_cast<float>(s_Segments);
      const float x = std::cos(angle);
      const float z = std::sin(angle);
      // Seen from the side it faces, with -Z at the top: the bottom is seen from below, so mirror
      // u to keep the texture the right way round.
      mesh.AddVertex({radius * x, y, radius * z}, normal, {0.5f + 0.5f * x * normalY, 0.5f + 0.5f * z});
   }
   for (uint32_t i = 0; i < s_Segments; ++i) {
      mesh.AddTriangle(centre, first + i, first + (i + 1) % s_Segments);
   }
}


void AddBox(MeshBuilder& mesh) {
   // Each face as its normal and two axes across it, right and up as seen from outside
   // (right x up = normal), which place its corners and lay the texture on it upright.
   struct Face {
      Vector3 normal;
      Vector3 right;
      Vector3 up;
   };
   constexpr std::array<Face, 6> faces = {{
      {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
      {{-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
      {{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
      {{0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
      {{0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
      {{0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
   }};
   const float half = 0.5f * PrimitiveDimensions::BoxSize;
   for (const Face& face : faces) {
      // Bottom-left, bottom-right, top-right, top-left; texture v = 0 is the top of the image.
      constexpr std::array<std::array<float, 2>, 4> corners = {{{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}}};
      std::array<uint32_t, 4> quad;
      for (size_t k = 0; k < 4; ++k) {
         const auto [x, y] = corners[k];
         Vector3 position;
         for (size_t axis = 0; axis < 3; ++axis) {
            position[axis] = half * (face.normal[axis] + x * face.right[axis] + y * face.up[axis]);
         }
         quad[k] = mesh.AddVertex(position, face.normal, {0.5f + 0.5f * x, 0.5f - 0.5f * y});
      }
      mesh.AddQuad(quad[0], quad[1], quad[2], quad[3]);
   }
}


// A point on a circle of the given radius about height centreY, at angle (radians) from the
// equator, up being positive: the profile of a sphere or a capsule's ends. At the poles the sine
// is made exactly zero, so the pole's vertices coincide and the triangles that meet there with no
// area are left out.
ProfilePoint RoundPoint(const float radius, const float centreY, const float latitude, const bool isPole) {
   const float cosine = isPole ? 0.0f : std::cos(latitude);
   const float sine = std::sin(latitude);
   return {.radius = radius * cosine, .y = centreY + radius * sine, .normalRadius = cosine, .normalY = sine};
}


void AddSphere(MeshBuilder& mesh) {
   std::vector<ProfilePoint> profile;
   for (uint32_t j = 0; j <= s_SphereRings; ++j) {
      const float latitude = Pi / 2.0f - Pi * static_cast<float>(j) / static_cast<float>(s_SphereRings);
      profile.push_back(RoundPoint(PrimitiveDimensions::Radius, 0.0f, latitude, j == 0 || j == s_SphereRings));
   }
   AddRevolution(mesh, profile);
}


// A sphere cut at its equator, with the halves moved apart and a cylinder between them. The two
// rows at the equator are the cylinder's ends; with the same normals as the hemispheres', the
// surface is smooth across the joins.
void AddCapsule(MeshBuilder& mesh) {
   const float radius = PrimitiveDimensions::Radius;
   const float halfLength = 0.5f * PrimitiveDimensions::CapsuleHeight - radius;
   const uint32_t endRings = s_SphereRings / 2;
   std::vector<ProfilePoint> profile;
   for (uint32_t j = 0; j <= endRings; ++j) {
      const float latitude = Pi / 2.0f * (1.0f - static_cast<float>(j) / static_cast<float>(endRings));
      profile.push_back(RoundPoint(radius, halfLength, latitude, j == 0));
   }
   for (uint32_t j = 0; j <= endRings; ++j) {
      const float latitude = -Pi / 2.0f * static_cast<float>(j) / static_cast<float>(endRings);
      profile.push_back(RoundPoint(radius, -halfLength, latitude, j == endRings));
   }
   AddRevolution(mesh, profile);
}


void AddCylinder(MeshBuilder& mesh) {
   const float radius = PrimitiveDimensions::Radius;
   const float half = 0.5f * PrimitiveDimensions::CylinderHeight;
   const std::array<ProfilePoint, 2> side = {{{radius, half, 1.0f, 0.0f}, {radius, -half, 1.0f, 0.0f}}};
   AddRevolution(mesh, side);
   AddDisc(mesh, half, radius, 1.0f);
   AddDisc(mesh, -half, radius, -1.0f);
}


// The side is a profile from the tip to the rim of the base. Its normal is the same all the way
// along: at right angles to the slope (radius, -height), which is (height, radius). The tip's
// vertices coincide, one per column, each with its own column's normal, so the side is smooth
// shaded all the way to the tip.
void AddCone(MeshBuilder& mesh) {
   const float radius = PrimitiveDimensions::Radius;
   const float height = PrimitiveDimensions::ConeHeight;
   const float slope = std::hypot(height, radius);
   const float normalRadius = height / slope;
   const float normalY = radius / slope;
   const std::array<ProfilePoint, 2> side = {{{0.0f, 0.5f * height, normalRadius, normalY}, {radius, -0.5f * height, normalRadius, normalY}}};
   AddRevolution(mesh, side);
   AddDisc(mesh, -0.5f * height, radius, -1.0f);
}


// A circle (the tube's cross-section) swept around the Y axis. The profile starts at the top of
// the tube and goes around it outwards and down, so that v increases down the outside.
void AddTorus(MeshBuilder& mesh) {
   std::vector<ProfilePoint> profile;
   for (uint32_t k = 0; k <= s_TorusTubeSegments; ++k) {
      const float angle = Pi / 2.0f - 2.0f * Pi * static_cast<float>(k) / static_cast<float>(s_TorusTubeSegments);
      const float cosine = std::cos(angle);
      const float sine = std::sin(angle);
      profile.push_back({.radius = PrimitiveDimensions::TorusRadius + PrimitiveDimensions::TorusTubeRadius * cosine, .y = PrimitiveDimensions::TorusTubeRadius * sine, .normalRadius = cosine, .normalY = sine});
   }
   AddRevolution(mesh, profile);
}


// One square facing up. It is seen from above with -Z at the top, which is where the texture's top
// goes.
void AddPlane(MeshBuilder& mesh) {
   const float half = 0.5f * PrimitiveDimensions::PlaneSize;
   const Vector3 up = {0.0f, 1.0f, 0.0f};
   const uint32_t a = mesh.AddVertex({-half, 0.0f, half}, up, {0.0f, 1.0f});
   const uint32_t b = mesh.AddVertex({half, 0.0f, half}, up, {1.0f, 1.0f});
   const uint32_t c = mesh.AddVertex({half, 0.0f, -half}, up, {1.0f, 0.0f});
   const uint32_t d = mesh.AddVertex({-half, 0.0f, -half}, up, {0.0f, 0.0f});
   mesh.AddQuad(a, b, c, d);
}


// A wedge in the box's bounds: a box with its top front edge pulled down to the bottom. Five flat
// faces, each with vertices of its own so that each has its own normal: the bottom, the upright
// back, the slope, and a triangle at each side. Each face's texture is laid on it upright as seen
// from outside, as on the box.
void AddRamp(MeshBuilder& mesh) {
   const float h = 0.5f * PrimitiveDimensions::BoxSize;
   const float slopeNormal = std::numbers::sqrt2_v<float> / 2.0f;
   const auto addFace = [&](const Vector3& normal, const std::initializer_list<std::pair<Vector3, std::array<float, 2>>> corners) {
      std::array<uint32_t, 4> face{};
      size_t count = 0;
      for (const auto& [position, uv] : corners) {
         face[count++] = mesh.AddVertex(position, normal, uv);
      }
      if (count == 3) {
         mesh.AddTriangle(face[0], face[1], face[2]);
      } else {
         mesh.AddQuad(face[0], face[1], face[2], face[3]);
      }
   };
   // Bottom, seen from below with +Z at the top.
   addFace({0.0f, -1.0f, 0.0f}, {{{-h, -h, h}, {0.0f, 0.0f}}, {{h, -h, h}, {1.0f, 0.0f}}, {{h, -h, -h}, {1.0f, 1.0f}}, {{-h, -h, -h}, {0.0f, 1.0f}}});
   // Back, seen from -Z, where +X is on the left.
   addFace({0.0f, 0.0f, -1.0f}, {{{h, h, -h}, {0.0f, 0.0f}}, {{-h, h, -h}, {1.0f, 0.0f}}, {{-h, -h, -h}, {1.0f, 1.0f}}, {{h, -h, -h}, {0.0f, 1.0f}}});
   // The slope, from its top edge (v = 0) down to the ground. Its normal is at right angles to the
   // slope's direction down, (0, -1, 1).
   addFace({0.0f, slopeNormal, slopeNormal}, {{{-h, h, -h}, {0.0f, 0.0f}}, {{h, h, -h}, {1.0f, 0.0f}}, {{h, -h, h}, {1.0f, 1.0f}}, {{-h, -h, h}, {0.0f, 1.0f}}});
   // The sides, seen from +X (where -Z is to the right) and from -X (where +Z is).
   addFace({1.0f, 0.0f, 0.0f}, {{{h, h, -h}, {1.0f, 0.0f}}, {{h, -h, -h}, {1.0f, 1.0f}}, {{h, -h, h}, {0.0f, 1.0f}}});
   addFace({-1.0f, 0.0f, 0.0f}, {{{-h, h, -h}, {0.0f, 0.0f}}, {{-h, -h, -h}, {0.0f, 1.0f}}, {{-h, -h, h}, {1.0f, 1.0f}}});
}


BoundingBox ComputeBounds(const std::vector<MeshVertex>& vertices) {
   rtm::vector4f min = rtm::vector_set(INFINITY);
   rtm::vector4f max = rtm::vector_set(-INFINITY);
   for (const MeshVertex& vertex : vertices) {
      const rtm::vector4f position = rtm::vector_set(vertex.position[0], vertex.position[1], vertex.position[2], 0.0f);
      min = rtm::vector_min(min, position);
      max = rtm::vector_max(max, position);
   }
   return {.min = min, .max = max};
}

}


std::string_view GetPrimitiveName(const PrimitiveShape shape) {
   switch (shape) {
      case PrimitiveShape::Box:
         return "Box";
      case PrimitiveShape::Sphere:
         return "Sphere";
      case PrimitiveShape::Capsule:
         return "Capsule";
      case PrimitiveShape::Cylinder:
         return "Cylinder";
      case PrimitiveShape::Cone:
         return "Cone";
      case PrimitiveShape::Torus:
         return "Torus";
      case PrimitiveShape::Plane:
         return "Plane";
      case PrimitiveShape::Ramp:
         return "Ramp";
   }
   return "Primitive";
}


AssetId GetPrimitiveMeshId(const PrimitiveShape shape) {
   return DeriveGuid(s_PrimitiveRootId, std::format("Mesh/{}", GetPrimitiveName(shape)));
}


AssetId GetPrimitiveMaterialId() {
   return DeriveGuid(s_PrimitiveRootId, "Material/Default");
}


std::optional<std::string_view> FindPrimitiveAssetName(const AssetId id) {
   for (const PrimitiveShape shape : AllPrimitiveShapes) {
      if (GetPrimitiveMeshId(shape) == id) {
         return GetPrimitiveName(shape);
      }
   }
   if (GetPrimitiveMaterialId() == id) {
      return "Primitive Material";
   }
   return std::nullopt;
}


MeshAsset CreatePrimitiveMesh(const PrimitiveShape shape) {
   MeshBuilder builder;
   switch (shape) {
      case PrimitiveShape::Box:
         AddBox(builder);
         break;
      case PrimitiveShape::Sphere:
         AddSphere(builder);
         break;
      case PrimitiveShape::Capsule:
         AddCapsule(builder);
         break;
      case PrimitiveShape::Cylinder:
         AddCylinder(builder);
         break;
      case PrimitiveShape::Cone:
         AddCone(builder);
         break;
      case PrimitiveShape::Torus:
         AddTorus(builder);
         break;
      case PrimitiveShape::Plane:
         AddPlane(builder);
         break;
      case PrimitiveShape::Ramp:
         AddRamp(builder);
         break;
   }

   // Tangents come from MikkTSpace, as an imported mesh's do, so that a normal map would decode
   // on a primitive as it was baked.
   std::vector<SkinVertex> noSkin;
   GenerateTangents(builder.vertices, noSkin, builder.indices);

   MeshAsset mesh{.name = std::string(GetPrimitiveName(shape))};
   mesh.bounds = ComputeBounds(builder.vertices);
   mesh.submeshes.push_back({
      .firstIndex = 0,
      .indexCount = static_cast<uint32_t>(builder.indices.size()),
      .baseVertex = 0,
      .vertexCount = static_cast<uint32_t>(builder.vertices.size()),
      .material = GetPrimitiveMaterialId(),
      .bounds = mesh.bounds,
   });
   mesh.vertices = std::move(builder.vertices);
   mesh.indices = std::move(builder.indices);
   return mesh;
}


MaterialAsset CreatePrimitiveMaterial() {
   return {.name = "Primitive Material", .baseColorFactor = {0.8f, 0.8f, 0.8f, 1.0f}, .metallicFactor = 0.0f, .roughnessFactor = 0.6f};
}


void AddPrimitiveAssets(AssetManager& assets) {
   assets.Add(GetPrimitiveMaterialId(), CreatePrimitiveMaterial());
   for (const PrimitiveShape shape : AllPrimitiveShapes) {
      assets.Add(GetPrimitiveMeshId(shape), CreatePrimitiveMesh(shape));
   }
}

}
