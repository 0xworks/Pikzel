#include "Pikzel/Asset/AssetFile.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

const pk::AssetId s_Id{.High = 0xaaaa, .Low = 0xbbbb};
const pk::AssetId s_OtherId{.High = 0xcccc, .Low = 0xdddd};


pk::MeshAsset
MakeMesh() {
   pk::MeshAsset mesh;
   mesh.name = "Quad";
   for (int i = 0; i < 4; ++i) {
      mesh.vertices.push_back({.position = {float(i), 0.0f, 0.0f}, .normal = {0.0f, 1.0f, 0.0f}, .uv = {0.5f, 0.25f}, .tangent = {1.0f, 0.0f, 0.0f, -1.0f}});
   }
   // The last triangle is a level of detail of the first submesh.
   mesh.indices = {0, 1, 2, 0, 2, 3, 1, 2, 3};
   mesh.submeshes.push_back({.firstIndex = 0, .indexCount = 3, .baseVertex = 0, .vertexCount = 4, .material = s_OtherId, .bounds = {rtm::vector_set(0.0f), rtm::vector_set(3.0f, 0.0f, 0.0f)}});
   mesh.submeshes.push_back({.firstIndex = 3, .indexCount = 3, .baseVertex = 0, .vertexCount = 4});
   mesh.submeshes[0].lods.push_back({.firstIndex = 6, .indexCount = 3, .error = 0.5f});
   mesh.submeshes[0].shadowLods.push_back({.firstIndex = 6, .indexCount = 3, .error = 0.25f});
   mesh.bounds = {rtm::vector_set(-1.0f, -2.0f, -3.0f), rtm::vector_set(1.0f, 2.0f, 3.0f)};
   return mesh;
}


// Two joints over three frames: the first's rotation animated, the second's translation
// constant and its scale animated. A root track moving along z, and two events, given out of
// order.
pk::ClipAsset
MakeClipAsset() {
   std::vector<pk::ClipJoint> joints(2);
   joints[0].rotation = {.first = 0, .count = 3};
   joints[1].translation = {.first = 0, .count = 1};
   joints[1].scale = {.first = 0, .count = 3};
   return {
      .name = "Walk",
      .skeleton = s_OtherId,
      .clip = pk::Clip(
         0.5f,
         3,
         std::move(joints),
         {rtm::quat_identity(), rtm::quat_set(0.0f, 0.0f, 0.6f, 0.8f), rtm::quat_set(0.0f, 0.0f, 0.8f, 0.6f)},
         {rtm::vector_set(1.0f, 2.0f, 3.0f)},
         {rtm::vector_set(1.0f), rtm::vector_set(2.0f), rtm::vector_set(3.0f)},
         {
            rtm::vqv_identity(),
            rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.0f, 1.0f), rtm::vector_set(1.0f)),
            rtm::vqv_set(rtm::quat_set(0.0f, 0.6f, 0.0f, 0.8f), rtm::vector_set(0.0f, 0.0f, 2.0f), rtm::vector_set(1.0f)),
         },
         {{.name = "FootDown", .time = 0.25f}, {.name = "Start", .time = 0.0f}}
      ),
   };
}

}


TEST_CASE("Compiled textures round-trip", "[asset][file]") {
   pk::TextureAsset texture{.name = "Checker", .width = 2, .height = 1, .mipCount = 2, .colorSpace = pk::ColorSpace::Linear};
   texture.texels.resize(2 * 1 * 4 + 1 * 1 * 4);
   for (std::size_t i = 0; i < texture.texels.size(); ++i) {
      texture.texels[i] = std::byte(i * 7);
   }

   const pk::TextureAsset loaded = pk::DeserializeAsset<pk::TextureAsset>(pk::SerializeAsset(s_Id, texture), s_Id);
   CHECK(loaded.name == "Checker");
   CHECK(loaded.width == 2);
   CHECK(loaded.height == 1);
   CHECK(loaded.mipCount == 2);
   CHECK(loaded.colorSpace == pk::ColorSpace::Linear);
   CHECK(loaded.format == pk::ImageFormat::RGBA8);
   CHECK(loaded.texels == texture.texels);
}


TEST_CASE("Compiled block-compressed textures round-trip", "[asset][file]") {
   // 8x4 BC7 with two levels: two blocks, then one for 4x2.
   pk::TextureAsset texture{.name = "Bricks", .width = 8, .height = 4, .mipCount = 2, .colorSpace = pk::ColorSpace::Srgb, .format = pk::ImageFormat::BC7};
   texture.texels.resize(3 * 16);
   for (std::size_t i = 0; i < texture.texels.size(); ++i) {
      texture.texels[i] = std::byte(i * 3);
   }

   const pk::TextureAsset loaded = pk::DeserializeAsset<pk::TextureAsset>(pk::SerializeAsset(s_Id, texture), s_Id);
   CHECK(loaded.format == pk::ImageFormat::BC7);
   CHECK(loaded.mipCount == 2);
   CHECK(loaded.texels == texture.texels);

   // Texel data sized for RGBA8 is not a BC7 texture of this size.
   texture.texels.resize(8 * 4 * 4 + 4 * 2 * 4);
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::TextureAsset>(pk::SerializeAsset(s_Id, texture), s_Id), std::runtime_error);
}


