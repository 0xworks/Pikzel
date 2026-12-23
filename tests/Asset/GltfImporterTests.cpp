#include "PikzelAssetPipeline/GltfImporter.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <spdlog/sinks/ringbuffer_sink.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr float s_Tolerance = 1e-5f;

// A small glTF file covering the parts of the importer that need no images:
//  - mesh 0: an indexed triangle with 16-bit indices and explicit normals (pointing +Y,
//    deliberately not the face normal, to show they are read rather than generated) and
//    material 0;
//  - mesh 1: a non-indexed triangle strip of two triangles with no normals and no
//    material, so indices and flat normals must be generated and the strip converted;
//  - node 0 ("Parent") with mesh 0, translated (1, 2, 3), whose child node 1 ("Child")
//    has mesh 1, is translated (10, 0, 0) and scaled 2;
//  - node 2 ("Matrix"), a second root, placed with a matrix rather than separate
//    components;
//  - material 0: a cut-out, double-sided material with a base color factor.
//
// Binary buffer layout (bytes): 0 mesh 0 positions, 36 mesh 0 normals, 72 mesh 0 indices
// (6 bytes, padded to 8), 80 mesh 1 positions.
constexpr std::string_view s_Gltf = R"({
   "asset": {"version": "2.0"},
   "scene": 0,
   "scenes": [{"nodes": [0, 2]}],
   "nodes": [
      {"name": "Parent", "mesh": 0, "translation": [1, 2, 3], "children": [1]},
      {"name": "Child", "mesh": 1, "translation": [10, 0, 0], "scale": [2, 2, 2]},
      {"name": "Matrix", "matrix": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 5, 0, 1]}
   ],
   "meshes": [
      {"name": "Triangle", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2, "material": 0}]},
      {"name": "Strip", "primitives": [{"attributes": {"POSITION": 3}, "mode": 5}]}
   ],
   "materials": [
      {"name": "Leaf", "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.25, 1.0, 1.0], "metallicFactor": 0.0, "roughnessFactor": 0.75}, "alphaMode": "MASK", "alphaCutoff": 0.3, "doubleSided": true}
   ],
   "accessors": [
      {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
      {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
      {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"},
      {"bufferView": 3, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}
   ],
   "bufferViews": [
      {"buffer": 0, "byteOffset": 0, "byteLength": 36},
      {"buffer": 0, "byteOffset": 36, "byteLength": 36},
      {"buffer": 0, "byteOffset": 72, "byteLength": 6},
      {"buffer": 0, "byteOffset": 80, "byteLength": 48}
   ],
   "buffers": [{"uri": "Test.bin", "byteLength": 128}]
})";


std::vector<std::byte>
BuildBuffer() {
   const std::array<float, 9> trianglePositions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
   const std::array<float, 9> triangleNormals = {0, 1, 0, 0, 1, 0, 0, 1, 0};
   const std::array<uint16_t, 4> triangleIndices = {0, 1, 2, 0}; // the last is padding
   const std::array<float, 12> stripPositions = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0};

   std::vector<std::byte> buffer;
   const auto append = [&](const auto& values) {
      const auto bytes = std::as_bytes(std::span(values));
      buffer.insert(buffer.end(), bytes.begin(), bytes.end());
   };
   append(trianglePositions);
   append(triangleNormals);
   append(triangleIndices);
   append(stripPositions);
   return buffer;
}


void
WriteFile(const std::filesystem::path& path, const std::span<const std::byte> data) {
   std::ofstream file(path, std::ios::binary);
   file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}


void
WriteFile(const std::filesystem::path& path, const std::string_view text) {
   WriteFile(path, std::as_bytes(std::span(text)));
}


void
CheckFloat3(const std::array<float, 3>& actual, const float x, const float y, const float z) {
   CHECK_THAT(actual[0], WithinAbs(x, s_Tolerance));
   CHECK_THAT(actual[1], WithinAbs(y, s_Tolerance));
   CHECK_THAT(actual[2], WithinAbs(z, s_Tolerance));
}


void
CheckVector3(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}

}


// The names have characters outside any one Windows code page, which path::string() cannot convert.
// The buffer's name is written in the glTF as it is, in UTF-8.
TEST_CASE("A glTF file whose name is not ASCII is imported", "[asset][gltf]") {
   using Catch::Matchers::ContainsSubstring;
   using Catch::Matchers::MessageMatches;
   const TemporaryDirectory directory("GltfUtf8");
   const std::string stem = "\xE6\xA8\xA1\xE5\x9E\x8B\xD0\x96";
   const auto getPath = [&](const std::string& name) {
      return directory.GetPath() / pk::Filesystem::FromUtf8(name);
   };
   std::string gltf(s_Gltf);
   gltf.replace(gltf.find("Test.bin"), std::string_view("Test.bin").size(), stem + ".bin");
   WriteFile(getPath(stem + ".gltf"), gltf);
   WriteFile(getPath(stem + ".bin"), BuildBuffer());

   CHECK(pk::ImportGltf(getPath(stem + ".gltf")).meshes.size() == 2);

   // Errors name the file too.
   WriteFile(getPath(stem + "2.gltf"), std::string_view("not glTF"));
   CHECK_THROWS_MATCHES(pk::ImportGltf(getPath(stem + "2.gltf")), std::runtime_error, MessageMatches(ContainsSubstring("Failed to load") && ContainsSubstring(stem)));
   CHECK_THROWS_MATCHES(pk::ImportGltf(getPath(stem + "3.gltf")), std::runtime_error, MessageMatches(ContainsSubstring("Failed to read") && ContainsSubstring(stem)));
}