TEST_CASE("Compiled materials round-trip", "[asset][file]") {
   const pk::MaterialAsset material{
      .name = "Visor",
      .baseWeight = 0.95f,
      .baseColor = {0.1f, 0.2f, 0.3f},
      .baseMetalness = 0.5f,
      .baseDiffuseRoughness = 0.4f,
      .baseColorTexture = s_OtherId,
      .specularWeight = 0.8f,
      .specularColor = {0.9f, 0.5f, 0.25f},
      .specularRoughness = 0.6f,
      .specularIor = 1.7f,
      .specularColorTexture = s_OtherId,
      .specularRoughnessAnisotropy = 0.3f,
      .specularAnisotropyTexture = s_Id,
      .transmissionWeight = 0.9f,
      .transmissionColor = {0.7f, 0.8f, 0.9f},
      .transmissionDepth = 0.02f,
      .transmissionWeightTexture = s_OtherId,
      .thinFilmWeight = 0.6f,
      .thinFilmThickness = 0.35f,
      .thinFilmIor = 1.25f,
      .thinFilmThicknessTexture = s_OtherId,
      .thinFilmThicknessMin = 0.05f,
      .coatWeight = 0.7f,
      .coatColor = {0.8f, 0.6f, 0.4f},
      .coatRoughness = 0.15f,
      .coatIor = 1.55f,
      .coatDarkening = 0.5f,
      .coatNormalTexture = s_Id,
      .coatNormalScale = 0.9f,
      .fuzzWeight = 0.45f,
      .fuzzColor = {0.3f, 0.2f, 0.1f},
      .fuzzRoughness = 0.8f,
      .fuzzRoughnessTexture = s_OtherId,
      .emissionLuminance = 250.0f,
      .emissionColor = {1.0f, 2.0f, 3.0f},
      .geometryOpacity = 0.4f,
      .isThinWalled = true,
      .normalTexture = s_Id,
      .normalScale = 0.7f,
      .tangentRotation = -0.5f,
      .transmissionThickness = 0.05f,
      .transmissionThicknessTexture = s_Id,
      .alphaMode = pk::AlphaMode::Mask,
      .alphaCutoff = 0.25f,
      .isDoubleSided = true,
      .grid = {
         .isEnabled = true,
         .space = pk::GridSpace::Object,
         .cellSize = 2.0f,
         .lineWidth = 0.04f,
         .lineColor = {0.3f, 0.2f, 0.1f},
         .subdivisions = 8,
         .secondaryLineWidth = 0.02f,
         .secondaryStrength = 0.25f,
         .checkerStrength = 0.3f,
         .floorColor = {0.5f, 0.6f, 0.7f},
         .wallColor = {0.7f, 0.6f, 0.5f},
         .blendSharpness = 4.0f,
      },
   };

   const pk::MaterialAsset loaded = pk::DeserializeAsset<pk::MaterialAsset>(pk::SerializeAsset(s_Id, material), s_Id);
   CHECK(loaded == material);
   CHECK_FALSE(loaded.metalnessRoughnessTexture);
   CHECK_FALSE(loaded.occlusionTexture);
   CHECK_FALSE(loaded.specularWeightTexture);
}


TEST_CASE("Compiled meshes round-trip", "[asset][file]") {
   const pk::MeshAsset mesh = MakeMesh();
   const pk::MeshAsset loaded = pk::DeserializeAsset<pk::MeshAsset>(pk::SerializeAsset(s_Id, mesh), s_Id);

   CHECK(loaded.name == "Quad");
   REQUIRE(loaded.vertices.size() == 4);
   CHECK(loaded.vertices[3].position == mesh.vertices[3].position);
   CHECK(loaded.vertices[3].tangent == mesh.vertices[3].tangent);
   CHECK(loaded.indices == mesh.indices);
   REQUIRE(loaded.submeshes.size() == 2);
   CHECK(loaded.submeshes[0].material == s_OtherId);
   CHECK_FALSE(loaded.submeshes[1].material);
   CHECK(loaded.submeshes[1].firstIndex == 3);
   CHECK(rtm::vector_get_x(loaded.submeshes[0].bounds.max) == 3.0f);
   REQUIRE(loaded.submeshes[0].lods.size() == 1);
   CHECK(loaded.submeshes[0].lods[0].firstIndex == 6);
   CHECK(loaded.submeshes[0].lods[0].error == 0.5f);
   REQUIRE(loaded.submeshes[0].shadowLods.size() == 1);
   CHECK(loaded.submeshes[0].shadowLods[0].error == 0.25f);
   CHECK(loaded.submeshes[1].lods.empty());
   CHECK(rtm::vector_get_z(loaded.bounds.min) == -3.0f);
}


TEST_CASE("Compiled models round-trip", "[asset][file]") {
   pk::ModelAsset model{.name = "Robot", .rootNodes = {0}};
   model.nodes.push_back({.name = "Body", .localTransform = rtm::vqv_set(rtm::quat_set(0.0f, 0.0f, 0.6f, 0.8f), rtm::vector_set(1.0f, 2.0f, 3.0f), rtm::vector_set(2.0f)), .mesh = s_OtherId, .children = {1}});
   model.nodes.push_back({.name = "Lamp", .localTransform = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)), .light = pk::LightData{.name = "Bulb", .type = pk::LightType::Spot, .intensity = 800.0f, .range = 10.0f}, .parent = 0});

   const pk::ModelAsset loaded = pk::DeserializeAsset<pk::ModelAsset>(pk::SerializeAsset(s_Id, model), s_Id);
   CHECK(loaded.name == "Robot");
   CHECK(loaded.rootNodes == std::vector<uint32_t>{0});
   REQUIRE(loaded.nodes.size() == 2);
   CHECK(loaded.nodes[0].mesh == s_OtherId);
   CHECK(loaded.nodes[0].children == std::vector<uint32_t>{1});
   CHECK_FALSE(loaded.nodes[0].parent);
   CHECK(rtm::quat_get_z(loaded.nodes[0].localTransform.rotation) == 0.6f);
   CHECK(rtm::vector_get_y(loaded.nodes[0].localTransform.translation) == 2.0f);
   CHECK(rtm::vector_get_x(loaded.nodes[0].localTransform.scale) == 2.0f);
   CHECK(loaded.nodes[1].parent == 0u);
   REQUIRE(loaded.nodes[1].light);
   CHECK(loaded.nodes[1].light->type == pk::LightType::Spot);
   CHECK(loaded.nodes[1].light->intensity == 800.0f);
   CHECK(loaded.nodes[1].light->range == 10.0f);
}


TEST_CASE("Compiled environments round-trip, and are checked for size", "[asset][file]") {
   pk::EnvironmentAsset environment{.name = "Sky", .panorama = {.width = 2, .height = 1, .texels = {1.0f, 0.5f, 0.25f, 1.0f, 60000.0f, 4.0f, 2.0f, 1.0f}}};
   const pk::EnvironmentAsset loaded = pk::DeserializeAsset<pk::EnvironmentAsset>(pk::SerializeAsset(s_Id, environment), s_Id);
   CHECK(loaded.name == "Sky");
   CHECK(loaded.panorama.width == 2);
   CHECK(loaded.panorama.height == 1);
   CHECK(loaded.panorama.texels == environment.panorama.texels);

   // Texels that do not fill the panorama would be read past their end when uploaded.
   environment.panorama.texels.pop_back();
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::EnvironmentAsset>(pk::SerializeAsset(s_Id, environment), s_Id), std::runtime_error);
}


TEST_CASE("Compiled asset files that are wrong or damaged are rejected", "[asset][file]") {
   const std::vector<std::byte> data = pk::SerializeAsset(s_Id, MakeMesh());

   SECTION("wrong id") {
      CHECK_THROWS_AS(pk::DeserializeAsset<pk::MeshAsset>(data, s_OtherId), std::runtime_error);
   }
   SECTION("wrong type") {
      CHECK_THROWS_AS(pk::DeserializeAsset<pk::ModelAsset>(data, s_Id), std::runtime_error);
   }
   SECTION("not an asset file") {
      std::vector<std::byte> damaged = data;
      damaged[0] = std::byte{'X'};
      CHECK_THROWS_AS(pk::DeserializeAsset<pk::MeshAsset>(damaged, s_Id), std::runtime_error);
   }
   SECTION("every truncation") {
      for (std::size_t size = 0; size < data.size(); ++size) {
         CHECK_THROWS_AS(pk::DeserializeAsset<pk::MeshAsset>(std::span(data).first(size), s_Id), std::runtime_error);
      }
   }
   SECTION("trailing bytes") {
      std::vector<std::byte> longer = data;
      longer.push_back(std::byte{0});
      CHECK_THROWS_AS(pk::DeserializeAsset<pk::MeshAsset>(longer, s_Id), std::runtime_error);
   }
   SECTION("index out of range") {
      pk::MeshAsset mesh = MakeMesh();
      mesh.indices[4] = 4;
      CHECK_THROWS_AS(pk::DeserializeAsset<pk::MeshAsset>(pk::SerializeAsset(s_Id, mesh), s_Id), std::runtime_error);
   }
}