TEST_CASE("glTF meshes, materials and nodes are imported", "[asset][gltf]") {
   const TemporaryDirectory directory("GltfImport");
   WriteFile(directory.GetPath() / "Test.gltf", s_Gltf);
   WriteFile(directory.GetPath() / "Test.bin", BuildBuffer());

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Test.gltf");

   REQUIRE(model.meshes.size() == 2);
   REQUIRE(model.meshes[0].submeshes.size() == 1);
   REQUIRE(model.meshes[1].submeshes.size() == 1);

   SECTION("An indexed triangle keeps its vertices, indices and normals") {
      const pk::SubmeshData& triangle = model.meshes[0].submeshes[0];
      CHECK(triangle.firstIndex == 0);
      CHECK(triangle.indexCount == 3);
      CHECK(triangle.baseVertex == 0);
      CHECK(triangle.vertexCount == 3);
      CHECK(triangle.material == 0u);
      for (uint32_t i = 0; i < 3; ++i) {
         CHECK(model.indices[triangle.firstIndex + i] == i);
         CheckFloat3(model.vertices[triangle.baseVertex + i].normal, 0.0f, 1.0f, 0.0f);
      }
      CheckVector3(triangle.bounds.min, 0.0f, 0.0f, 0.0f);
      CheckVector3(triangle.bounds.max, 1.0f, 1.0f, 0.0f);
   }

   SECTION("A strip without normals becomes a list of flat-shaded triangles") {
      const pk::SubmeshData& strip = model.meshes[1].submeshes[0];
      CHECK(strip.firstIndex == 3);
      CHECK(strip.indexCount == 6);
      CHECK(strip.baseVertex == 3);
      CHECK(strip.vertexCount == 6);
      CHECK_FALSE(strip.material.has_value());

      // Strip vertices 0 1 2 3 make triangles (0 1 2) and (2 1 3): the second has its first
      // two vertices swapped so that both stay counter-clockwise.
      const std::array<std::array<float, 3>, 6> expectedPositions = {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 1, 0}, {1, 0, 0}, {1, 1, 0}}};
      for (uint32_t i = 0; i < 6; ++i) {
         CHECK(model.indices[strip.firstIndex + i] == i);
         const pk::MeshVertex& vertex = model.vertices[strip.baseVertex + i];
         CheckFloat3(vertex.position, expectedPositions[i][0], expectedPositions[i][1], expectedPositions[i][2]);
         // Counter-clockwise in the XY plane, seen from +Z, so the face normal is +Z.
         CheckFloat3(vertex.normal, 0.0f, 0.0f, 1.0f);
      }
   }

   SECTION("Materials become OpenPBR materials, keeping their alpha settings") {
      REQUIRE(model.materials.size() == 1);
      const pk::MaterialData& material = model.materials[0];
      CHECK(material.name == "Leaf");
      CheckFloat3(material.baseColor, 0.5f, 0.25f, 1.0f);
      CHECK(material.geometryOpacity == 1.0f);
      CHECK_THAT(material.baseMetalness, WithinAbs(0.0f, s_Tolerance));
      CHECK_THAT(material.specularRoughness, WithinAbs(0.75f, s_Tolerance));
      // Without the extensions, glTF's dielectric: OpenPBR's default index of refraction and
      // specular, and no emission.
      CHECK(material.specularIor == 1.5f);
      CHECK(material.specularWeight == 1.0f);
      CheckFloat3(material.specularColor, 1.0f, 1.0f, 1.0f);
      CHECK(material.emissionLuminance == 0.0f);
      CheckFloat3(material.emissionColor, 1.0f, 1.0f, 1.0f);
      CHECK(material.baseWeight == 1.0f);
      CHECK(material.baseDiffuseRoughness == 0.0f);
      CHECK(material.alphaMode == pk::AlphaMode::Mask);
      CHECK_THAT(material.alphaCutoff, WithinAbs(0.3f, s_Tolerance));
      CHECK(material.isDoubleSided);
      CHECK_FALSE(material.baseColorImage.has_value());
      CHECK(model.images.empty());
   }

   SECTION("Nodes form a hierarchy, and world transforms compose down it") {
      REQUIRE(model.nodes.size() == 3);
      CHECK(model.rootNodes == std::vector<uint32_t>{0, 2});
      CHECK(model.nodes[0].children == std::vector<uint32_t>{1});
      CHECK(model.nodes[1].parent == 0u);
      CHECK_FALSE(model.nodes[0].parent.has_value());
      CHECK(model.nodes[1].mesh == 1u);
      CHECK_FALSE(model.nodes[2].mesh.has_value());

      const auto world = pk::ComputeWorldTransforms(model);
      REQUIRE(world.size() == 3);
      CheckVector3(world[0].w_axis, 1.0f, 2.0f, 3.0f);
      // The child's own scale does not move its origin, so its world position is just the
      // two translations added.
      CheckVector3(world[1].w_axis, 11.0f, 2.0f, 3.0f);
      CheckVector3(world[1].x_axis, 2.0f, 0.0f, 0.0f);
      // The matrix was split into components on import; its translation survives.
      CheckVector3(world[2].w_axis, 0.0f, 5.0f, 0.0f);

      // A point at the child's local (1, 0, 0) is scaled to 2, then moved by both
      // translations.
      const auto point = rtm::matrix_mul_point3(rtm::vector_set(1.0f, 0.0f, 0.0f), world[1]);
      CheckVector3(point, 13.0f, 2.0f, 3.0f);
   }
}


TEST_CASE("Node rotations turn the way glTF specifies", "[asset][gltf]") {
   // glTF quaternions are (x, y, z, w) and rotate counter-clockwise about their axis when
   // looking down it towards the origin (the right-hand rule). A quarter turn about +X
   // takes +Y to +Z. Node 1 has the same rotation as a matrix, which must agree.
   const TemporaryDirectory directory("GltfRotation");
   WriteFile(directory.GetPath() / "Rotation.gltf", R"({
      "asset": {"version": "2.0"},
      "scenes": [{"nodes": [0, 1]}],
      "nodes": [
         {"rotation": [0.70710678, 0, 0, 0.70710678]},
         {"matrix": [1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1]}
      ]
   })");

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Rotation.gltf");
   const auto world = pk::ComputeWorldTransforms(model);
   REQUIRE(world.size() == 2);
   for (const rtm::matrix3x4f& transform : world) {
      CheckVector3(rtm::matrix_mul_vector3(rtm::vector_set(0.0f, 1.0f, 0.0f), transform), 0.0f, 0.0f, 1.0f);
      CheckVector3(rtm::matrix_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), transform), 0.0f, -1.0f, 0.0f);
   }
}