TEST_CASE("Compiled asset files are written to and read from their id's path", "[asset][file]") {
   const TemporaryDirectory directory("AssetFiles");
   pk::WriteAssetFile(directory.GetPath(), s_Id, MakeMesh());

   CHECK(pk::GetCompiledAssetPath(directory.GetPath(), s_Id) == directory.GetPath() / "00" / "000000000000aaaa000000000000bbbb.pkasset");
   CHECK(std::filesystem::exists(pk::GetCompiledAssetPath(directory.GetPath(), s_Id)));
   CHECK(pk::ReadAssetFile<pk::MeshAsset>(directory.GetPath(), s_Id).name == "Quad");
   CHECK_THROWS_AS(pk::ReadAssetFile<pk::MeshAsset>(directory.GetPath(), s_OtherId), std::runtime_error);
}


TEST_CASE("A compiled texture's description is read without its texels", "[asset][file]") {
   const TemporaryDirectory directory("TextureDescription");
   pk::TextureAsset texture{.name = "Normal", .width = 256, .height = 128, .mipCount = 1, .colorSpace = pk::ColorSpace::Linear};
   texture.texels.resize(256 * 128 * 4);
   pk::WriteAssetFile(directory.GetPath(), s_Id, texture);

   const pk::TextureAsset description = pk::ReadTextureDescription(directory.GetPath(), s_Id);
   CHECK(description.name == "Normal");
   CHECK(description.width == 256);
   CHECK(description.height == 128);
   CHECK(description.colorSpace == pk::ColorSpace::Linear);
   CHECK(description.texels.empty());
   // Not a texture, and not there.
   pk::WriteAssetFile(directory.GetPath(), s_OtherId, MakeMesh());
   CHECK_THROWS_AS(pk::ReadTextureDescription(directory.GetPath(), s_OtherId), std::runtime_error);
   CHECK_THROWS_AS(pk::ReadTextureDescription(directory.GetPath() / "Missing", s_Id), std::runtime_error);
}


TEST_CASE("Compiled skinned meshes round-trip with their skin", "[asset][file][animation]") {
   pk::MeshAsset mesh = MakeMesh();
   pk::MeshSkin skin{.skeleton = s_OtherId, .joints = {3, 1}};
   skin.inverseBindMatrices.push_back(rtm::matrix_identity());
   skin.inverseBindMatrices.push_back(rtm::matrix_set(rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 0.0f, 1.0f), rtm::vector_set(4.0f, 5.0f, 6.0f)));
   for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
      skin.vertices.push_back({.joints = {0, 1, 0, 0}, .weights = {0.75f, 0.25f, 0.0f, 0.0f}});
   }
   mesh.skin = skin;

   const pk::MeshAsset loaded = pk::DeserializeAsset<pk::MeshAsset>(pk::SerializeAsset(s_Id, mesh), s_Id);
   REQUIRE(loaded.skin);
   CHECK(loaded.skin->skeleton == s_OtherId);
   CHECK(loaded.skin->joints == std::vector<uint16_t>{3, 1});
   REQUIRE(loaded.skin->inverseBindMatrices.size() == 2);
   CHECK(rtm::vector_get_z(loaded.skin->inverseBindMatrices[1].w_axis) == 6.0f);
   REQUIRE(loaded.skin->vertices.size() == 4);
   CHECK(loaded.skin->vertices[2].joints == skin.vertices[2].joints);
   CHECK(loaded.skin->vertices[2].weights == skin.vertices[2].weights);

   // A mesh without a skin stays without one.
   CHECK_FALSE(pk::DeserializeAsset<pk::MeshAsset>(pk::SerializeAsset(s_Id, MakeMesh()), s_Id).skin);
}


TEST_CASE("Compiled skins that disagree with their mesh are rejected", "[asset][file][animation]") {
   pk::MeshAsset mesh = MakeMesh();
   mesh.skin = pk::MeshSkin{.skeleton = s_OtherId, .joints = {0}, .inverseBindMatrices = {rtm::matrix_identity()}};
   mesh.skin->vertices.resize(mesh.vertices.size());

   SECTION("A vertex bound to a joint the skin does not have") {
      mesh.skin->vertices[1].joints[0] = 1;
   }
   SECTION("Skin data for too few vertices") {
      mesh.skin->vertices.pop_back();
   }
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::MeshAsset>(pk::SerializeAsset(s_Id, mesh), s_Id), std::runtime_error);
}


TEST_CASE("Compiled skeletons round-trip", "[asset][file][animation]") {
   const pk::SkeletonAsset skeleton{
      .name = "Hip",
      .skeleton = pk::Skeleton(
         {"Hip", "Knee"},
         {pk::NoParent, 0},
         {rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f)), rtm::vqv_set(rtm::quat_set(0.0f, 0.0f, 0.6f, 0.8f), rtm::vector_set(0.0f, -0.5f, 0.0f), rtm::vector_set(2.0f))}
      ),
   };

   const pk::SkeletonAsset loaded = pk::DeserializeAsset<pk::SkeletonAsset>(pk::SerializeAsset(s_Id, skeleton), s_Id);
   CHECK(loaded.name == "Hip");
   REQUIRE(loaded.skeleton.GetJointCount() == 2);
   CHECK(loaded.skeleton.GetJointNames()[1] == "Knee");
   CHECK(loaded.skeleton.GetParents()[1] == 0);
   CHECK(rtm::quat_get_z(loaded.skeleton.GetRestPose()[1].rotation) == 0.6f);
   CHECK(rtm::vector_get_x(loaded.skeleton.GetRestPose()[1].scale) == 2.0f);
   // Derived data is rebuilt on load.
   CHECK(loaded.skeleton.GetJointLengths()[0] == 0.5f);
}