TEST_CASE("Tangents are generated for normal-mapped primitives that have none", "[asset][gltf]") {
   // Two quads in the XY plane, facing +Z, both with a normal-mapped material and no
   // tangents. The first is textured the usual way: u grows along +X, and v grows down the
   // image, along -Y (glTF puts (0, 0) at the top left). The second has its texture
   // mirrored left to right, so u grows along -X.
   //
   // Expected: the tangent follows u, and w makes the bitangent, cross(normal, tangent) * w,
   // point up the image (+Y) in both cases. So the first gets (1, 0, 0, +1) and the
   // mirrored one (-1, 0, 0, -1).
   //
   // Buffer layout (bytes): 0 positions, 48 normals, 96 texture coordinates, 128 mirrored
   // texture coordinates, 160 indices.
   const std::array<float, 12> positions = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
   const std::array<float, 12> normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
   const std::array<float, 8> uvs = {0, 1, 1, 1, 1, 0, 0, 0};
   const std::array<float, 8> mirroredUvs = {1, 1, 0, 1, 0, 0, 1, 0};
   const std::array<uint32_t, 6> indices = {0, 1, 2, 0, 2, 3};
   std::vector<std::byte> buffer;
   const auto append = [&](const auto& values) {
      const auto bytes = std::as_bytes(std::span(values));
      buffer.insert(buffer.end(), bytes.begin(), bytes.end());
   };
   append(positions);
   append(normals);
   append(uvs);
   append(mirroredUvs);
   append(indices);

   // The normal map is a 1x1 PNG in a data URI. Its contents do not matter here.
   const TemporaryDirectory directory("GltfTangents");
   WriteFile(directory.GetPath() / "Quads.bin", buffer);
   WriteFile(directory.GetPath() / "Quads.gltf", R"({
      "asset": {"version": "2.0"},
      "scenes": [{"nodes": [0]}],
      "nodes": [{"mesh": 0}],
      "meshes": [{"primitives": [
         {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 4, "material": 0},
         {"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 3}, "indices": 4, "material": 0}
      ]}],
      "materials": [{"normalTexture": {"index": 0}}],
      "textures": [{"source": 0}],
      "images": [{"uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="}],
      "accessors": [
         {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
         {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC3"},
         {"bufferView": 2, "componentType": 5126, "count": 4, "type": "VEC2"},
         {"bufferView": 3, "componentType": 5126, "count": 4, "type": "VEC2"},
         {"bufferView": 4, "componentType": 5125, "count": 6, "type": "SCALAR"}
      ],
      "bufferViews": [
         {"buffer": 0, "byteOffset": 0, "byteLength": 48},
         {"buffer": 0, "byteOffset": 48, "byteLength": 48},
         {"buffer": 0, "byteOffset": 96, "byteLength": 32},
         {"buffer": 0, "byteOffset": 128, "byteLength": 32},
         {"buffer": 0, "byteOffset": 160, "byteLength": 24}
      ],
      "buffers": [{"uri": "Quads.bin", "byteLength": 184}]
   })");

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Quads.gltf");
   REQUIRE(model.meshes.size() == 1);
   REQUIRE(model.meshes[0].submeshes.size() == 2);

   const auto checkSubmesh = [&](const pk::SubmeshData& submesh, const float x, const float w) {
      // A flat quad has one tangent frame everywhere, so splitting the corners for
      // MikkTSpace and merging identical ones again gives back the four original vertices.
      CHECK(submesh.vertexCount == 4);
      CHECK(submesh.indexCount == 6);
      for (uint32_t i = 0; i < submesh.vertexCount; ++i) {
         const pk::MeshVertex& vertex = model.vertices[submesh.baseVertex + i];
         CHECK_THAT(vertex.tangent[0], WithinAbs(x, s_Tolerance));
         CHECK_THAT(vertex.tangent[1], WithinAbs(0.0f, s_Tolerance));
         CHECK_THAT(vertex.tangent[2], WithinAbs(0.0f, s_Tolerance));
         CHECK_THAT(vertex.tangent[3], WithinAbs(w, s_Tolerance));
      }
   };

   SECTION("Texture as usual") {
      checkSubmesh(model.meshes[0].submeshes[0], 1.0f, 1.0f);
   }

   SECTION("Texture mirrored") {
      checkSubmesh(model.meshes[0].submeshes[1], -1.0f, -1.0f);
   }
}


TEST_CASE("glTF punctual lights are imported and attached to nodes", "[asset][gltf]") {
   // Light 1 gives no cone angles, so takes glTF's defaults; light 2 has an invalid zero
   // range, which is treated as unlimited.
   const TemporaryDirectory directory("GltfLights");
   WriteFile(directory.GetPath() / "Lights.gltf", R"({
      "asset": {"version": "2.0"},
      "extensionsUsed": ["KHR_lights_punctual"],
      "extensions": {"KHR_lights_punctual": {"lights": [
         {"name": "Sun", "type": "directional", "color": [1, 0.9, 0.8], "intensity": 3},
         {"name": "Torch", "type": "spot", "intensity": 40, "range": 12, "spot": {}},
         {"name": "Bulb", "type": "point", "intensity": 5, "range": 0},
         {"name": "Narrow", "type": "spot", "spot": {"innerConeAngle": 0.1, "outerConeAngle": 0.3}}
      ]}},
      "scenes": [{"nodes": [0, 1, 2]}],
      "nodes": [
         {"name": "SunNode", "extensions": {"KHR_lights_punctual": {"light": 0}}},
         {"name": "Empty"},
         {"name": "TorchNode", "extensions": {"KHR_lights_punctual": {"light": 1}}}
      ]
   })");

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Lights.gltf");

   REQUIRE(model.lights.size() == 4);

   const pk::LightData& sun = model.lights[0];
   CHECK(sun.name == "Sun");
   CHECK(sun.type == pk::LightType::Directional);
   CheckFloat3(sun.color, 1.0f, 0.9f, 0.8f);
   CHECK_THAT(sun.intensity, WithinAbs(3.0f, s_Tolerance));

   const pk::LightData& torch = model.lights[1];
   CHECK(torch.type == pk::LightType::Spot);
   CHECK_THAT(torch.intensity, WithinAbs(40.0f, s_Tolerance));
   REQUIRE(torch.range.has_value());
   CHECK_THAT(*torch.range, WithinAbs(12.0f, s_Tolerance));
   CHECK_THAT(torch.innerConeAngle, WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(torch.outerConeAngle, WithinAbs(std::numbers::pi_v<float> / 4.0f, s_Tolerance));

   const pk::LightData& bulb = model.lights[2];
   CHECK(bulb.type == pk::LightType::Point);
   CHECK_FALSE(bulb.range.has_value());

   const pk::LightData& narrow = model.lights[3];
   CHECK_THAT(narrow.innerConeAngle, WithinAbs(0.1f, s_Tolerance));
   CHECK_THAT(narrow.outerConeAngle, WithinAbs(0.3f, s_Tolerance));

   REQUIRE(model.nodes.size() == 3);
   CHECK(model.nodes[0].light == 0u);
   CHECK_FALSE(model.nodes[1].light.has_value());
   CHECK(model.nodes[2].light == 1u);
}


TEST_CASE("glTF specular weight and color are imported", "[asset][gltf]") {
   // "Cloth" takes its weight and color from one image (a 1x1 PNG), as exporters often
   // write them. "Plain" does not use the extension, so keeps the standard dielectric.
   const TemporaryDirectory directory("GltfSpecular");
   WriteFile(directory.GetPath() / "Specular.gltf", R"({
      "asset": {"version": "2.0"},
      "extensionsUsed": ["KHR_materials_specular"],
      "images": [{"name": "Spec", "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP43+DQAAAGgQJAY6O3bwAAAABJRU5ErkJggg=="}],
      "textures": [{"source": 0}],
      "materials": [
         {"name": "Cloth", "extensions": {"KHR_materials_specular": {
            "specularFactor": 0.5, "specularTexture": {"index": 0},
            "specularColorFactor": [1.0, 0.5, 0.25], "specularColorTexture": {"index": 0}
         }}},
         {"name": "Plain"}
      ]
   })");

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Specular.gltf");

   REQUIRE(model.materials.size() == 2);
   const pk::MaterialData& cloth = model.materials[0];
   CHECK_THAT(cloth.specularWeight, WithinAbs(0.5f, s_Tolerance));
   CheckFloat3(cloth.specularColor, 1.0f, 0.5f, 0.25f);
   CHECK(cloth.specularWeightImage == 0u);
   CHECK(cloth.specularColorImage == 0u);
   // One image serves both, imported once, as sRGB for the color.
   REQUIRE(model.images.size() == 1);
   CHECK(model.images[0].image.colorSpace == pk::ColorSpace::Srgb);

   const pk::MaterialData& plain = model.materials[1];
   CHECK(plain.specularWeight == 1.0f);
   CheckFloat3(plain.specularColor, 1.0f, 1.0f, 1.0f);
   CHECK_FALSE(plain.specularWeightImage.has_value());
   CHECK_FALSE(plain.specularColorImage.has_value());
}


TEST_CASE("glTF index of refraction and emission are converted to OpenPBR", "[asset][gltf]") {
   // "Water" sets its index of refraction. "Lamp" glows orange at twice glTF's usual limit
   // (KHR_materials_emissive_strength). "Screen" has an emissive texture at full strength.
   // "Glossy" has a specular color above 1, which glTF allows and OpenPBR does not.
   const TemporaryDirectory directory("GltfIorEmission");
   WriteFile(directory.GetPath() / "Materials.gltf", R"({
      "asset": {"version": "2.0"},
      "extensionsUsed": ["KHR_materials_ior", "KHR_materials_emissive_strength", "KHR_materials_specular"],
      "images": [{"name": "Glow", "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP43+DQAAAGgQJAY6O3bwAAAABJRU5ErkJggg=="}],
      "textures": [{"source": 0}],
      "materials": [
         {"name": "Water", "extensions": {"KHR_materials_ior": {"ior": 1.33}}},
         {"name": "Lamp", "emissiveFactor": [1.0, 0.5, 0.0], "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 2.0}}},
         {"name": "Screen", "emissiveFactor": [1.0, 1.0, 1.0], "emissiveTexture": {"index": 0}},
         {"name": "Glossy", "extensions": {"KHR_materials_specular": {"specularColorFactor": [2.0, 1.0, 0.5]}}}
      ]
   })");

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Materials.gltf");

   REQUIRE(model.materials.size() == 4);
   CHECK_THAT(model.materials[0].specularIor, WithinAbs(1.33f, s_Tolerance));

   // The color keeps the hue with its largest channel at 1, and the luminance takes the rest,
   // in nits: an emissive value of 1 is GltfEmissionLuminance.
   const pk::MaterialData& lamp = model.materials[1];
   CheckFloat3(lamp.emissionColor, 1.0f, 0.5f, 0.0f);
   CHECK_THAT(lamp.emissionLuminance, WithinRel(2.0f * pk::GltfEmissionLuminance, 1e-6f));
   CHECK_FALSE(lamp.emissionColorImage.has_value());
   // Display white at the default exposure, EV100 15 (see Exposure.h).
   CHECK_THAT(pk::GltfEmissionLuminance, WithinRel(1.2f * std::exp2(15.0f), 1e-6f));

   const pk::MaterialData& screen = model.materials[2];
   CheckFloat3(screen.emissionColor, 1.0f, 1.0f, 1.0f);
   CHECK_THAT(screen.emissionLuminance, WithinRel(pk::GltfEmissionLuminance, 1e-6f));
   CHECK(screen.emissionColorImage == 0u);

   CheckFloat3(model.materials[3].specularColor, 1.0f, 1.0f, 0.5f);
}


TEST_CASE("glTF clearcoat, sheen, anisotropy and iridescence become OpenPBR layers", "[asset][gltf]") {
   // "Varnish" has a clearcoat with textures and a coat normal map. "Velvet" has a reddish
   // sheen. "Brushed" is anisotropic with a texture and a quarter turn. "Bubble" has an
   // iridescent film with a thickness texture. "Plain" uses none of them.
   const TemporaryDirectory directory("GltfLayers");
   WriteFile(directory.GetPath() / "Layers.gltf", R"({
      "asset": {"version": "2.0"},
      "extensionsUsed": ["KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_anisotropy", "KHR_materials_iridescence"],
      "images": [{"name": "Map", "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP43+DQAAAGgQJAY6O3bwAAAABJRU5ErkJggg=="}],
      "textures": [{"source": 0}],
      "materials": [
         {"name": "Varnish", "extensions": {"KHR_materials_clearcoat": {
            "clearcoatFactor": 0.75, "clearcoatTexture": {"index": 0},
            "clearcoatRoughnessFactor": 0.25, "clearcoatRoughnessTexture": {"index": 0},
            "clearcoatNormalTexture": {"index": 0, "scale": 0.5}
         }}},
         {"name": "Velvet", "extensions": {"KHR_materials_sheen": {"sheenColorFactor": [0.5, 0.25, 0.0], "sheenRoughnessFactor": 0.3}}},
         {"name": "Brushed", "pbrMetallicRoughness": {"roughnessFactor": 0.5}, "extensions": {"KHR_materials_anisotropy": {
            "anisotropyStrength": 0.5, "anisotropyRotation": 1.5707963, "anisotropyTexture": {"index": 0}
         }}},
         {"name": "Bubble", "extensions": {"KHR_materials_iridescence": {
            "iridescenceFactor": 0.8, "iridescenceIor": 1.33,
            "iridescenceThicknessMinimum": 200, "iridescenceThicknessMaximum": 600, "iridescenceThicknessTexture": {"index": 0}
         }}},
         {"name": "Plain"}
      ],
      "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "material": 2}]}],
      "buffers": [{"byteLength": 96, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/"}],
      "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 36}, {"buffer": 0, "byteOffset": 72, "byteLength": 24}],
      "accessors": [
         {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
         {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
         {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2"}
      ]
   })");

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Layers.gltf");
   REQUIRE(model.materials.size() == 5);

   // glTF's coat has an index of refraction of 1.5 and does not darken the base.
   const pk::MaterialData& varnish = model.materials[0];
   CHECK_THAT(varnish.coatWeight, WithinAbs(0.75f, s_Tolerance));
   CHECK_THAT(varnish.coatRoughness, WithinAbs(0.25f, s_Tolerance));
   CHECK(varnish.coatIor == 1.5f);
   CHECK(varnish.coatDarkening == 0.0f);
   CheckFloat3(varnish.coatColor, 1.0f, 1.0f, 1.0f);
   CHECK(varnish.coatWeightImage == 0u);
   CHECK(varnish.coatRoughnessImage == 0u);
   CHECK(varnish.coatNormalImage == 0u);
   CHECK_THAT(varnish.coatNormalScale, WithinAbs(0.5f, s_Tolerance));

   // The sheen's strongest channel is the fuzz weight, and its color is scaled to a peak of 1.
   const pk::MaterialData& velvet = model.materials[1];
   CHECK_THAT(velvet.fuzzWeight, WithinAbs(0.5f, s_Tolerance));
   CheckFloat3(velvet.fuzzColor, 1.0f, 0.5f, 0.0f);
   CHECK_THAT(velvet.fuzzRoughness, WithinAbs(0.3f, s_Tolerance));

   // glTF's alphas: along the tangent lerp(0.25, 1, 0.5^2) = 0.4375, across it 0.25. OpenPBR's
   // anisotropy is 1 - 0.25 / 0.4375, and its roughness r has r^4 = (0.4375^2 + 0.25^2) / 2.
   const pk::MaterialData& brushed = model.materials[2];
   CHECK_THAT(brushed.specularRoughnessAnisotropy, WithinAbs(1.0f - 0.25f / 0.4375f, s_Tolerance));
   CHECK_THAT(brushed.specularRoughness, WithinAbs(std::pow(0.5f * (0.4375f * 0.4375f + 0.25f * 0.25f), 0.25f), s_Tolerance));
   CHECK_THAT(brushed.tangentRotation, WithinAbs(1.5707963f, s_Tolerance));
   CHECK(brushed.specularAnisotropyImage == 0u);
   // Anisotropy needs tangents, so they are generated although there is no normal map.
   REQUIRE(model.vertices.size() == 3);
   CHECK(model.vertices[0].tangent[3] != 0.0f);

   // Nanometres become micrometres. The maximum is the thickness without a texture.
   const pk::MaterialData& bubble = model.materials[3];
   CHECK_THAT(bubble.thinFilmWeight, WithinAbs(0.8f, s_Tolerance));
   CHECK_THAT(bubble.thinFilmIor, WithinAbs(1.33f, s_Tolerance));
   CHECK_THAT(bubble.thinFilmThickness, WithinAbs(0.6f, s_Tolerance));
   CHECK_THAT(bubble.thinFilmThicknessMin, WithinAbs(0.2f, s_Tolerance));
   CHECK(bubble.thinFilmThicknessImage == 0u);
   CHECK_FALSE(bubble.thinFilmWeightImage.has_value());

   const pk::MaterialData& plain = model.materials[4];
   CHECK(plain.coatWeight == 0.0f);
   CHECK(plain.fuzzWeight == 0.0f);
   CHECK(plain.specularRoughnessAnisotropy == 0.0f);
   CHECK(plain.thinFilmWeight == 0.0f);
   // Without the extension, the defaults are OpenPBR's: a coat would be darkened.
   CHECK(plain.coatDarkening == 1.0f);
}


TEST_CASE("glTF transmission and volume become OpenPBR transmission", "[asset][gltf]") {
   // "Pane" is transmissive without a volume, with a tinted base color and a weight texture.
   // "Block" has a volume with a thickness texture and absorption. "Flat" has a volume of
   // thickness 0. "Clear" has a volume with glTF's default, infinite, attenuation distance and a
   // tinted base color. "Amber" has absorption and a tinted base color, which OpenPBR cannot both
   // express. "Opaque" uses neither extension.
   const TemporaryDirectory directory("GltfTransmission");
   WriteFile(directory.GetPath() / "Glass.gltf", R"({
      "asset": {"version": "2.0"},
      "extensionsUsed": ["KHR_materials_transmission", "KHR_materials_volume", "KHR_materials_ior"],
      "images": [{"name": "Map", "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP43+DQAAAGgQJAY6O3bwAAAABJRU5ErkJggg=="}],
      "textures": [{"source": 0}],
      "materials": [
         {"name": "Pane", "pbrMetallicRoughness": {"baseColorFactor": [0.5, 1.0, 0.25, 1.0]}, "extensions": {
            "KHR_materials_transmission": {"transmissionFactor": 0.75, "transmissionTexture": {"index": 0}}
         }},
         {"name": "Block", "extensions": {
            "KHR_materials_transmission": {"transmissionFactor": 1.0},
            "KHR_materials_volume": {"thicknessFactor": 0.2, "thicknessTexture": {"index": 0}, "attenuationDistance": 0.05, "attenuationColor": [0.9, 0.5, 0.1]},
            "KHR_materials_ior": {"ior": 1.45}
         }},
         {"name": "Flat", "extensions": {
            "KHR_materials_transmission": {"transmissionFactor": 1.0},
            "KHR_materials_volume": {"thicknessFactor": 0.0, "attenuationDistance": 0.05, "attenuationColor": [0.9, 0.5, 0.1]}
         }},
         {"name": "Clear", "pbrMetallicRoughness": {"baseColorFactor": [0.8, 0.9, 1.0, 1.0]}, "extensions": {
            "KHR_materials_transmission": {"transmissionFactor": 1.0},
            "KHR_materials_volume": {"thicknessFactor": 1.5, "attenuationColor": [0.2, 0.2, 0.2]}
         }},
         {"name": "Amber", "pbrMetallicRoughness": {"baseColorFactor": [1.0, 0.5, 0.5, 1.0]}, "extensions": {
            "KHR_materials_transmission": {"transmissionFactor": 1.0},
            "KHR_materials_volume": {"thicknessFactor": 0.1, "attenuationDistance": 0.02, "attenuationColor": [0.8, 0.6, 0.2]}
         }},
         {"name": "Opaque"}
      ]
   })");

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Glass.gltf");
   REQUIRE(model.materials.size() == 6);

   // Without a volume the surface is thin-walled, and glTF's base color tint becomes
   // transmission_color, since OpenPBR's transmission is not tinted by base_color.
   const pk::MaterialData& pane = model.materials[0];
   CHECK_THAT(pane.transmissionWeight, WithinAbs(0.75f, s_Tolerance));
   CHECK(pane.transmissionWeightImage == 0u);
   CHECK(pane.isThinWalled);
   CheckFloat3(pane.transmissionColor, 0.5f, 1.0f, 0.25f);
   CHECK(pane.transmissionDepth == 0.0f);
   CHECK(pane.transmissionThickness == 0.0f);

   // A volume gives the depth, color and thickness, in metres, and a solid.
   const pk::MaterialData& block = model.materials[1];
   CHECK_FALSE(block.isThinWalled);
   CHECK_THAT(block.transmissionThickness, WithinAbs(0.2f, s_Tolerance));
   CHECK(block.transmissionThicknessImage == 0u);
   CHECK_THAT(block.transmissionDepth, WithinAbs(0.05f, s_Tolerance));
   CheckFloat3(block.transmissionColor, 0.9f, 0.5f, 0.1f);
   CHECK_THAT(block.specularIor, WithinAbs(1.45f, s_Tolerance));

   // A thickness of 0 makes it thin-walled, and its attenuation is then unused.
   const pk::MaterialData& flat = model.materials[2];
   CHECK(flat.isThinWalled);
   CHECK(flat.transmissionDepth == 0.0f);
   CheckFloat3(flat.transmissionColor, 1.0f, 1.0f, 1.0f);

   // An infinite attenuation distance absorbs nothing: a depth of 0, and the base color as a tint.
   const pk::MaterialData& clear = model.materials[3];
   CHECK_FALSE(clear.isThinWalled);
   CHECK(clear.transmissionDepth == 0.0f);
   CheckFloat3(clear.transmissionColor, 0.8f, 0.9f, 1.0f);

   // With both, the absorption is kept, with the base color multiplied in.
   const pk::MaterialData& amber = model.materials[4];
   CHECK_THAT(amber.transmissionDepth, WithinAbs(0.02f, s_Tolerance));
   CheckFloat3(amber.transmissionColor, 0.8f, 0.3f, 0.1f);

   const pk::MaterialData& opaque = model.materials[5];
   CHECK(opaque.transmissionWeight == 0.0f);
   CHECK_FALSE(opaque.isThinWalled);
   CheckFloat3(opaque.transmissionColor, 1.0f, 1.0f, 1.0f);
}


TEST_CASE("glTF emission becomes an OpenPBR color and luminance", "[asset][gltf]") {
   pk::MaterialData material;
   pk::SetGltfEmission(material, {0.0f, 0.0f, 0.0f});
   CHECK(material.emissionLuminance == 0.0f);
   CHECK(material.emissionColor == std::array{1.0f, 1.0f, 1.0f});

   pk::SetGltfEmission(material, {0.25f, 0.5f, 0.125f});
   CHECK(material.emissionColor == std::array{0.5f, 1.0f, 0.25f});
   CHECK(material.emissionLuminance == 0.5f * pk::GltfEmissionLuminance);
}


TEST_CASE("Extensions a file uses but the importer does not support are reported", "[asset][gltf]") {
   // KHR_materials_dispersion is used but not required, so the file imports, without it.
   // KHR_lights_punctual is supported, so it must not be reported.
   const TemporaryDirectory directory("GltfUnsupportedExtension");
   WriteFile(directory.GetPath() / "Glass.gltf", R"({
      "asset": {"version": "2.0"},
      "extensionsUsed": ["KHR_materials_dispersion", "KHR_lights_punctual"],
      "materials": [{"name": "Glass", "extensions": {"KHR_materials_dispersion": {"dispersion": 1.0}}}]
   })");

   // Capture what the importer logs, alongside the usual console output.
   const auto sink = std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(16);
   spdlog::logger& logger = pk::Log::GetCoreLogger();
   logger.sinks().push_back(sink);
   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Glass.gltf");
   logger.sinks().pop_back();

   CHECK(model.materials.size() == 1);
   const std::vector<std::string> messages = sink->last_formatted();
   const auto isWarning = [](const std::string& message) {
      return message.contains("features the importer does not support");
   };
   const auto warning = std::ranges::find_if(messages, isWarning);
   REQUIRE(warning != messages.end());
   CHECK(warning->contains("extension KHR_materials_dispersion"));
   CHECK_FALSE(warning->contains("KHR_lights_punctual"));
}


namespace {

// A leg with a skin: node 0 ("Armature") holds joint node 1 ("Hip", at y = 1), whose child
// node 2 ("Knee") is 0.5 below it, and node 3 ("Leg"), which places mesh 0 with skin 0. The
// skin's joints are the hip and knee, with inverse bind matrices that undo their places.
//
// The triangle's vertices: vertex 0 bound only to the hip, with an unused second joint
// index (1) that has no weight; vertex 1 half to each; vertex 2 to both with weights of 2
// and 2, which the importer normalises.
//
// Its animation, "Bend", turns the knee from no turn to a half turn about z between 0 and 1
// seconds, as a step.
//
// Binary buffer layout (bytes): 0 positions, 36 joints (unsigned bytes), 48 weights, 96
// inverse bind matrices, 224 key times, 232 key rotations.
constexpr std::string_view s_SkinnedGltf = R"({
   "asset": {"version": "2.0"},
   "scene": 0,
   "scenes": [{"nodes": [0]}],
   "nodes": [
      {"name": "Armature", "children": [1, 3]},
      {"name": "Hip", "translation": [0, 1, 0], "children": [2]},
      {"name": "Knee", "translation": [0, -0.5, 0]},
      {"name": "Leg", "mesh": 0, "skin": 0}
   ],
   "skins": [{"name": "LegSkin", "joints": [1, 2], "inverseBindMatrices": 3}],
   "animations": [{
      "name": "Bend",
      "channels": [{"sampler": 0, "target": {"node": 2, "path": "rotation"}}],
      "samplers": [{"input": 4, "output": 5, "interpolation": "STEP"}]
   }],
   "meshes": [{"name": "Leg", "primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2}}]}],
   "accessors": [
      {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
      {"bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4"},
      {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4"},
      {"bufferView": 3, "componentType": 5126, "count": 2, "type": "MAT4"},
      {"bufferView": 4, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
      {"bufferView": 5, "componentType": 5126, "count": 2, "type": "VEC4"}
   ],
   "bufferViews": [
      {"buffer": 0, "byteOffset": 0, "byteLength": 36},
      {"buffer": 0, "byteOffset": 36, "byteLength": 12},
      {"buffer": 0, "byteOffset": 48, "byteLength": 48},
      {"buffer": 0, "byteOffset": 96, "byteLength": 128},
      {"buffer": 0, "byteOffset": 224, "byteLength": 8},
      {"buffer": 0, "byteOffset": 232, "byteLength": 32}
   ],
   "buffers": [{"uri": "Skinned.bin", "byteLength": 264}]
})";


std::vector<std::byte>
BuildSkinnedBuffer(const uint8_t lastJoint) {
   const std::array<float, 9> positions = {0, 1, 0, 1, 0.5f, 0, 0, 0, 0};
   const std::array<uint8_t, 12> joints = {0, 1, 0, 0, 0, 1, 0, 0, lastJoint, 0, 0, 0};
   const std::array<float, 12> weights = {1, 0, 0, 0, 0.5f, 0.5f, 0, 0, 2, 2, 0, 0};
   // Column-major, as glTF stores matrices: the translation is in elements 12 to 14.
   const std::array<float, 32> inverseBindMatrices = {
      1,
      0,
      0,
      0,
      0,
      1,
      0,
      0,
      0,
      0,
      1,
      0,
      0,
      -1,
      0,
      1,
      1,
      0,
      0,
      0,
      0,
      1,
      0,
      0,
      0,
      0,
      1,
      0,
      0,
      -0.5f,
      0,
      1,
   };
   const std::array<float, 2> keyTimes = {0, 1};
   const std::array<float, 8> keyRotations = {0, 0, 0, 1, 0, 0, 1, 0};

   std::vector<std::byte> buffer;
   const auto append = [&](const auto& values) {
      const auto bytes = std::as_bytes(std::span(values));
      buffer.insert(buffer.end(), bytes.begin(), bytes.end());
   };
   append(positions);
   append(joints);
   append(weights);
   append(inverseBindMatrices);
   append(keyTimes);
   append(keyRotations);
   return buffer;
}

}


TEST_CASE("glTF skins are imported with each vertex's joints and weights", "[asset][gltf][animation]") {
   const TemporaryDirectory directory("GltfSkin");
   WriteFile(directory.GetPath() / "Skinned.gltf", s_SkinnedGltf);
   WriteFile(directory.GetPath() / "Skinned.bin", BuildSkinnedBuffer(1));

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Skinned.gltf");

   REQUIRE(model.skins.size() == 1);
   const pk::SkinData& skin = model.skins[0];
   CHECK(skin.name == "LegSkin");
   CHECK(skin.joints == std::vector<uint32_t>{1, 2});
   REQUIRE(skin.inverseBindMatrices.size() == 2);
   // glTF's column-major matrices become the engine's row-vector ones: the translation is the
   // last row.
   CheckVector3(skin.inverseBindMatrices[0].w_axis, 0.0f, -1.0f, 0.0f);
   CheckVector3(skin.inverseBindMatrices[1].w_axis, 0.0f, -0.5f, 0.0f);
   CheckVector3(skin.inverseBindMatrices[1].x_axis, 1.0f, 0.0f, 0.0f);

   REQUIRE(model.nodes.size() == 4);
   CHECK(model.nodes[3].skin == 0u);
   CHECK_FALSE(model.nodes[1].skin);
   REQUIRE(model.meshes.size() == 1);
   CHECK(model.meshes[0].isSkinned);

   // The skin data runs parallel to the vertices, which may have been reordered or
   // duplicated, so each vertex is checked by its position.
   REQUIRE(model.skinVertices.size() == model.vertices.size());
   std::size_t checked = 0;
   for (std::size_t i = 0; i < model.vertices.size(); ++i) {
      const std::array<float, 3>& position = model.vertices[i].position;
      const pk::SkinVertex& skinVertex = model.skinVertices[i];
      if (position[1] == 1.0f) {
         // A joint without weight is cleared to 0, so it refers to nothing in particular.
         CHECK(skinVertex.joints == std::array<uint16_t, 4>{0, 0, 0, 0});
         CHECK(skinVertex.weights == std::array<float, 4>{1.0f, 0.0f, 0.0f, 0.0f});
      } else if (position[1] == 0.5f) {
         CHECK(skinVertex.joints == std::array<uint16_t, 4>{0, 1, 0, 0});
         CHECK_THAT(skinVertex.weights[0], WithinAbs(0.5f, s_Tolerance));
         CHECK_THAT(skinVertex.weights[1], WithinAbs(0.5f, s_Tolerance));
      } else {
         CHECK(skinVertex.joints == std::array<uint16_t, 4>{1, 0, 0, 0});
         CHECK_THAT(skinVertex.weights[0], WithinAbs(0.5f, s_Tolerance));
         CHECK_THAT(skinVertex.weights[1], WithinAbs(0.5f, s_Tolerance));
      }
      ++checked;
   }
   CHECK(checked >= 3);
}


TEST_CASE("glTF animations are imported with their keys as the file stores them", "[asset][gltf][animation]") {
   const TemporaryDirectory directory("GltfAnimation");
   WriteFile(directory.GetPath() / "Skinned.gltf", s_SkinnedGltf);
   WriteFile(directory.GetPath() / "Skinned.bin", BuildSkinnedBuffer(1));

   const pk::ModelData model = pk::ImportGltf(directory.GetPath() / "Skinned.gltf");

   REQUIRE(model.animations.size() == 1);
   const pk::AnimationData& animation = model.animations[0];
   CHECK(animation.name == "Bend");
   REQUIRE(animation.channels.size() == 1);
   const pk::AnimationChannelData& channel = animation.channels[0];
   CHECK(channel.node == 2);
   CHECK(channel.path == pk::AnimationPath::Rotation);
   CHECK(channel.interpolation == pk::AnimationInterpolation::Step);
   CHECK(channel.times == std::vector<float>{0.0f, 1.0f});
   REQUIRE(channel.values.size() == 2);
   CHECK(rtm::vector_get_z(channel.values[1]) == 1.0f);
   CHECK(rtm::vector_get_w(channel.values[1]) == 0.0f);
}


TEST_CASE("A glTF skinned vertex bound to a joint its skin does not have is rejected", "[asset][gltf][animation]") {
   const TemporaryDirectory directory("GltfSkinBadJoint");
   WriteFile(directory.GetPath() / "Skinned.gltf", s_SkinnedGltf);
   WriteFile(directory.GetPath() / "Skinned.bin", BuildSkinnedBuffer(2));
   CHECK_THROWS_AS(pk::ImportGltf(directory.GetPath() / "Skinned.gltf"), std::runtime_error);
}


TEST_CASE("glTF files that cannot be imported throw", "[asset][gltf]") {
   const TemporaryDirectory directory("GltfErrors");

   SECTION("A missing file") {
      CHECK_THROWS_AS(pk::ImportGltf(directory.GetPath() / "Missing.gltf"), std::runtime_error);
   }

   SECTION("A required extension the importer does not support") {
      WriteFile(directory.GetPath() / "Draco.gltf", R"({"asset": {"version": "2.0"}, "extensionsUsed": ["KHR_draco_mesh_compression"], "extensionsRequired": ["KHR_draco_mesh_compression"]})");
      CHECK_THROWS_AS(pk::ImportGltf(directory.GetPath() / "Draco.gltf"), std::runtime_error);
   }

   SECTION("An index beyond the vertices") {
      // Mesh 0's indices go up to 2. Shortening its positions to two vertices makes index 2
      // out of range.
      std::string gltf(s_Gltf);
      const std::string from = R"({"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]})";
      const std::string to = R"({"bufferView": 0, "componentType": 5126, "count": 2, "type": "VEC3", "min": [0, 0, 0], "max": [1, 0, 0]})";
      gltf.replace(gltf.find(from), from.size(), to);
      // The normals must match the position count, so shorten those too.
      const std::string normalsFrom = R"({"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"})";
      const std::string normalsTo = R"({"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"})";
      gltf.replace(gltf.find(normalsFrom), normalsFrom.size(), normalsTo);

      WriteFile(directory.GetPath() / "Test.gltf", gltf);
      WriteFile(directory.GetPath() / "Test.bin", BuildBuffer());
      CHECK_THROWS_AS(pk::ImportGltf(directory.GetPath() / "Test.gltf"), std::runtime_error);
   }
}