TEST_CASE("Compiled models round-trip with their skeletons", "[asset][file][animation]") {
   pk::ModelAsset model{.name = "Leg", .rootNodes = {0, 1}};
   const rtm::vqvf identity = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f));
   model.nodes.push_back({.name = "Body", .localTransform = identity, .mesh = s_OtherId, .skeleton = 0u});
   model.nodes.push_back({.name = "Hip", .localTransform = identity});
   model.skeletons.push_back({.skeleton = s_OtherId, .jointNodes = {1}, .clips = {s_Id, s_OtherId}});

   const pk::ModelAsset loaded = pk::DeserializeAsset<pk::ModelAsset>(pk::SerializeAsset(s_Id, model), s_Id);
   CHECK(loaded.nodes[0].skeleton == 0u);
   CHECK_FALSE(loaded.nodes[1].skeleton);
   REQUIRE(loaded.skeletons.size() == 1);
   CHECK(loaded.skeletons[0].skeleton == s_OtherId);
   CHECK(loaded.skeletons[0].jointNodes == std::vector<uint32_t>{1});
   CHECK(loaded.skeletons[0].clips == std::vector<pk::AssetId>{s_Id, s_OtherId});
}


TEST_CASE("Compiled clips round-trip", "[asset][file][animation]") {
   const pk::ClipAsset clip = MakeClipAsset();
   const pk::ClipAsset loaded = pk::DeserializeAsset<pk::ClipAsset>(pk::SerializeAsset(s_Id, clip), s_Id);
   CHECK(loaded.name == "Walk");
   CHECK(loaded.skeleton == s_OtherId);
   CHECK(loaded.clip.GetDuration() == 0.5f);
   CHECK(loaded.clip.GetFrameCount() == 3);
   REQUIRE(loaded.clip.GetJointCount() == 2);
   CHECK(loaded.clip.GetJoints()[0] == clip.clip.GetJoints()[0]);
   CHECK(loaded.clip.GetJoints()[1] == clip.clip.GetJoints()[1]);
   REQUIRE(loaded.clip.GetRotations().size() == 3);
   CHECK(rtm::quat_get_z(loaded.clip.GetRotations()[2]) == 0.8f);
   CHECK(rtm::quat_get_w(loaded.clip.GetRotations()[2]) == 0.6f);
   REQUIRE(loaded.clip.GetTranslations().size() == 1);
   CHECK(rtm::vector_get_z(loaded.clip.GetTranslations()[0]) == 3.0f);
   REQUIRE(loaded.clip.GetScales().size() == 3);
   CHECK(rtm::vector_get_y(loaded.clip.GetScales()[1]) == 2.0f);

   REQUIRE(loaded.clip.GetRootMotion().size() == 3);
   CHECK(rtm::vector_get_z(loaded.clip.GetRootMotion()[2].translation) == 2.0f);
   CHECK(rtm::quat_get_y(loaded.clip.GetRootMotion()[2].rotation) == 0.6f);
   CHECK(rtm::vector_get_x(loaded.clip.GetRootMotion()[2].scale) == 1.0f);
   // Sorted by time.
   CHECK(std::vector(loaded.clip.GetEvents().begin(), loaded.clip.GetEvents().end()) == std::vector<pk::ClipEvent>{{.name = "Start", .time = 0.0f}, {.name = "FootDown", .time = 0.25f}});
   CHECK(loaded.clip.GetWarpWindows().empty());
   CHECK_FALSE(loaded.clip.IsAdditive());
}


TEST_CASE("Compiled additive clips round-trip as additive", "[asset][file][animation]") {
   const pk::ClipAsset clip = MakeClipAsset();
   const std::vector<rtm::vqvf> reference(clip.clip.GetJointCount(), rtm::vqv_identity());
   const pk::ClipAsset additive{.name = clip.name, .skeleton = clip.skeleton, .clip = pk::MakeAdditiveClip(clip.clip, reference)};
   const pk::ClipAsset loaded = pk::DeserializeAsset<pk::ClipAsset>(pk::SerializeAsset(s_Id, additive), s_Id);
   CHECK(loaded.clip.IsAdditive());
}


TEST_CASE("Compiled clips keep their warp windows", "[asset][file][animation][warping]") {
   const pk::ClipAsset clip = MakeClipAsset();
   const std::vector<pk::ClipWarpWindow> windows = {{.name = "Ledge", .startTime = 0.1f, .endTime = 0.4f, .isRotationWarped = false, .contactJoint = "Hand", .contactOffset = {0.25f, 0.8f, 0.4f}}, {.name = "Land", .startTime = 0.4f, .endTime = 0.5f, .isTranslationWarped = false}};
   const pk::Clip& source = clip.clip;
   const pk::ClipAsset warped{
      .name = clip.name,
      .skeleton = clip.skeleton,
      .clip = pk::Clip(source.GetDuration(), source.GetFrameCount(), {source.GetJoints().begin(), source.GetJoints().end()}, {source.GetRotations().begin(), source.GetRotations().end()}, {source.GetTranslations().begin(), source.GetTranslations().end()}, {source.GetScales().begin(), source.GetScales().end()}, {source.GetRootMotion().begin(), source.GetRootMotion().end()}, {}, false, windows),
   };
   const pk::ClipAsset loaded = pk::DeserializeAsset<pk::ClipAsset>(pk::SerializeAsset(s_Id, warped), s_Id);
   CHECK(std::vector(loaded.clip.GetWarpWindows().begin(), loaded.clip.GetWarpWindows().end()) == windows);
}


TEST_CASE("Compiled clips keep their curves", "[asset][file][animation][curves]") {
   const pk::ClipAsset clip = MakeClipAsset();
   const std::vector<pk::ClipCurve> curves = {{.name = "LeftFootPlant", .values = {1.0f, 0.5f, 0.0f}}, {.name = "Smile", .values = {0.25f}}};
   const pk::ClipAsset curved{.name = clip.name, .skeleton = clip.skeleton, .clip = pk::ReplaceCurves(clip.clip, curves)};
   const pk::ClipAsset loaded = pk::DeserializeAsset<pk::ClipAsset>(pk::SerializeAsset(s_Id, curved), s_Id);
   CHECK(std::vector(loaded.clip.GetCurves().begin(), loaded.clip.GetCurves().end()) == curves);
   CHECK(loaded.clip.HasRootMotion());
}


TEST_CASE("Compiled clips with tracks out of range are rejected", "[asset][file][animation]") {
   // The clip checks its tracks when it is made, so the bad one is made by hand: three frames
   // of scale starting at the second of three values.
   const std::vector<std::byte> good = pk::SerializeAsset(s_Id, MakeClipAsset());
   std::vector<std::byte> bad = good;
   // The second joint's scale track is the last 8 bytes of the joints. After them come the
   // rotations, translations and scales, the root track (7 floats a frame), the events (each a
   // name's length and characters, and a time), the additive flag, the warp windows (none) and the
   // curves (none).
   const std::size_t events = 4 + (4 + 5 + 4) + (4 + 8 + 4);
   const std::size_t joints = good.size() - (4 + 3 * 16) - (4 + 1 * 12) - (4 + 3 * 12) - (4 + 3 * 28) - events - 1 - 4 - 4 - 2 * 24;
   const std::size_t secondScaleFirst = joints + 24 + 16;
   CHECK(std::to_integer<int>(bad[secondScaleFirst]) == 0);
   bad[secondScaleFirst] = std::byte{1};
   CHECK_NOTHROW(pk::DeserializeAsset<pk::ClipAsset>(good, s_Id));
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::ClipAsset>(bad, s_Id), std::runtime_error);
}


TEST_CASE("Compiled animation graphs round-trip", "[asset][file][animation]") {
   const pk::AnimationGraphAsset graph{
      .name = "Locomotion",
      .skeleton = s_OtherId,
      .graph = pk::CompiledAnimationGraph(
         {
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 1, .value = 0, .source = {pk::NodeId{7}}},
            {.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 1, .state = 0, .isLooping = false, .source = {pk::NodeId{3}}},
            {.kind = pk::AnimationNodeKind::BlendSpace, .value = 3, .sync = 2, .state = 1, .isLooping = false, .source = {pk::NodeId{9}}},
         },
         2,
         {s_OtherId, s_Id},
         {{.name = "time", .defaultValue = 0.25f}, {.name = "speed", .defaultValue = 1.0f, .min = 0.0f, .max = 8.0f, .unit = "m/s"}, {.name = "sync", .type = pk::AnimationValueType::Bool, .defaultValue = 1.0f}},
         {1.5f, 0.5f},
         {"walk"},
         {},
         {{.inputs = {0, 1}, .positions = {0.0f, 1.0f}}}
      ),
   };
   const pk::AnimationGraphAsset loaded = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(s_Id, graph), s_Id);
   CHECK(loaded.name == "Locomotion");
   CHECK(loaded.skeleton == s_OtherId);
   CHECK(loaded.graph == graph.graph);
   CHECK(loaded.graph.GetStateCount() == 2);
   CHECK(loaded.graph.GetPoseBufferCount() == 1);
   CHECK(loaded.graph.FindClipInput("walk") == 0u);
}


TEST_CASE("Compiled animation graphs round-trip with their layers and masks", "[asset][file][animation]") {
   const pk::AnimationGraphAsset graph{
      .name = "Upper Body",
      .graph = pk::CompiledAnimationGraph(
         {
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0, .source = {pk::NodeId{1}}},
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 1, .value = 0, .isAdditive = true, .source = {pk::NodeId{2}}},
            {.kind = pk::AnimationNodeKind::Additive, .value = 0, .inputs = {0, 1}, .source = {pk::NodeId{3}}},
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0, .source = {pk::NodeId{4}}},
            {.kind = pk::AnimationNodeKind::LayeredBlend, .value = 0, .inputs = {2, 3}, .mask = 1, .source = {pk::NodeId{5}}},
         },
         4,
         {s_OtherId, s_Id},
         {},
         {0.5f},
         {},
         {s_Id, s_OtherId}
      ),
   };
   const pk::AnimationGraphAsset loaded = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(s_Id, graph), s_Id);
   CHECK(loaded.graph == graph.graph);
   CHECK(loaded.graph.GetPoseBufferCount() == 1);
}


TEST_CASE("Compiled animation graphs round-trip with their One Shots", "[asset][file][animation]") {
   const pk::AnimationGraphAsset graph{
      .name = "Pickup",
      .graph = pk::CompiledAnimationGraph(
         {
            {.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 1, .state = 0, .source = {pk::NodeId{1}}},
            {.kind = pk::AnimationNodeKind::PlayClip, .clip = 1, .value = 1, .state = 1, .isLooping = false, .isAdditive = true, .source = {pk::NodeId{2}}},
            {.kind = pk::AnimationNodeKind::OneShot, .value = 2, .inputs = {0, 1}, .mask = 0, .oneShot = 0, .source = {pk::NodeId{3}}},
         },
         2,
         {s_OtherId, s_Id},
         {{.name = "pickUp", .type = pk::AnimationValueType::Trigger}},
         {1.0f, 0.75f},
         {},
         {s_Id},
         {},
         {},
         {},
         {},
         {},
         {},
         {{.trigger = 0, .blendInDuration = 0.15f, .blendOutDuration = 0.25f, .isAdditive = true}}
      ),
   };
   const pk::AnimationGraphAsset loaded = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(s_Id, graph), s_Id);
   CHECK(loaded.graph == graph.graph);
   CHECK(loaded.graph.GetOneShots().size() == 1);
   CHECK(loaded.graph.GetPoseBufferCount() == 1);
}


TEST_CASE("Compiled animation graphs round-trip with their blend spaces, triangulated again", "[asset][file][animation]") {
   const pk::AnimationGraphAsset graph{
      .name = "Locomotion",
      .graph = pk::CompiledAnimationGraph(
         {
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0, .source = {pk::NodeId{1}}},
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0, .source = {pk::NodeId{2}}},
            {.kind = pk::AnimationNodeKind::BlendSpace, .value = 0, .sync = 1, .blendSpace = 0, .state = 0, .source = {pk::NodeId{3}}},
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0, .source = {pk::NodeId{4}}},
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0, .source = {pk::NodeId{5}}},
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0, .source = {pk::NodeId{6}}},
            {.kind = pk::AnimationNodeKind::BlendSpace, .value = 0, .sync = 1, .blendSpace = 1, .state = 1, .source = {pk::NodeId{7}}},
            {.kind = pk::AnimationNodeKind::BlendSpace, .value = 0, .sync = 1, .blendSpace = 2, .state = 2, .source = {pk::NodeId{8}}},
         },
         7,
         {s_Id},
         {},
         {0.5f, 1.0f},
         {},
         {},
         {
            {.inputs = {0, 1}, .positions = {0.0f, 2.5f}},
            {.inputs = {3, 4, 5}, .points = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}}, .y = 0},
            {.inputs = {2, 6}, .positions = {0.0f, 1.0f}, .unsynchronised = {1}},
         }
      ),
   };
   REQUIRE(graph.graph.GetBlendSpaces()[1].triangulation.triangles.size() == 1);
   const pk::AnimationGraphAsset loaded = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(s_Id, graph), s_Id);
   CHECK(loaded.graph == graph.graph);
   CHECK(loaded.graph.GetPoseBufferCount() == 2);
}


TEST_CASE("Compiled animation graphs round-trip with their IK nodes (damped least squares settings too), Vector3 and Quaternion inputs, Target Transforms and curves", "[asset][file][animation][ik]") {
   // Values: a Vector3 input (0 to 2) and a Quaternion input (3 to 6), then constants: a weight
   // (7) and a Target Transform's position (8 to 10) and rotation (11 to 14).
   const std::vector<pk::AnimationVectorInput> vectorInputs = {
      {.name = "point", .type = pk::AnimationVectorType::Vector3, .defaultValue = {1.0f, 2.0f, 3.0f, 0.0f}, .slot = 0},
      {.name = "grip", .type = pk::AnimationVectorType::Quaternion, .defaultValue = {0.0f, 0.0f, 0.0f, 1.0f}, .slot = 3},
   };
   const pk::AnimationIK aim{.solver = pk::IKSolverKind::Aim, .joints = {"Spine", "Head"}, .position = {.slot = 8, .target = 0}, .pole = {.slot = 0}, .aimAxis = {1.0f, 0.0f, 0.0f}, .upAxis = {0.0f, 0.0f, 1.0f}, .offset = {0.1f, 0.2f, 0.3f}, .chainWeight = 0.25f};
   const pk::AnimationIK fabrik{.solver = pk::IKSolverKind::Dls, .joints = {"Tail1", "Tail9"}, .position = {.slot = 0}, .iterations = 4, .tolerance = 0.01f, .maxStepAngle = 0.3f, .damping = 0.1f, .rotationWeight = 2.0f, .isLimited = false};
   const pk::AnimationIK twoBone{.solver = pk::IKSolverKind::TwoBone, .joints = {"Hand", "Elbow"}, .position = {.slot = 8, .target = 0}, .rotation = {.slot = 3}, .targetRotationWeight = 7};
   const pk::AnimationGraphAsset graph{
      .name = "Reach",
      .graph = pk::CompiledAnimationGraph(
         {
            {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 7, .source = {pk::NodeId{1}}},
            {.kind = pk::AnimationNodeKind::IK, .value = 7, .inputs = {0, pk::NoAnimationNode}, .ik = 0, .source = {pk::NodeId{2}}},
            {.kind = pk::AnimationNodeKind::IK, .value = 7, .inputs = {1, pk::NoAnimationNode}, .ik = 1, .source = {pk::NodeId{3}}},
            {.kind = pk::AnimationNodeKind::IK, .value = 7, .inputs = {2, pk::NoAnimationNode}, .ik = 2, .source = {pk::NodeId{4}}},
         },
         3,
         {s_Id},
         {},
         {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
         {},
         {},
         {},
         {},
         {aim, fabrik, twoBone},
         {"look", "hand"},
         vectorInputs,
         {{.target = 1, .position = 8, .rotation = 11}},
         {},
         {{.name = "HandPin", .slot = 7, .pose = 0}}
      ),
   };
   const pk::AnimationGraphAsset loaded = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(s_Id, graph), s_Id);
   CHECK(loaded.graph == graph.graph);
   CHECK(loaded.graph.GetIKs().size() == 3);
   REQUIRE(loaded.graph.GetCurveSlots().size() == 1);
   CHECK(loaded.graph.GetCurveSlots()[0].name == "HandPin");
   CHECK(loaded.graph.GetCurveSlots()[0].pose == 0);
   CHECK(loaded.graph.FindTargetInput("hand") == 1u);
   CHECK(loaded.graph.FindVectorInput("grip") == 1u);
   CHECK(loaded.graph.GetValueCount() == 15);
}


TEST_CASE("Compiled bone masks round-trip", "[asset][file][animation]") {
   const pk::BoneMaskAsset mask{.name = "Upper Body", .skeleton = s_OtherId, .mask = {.weights = {{"Spine", 0.25f}, {"LeftArm", 1.0f}}}};
   const pk::BoneMaskAsset loaded = pk::DeserializeAsset<pk::BoneMaskAsset>(pk::SerializeAsset(s_Id, mask), s_Id);
   CHECK(loaded.name == "Upper Body");
   CHECK(loaded.skeleton == s_OtherId);
   CHECK(loaded.mask == mask.mask);
}


TEST_CASE("Compiled scenes round-trip, and are rejected as another type", "[asset][file][scene]") {
   const pk::SceneAsset scene{.name = "Level", .text = R"({"format": "Pikzel Scene", "version": 1, "entities": []})", .dependencies = {{.High = 1, .Low = 2}, s_OtherId}};
   const std::vector<std::byte> data = pk::SerializeAsset(s_Id, scene);
   const pk::SceneAsset loaded = pk::DeserializeAsset<pk::SceneAsset>(data, s_Id);
   CHECK(loaded.name == "Level");
   CHECK(loaded.text == scene.text);
   CHECK(loaded.dependencies == scene.dependencies);
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::BoneMaskAsset>(data, s_Id), std::runtime_error);
}


TEST_CASE("Compiled prefabs round-trip, and are rejected as scenes", "[asset][file][scene]") {
   const pk::PrefabAsset prefab{.name = "Crate", .text = R"({"format": "Pikzel Scene", "version": 2, "entities": []})", .dependencies = {s_OtherId}};
   const std::vector<std::byte> data = pk::SerializeAsset(s_Id, prefab);
   const pk::PrefabAsset loaded = pk::DeserializeAsset<pk::PrefabAsset>(data, s_Id);
   CHECK(loaded.name == "Crate");
   CHECK(loaded.text == prefab.text);
   CHECK(loaded.dependencies == prefab.dependencies);
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::SceneAsset>(data, s_Id), std::runtime_error);
}
