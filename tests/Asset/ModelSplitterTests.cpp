#include "PikzelAssetPipeline/ModelSplitter.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

const pk::AssetId s_SourceId{.High = 0x1234, .Low = 0x5678};


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


// Two meshes sharing the model's arrays (one with two submeshes), two materials with the
// same name, an unnamed image used by one of them, and a root node with a light whose child
// has mesh 1.
pk::ModelData
MakeModel() {
   pk::ModelData model;
   for (int i = 0; i < 9; ++i) {
      model.vertices.push_back({.position = {float(i), 0.0f, 0.0f}});
   }
   model.indices = {0, 1, 2, 0, 1, 2, 0, 1, 2};
   model.meshes.push_back({.name = "Body", .submeshes = {{.firstIndex = 0, .indexCount = 3, .baseVertex = 0, .vertexCount = 3, .material = 0}}});
   model.meshes.push_back({.name = "", .submeshes = {{.firstIndex = 3, .indexCount = 3, .baseVertex = 3, .vertexCount = 3, .material = 1}, {.firstIndex = 6, .indexCount = 3, .baseVertex = 6, .vertexCount = 3}}});
   model.materials.push_back({.name = "Paint", .baseColorImage = 0});
   model.materials.push_back({.name = "Paint"});
   model.images.push_back({.image = {.name = "", .width = 1, .height = 1, .mipCount = 1, .texels = std::vector<std::byte>(4)}});
   model.lights.push_back({.name = "Lamp", .intensity = 5.0f});
   model.nodes.push_back({.name = "Root", .localTransform = Translation(1.0f, 2.0f, 3.0f), .light = 0, .children = {1}});
   model.nodes.push_back({.name = "Child", .localTransform = Translation(10.0f, 0.0f, 0.0f), .mesh = 1, .parent = 0});
   model.rootNodes = {0};
   return model;
}

}


TEST_CASE("Splitting a model gives stand-alone assets that refer to each other by id", "[asset][split]") {
   const pk::ImportedModel imported = pk::SplitModel(MakeModel(), s_SourceId, "Robot", {});

   // The model is the source's main asset.
   CHECK(imported.model.id == s_SourceId);
   CHECK(imported.model.asset.name == "Robot");

   REQUIRE(imported.textures.size() == 1);
   REQUIRE(imported.materials.size() == 2);
   REQUIRE(imported.meshes.size() == 2);

   // Keys: by name, by index when unnamed, numbered when a name repeats.
   CHECK(imported.textures[0].key == "Texture/#0");
   CHECK(imported.materials[0].key == "Material/Paint");
   CHECK(imported.materials[1].key == "Material/Paint#1");
   CHECK(imported.meshes[0].key == "Mesh/Body");
   CHECK(imported.meshes[1].key == "Mesh/#1");
   for (const auto& mesh : imported.meshes) {
      CHECK(mesh.id == pk::DeriveGuid(s_SourceId, mesh.key));
   }

   // References by index become references by id.
   CHECK(imported.materials[0].asset.baseColorTexture == imported.textures[0].id);
   CHECK(imported.meshes[0].asset.submeshes[0].material == imported.materials[0].id);
   CHECK(imported.meshes[1].asset.submeshes[0].material == imported.materials[1].id);
   CHECK_FALSE(imported.meshes[1].asset.submeshes[1].material);
   CHECK(imported.model.asset.nodes[1].mesh == imported.meshes[1].id);
   CHECK_FALSE(imported.model.asset.nodes[0].mesh);
   REQUIRE(imported.model.asset.nodes[0].light);
   CHECK(imported.model.asset.nodes[0].light->intensity == 5.0f);

   // Each mesh has only its own geometry, with its submeshes' offsets moved accordingly.
   const pk::MeshAsset& second = imported.meshes[1].asset;
   CHECK(second.vertices.size() == 6);
   CHECK(second.indices.size() == 6);
   CHECK(second.vertices[0].position[0] == 3.0f);
   CHECK(second.submeshes[1].firstIndex == 3);
   CHECK(second.submeshes[1].baseVertex == 3);
   CHECK(second.vertices[second.submeshes[1].baseVertex].position[0] == 6.0f);
}


TEST_CASE("Import settings scale the model and can leave out its lights", "[asset][split]") {
   const pk::ImportedModel imported = pk::SplitModel(MakeModel(), s_SourceId, "Robot", {.scale = 0.5f, .isLightImportEnabled = false});
   const pk::ModelAsset& model = imported.model.asset;

   CHECK_FALSE(model.nodes[0].light);
   // Only the root is scaled; the child is relative to it.
   CHECK(rtm::vector_get_x(model.nodes[0].localTransform.translation) == 0.5f);
   CHECK(rtm::vector_get_x(model.nodes[0].localTransform.scale) == 0.5f);
   CHECK(rtm::vector_get_x(model.nodes[1].localTransform.translation) == 10.0f);
   CHECK(rtm::vector_get_x(model.nodes[1].localTransform.scale) == 1.0f);
}


namespace {

// A leg (Hip, Knee, Foot) under a root that is not part of it, a skinned body beside the leg
// bound to skinJoints, and a prop hanging from the knee.
//
//    0 Root
//    +-- 1 Hip
//    |   +-- 2 Knee
//    |       +-- 3 Foot
//    |       +-- 5 Prop (mesh 1)
//    +-- 4 Body (mesh 0, skin 0)
pk::ModelData
MakeSkinnedModel(const std::vector<uint32_t>& skinJoints) {
   pk::ModelData model;
   for (int i = 0; i < 6; ++i) {
      model.vertices.push_back({.position = {float(i), 0.0f, 0.0f}});
      // Every vertex of the body is bound to the skin's first joint.
      model.skinVertices.push_back({.joints = {0, 0, 0, 0}, .weights = {i < 3 ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f}});
   }
   model.indices = {0, 1, 2, 0, 1, 2};
   model.meshes.push_back({.name = "Body", .submeshes = {{.firstIndex = 0, .indexCount = 3, .baseVertex = 0, .vertexCount = 3}}, .isSkinned = true});
   model.meshes.push_back({.name = "Prop", .submeshes = {{.firstIndex = 3, .indexCount = 3, .baseVertex = 3, .vertexCount = 3}}});
   model.skins.push_back({.name = "Skin", .joints = skinJoints, .inverseBindMatrices = std::vector<rtm::matrix3x4f>(skinJoints.size(), rtm::matrix_identity())});
   model.nodes.push_back({.name = "Root", .localTransform = Translation(0.0f, 0.0f, 0.0f), .children = {1, 4}});
   model.nodes.push_back({.name = "Hip", .localTransform = Translation(0.0f, 1.0f, 0.0f), .parent = 0, .children = {2}});
   model.nodes.push_back({.name = "Knee", .localTransform = Translation(0.0f, -0.5f, 0.0f), .parent = 1, .children = {3, 5}});
   model.nodes.push_back({.name = "Foot", .localTransform = Translation(0.0f, -0.4f, 0.0f), .parent = 2});
   model.nodes.push_back({.name = "Body", .localTransform = Translation(0.0f, 0.0f, 0.0f), .mesh = 0, .skin = 0, .parent = 0});
   model.nodes.push_back({.name = "Prop", .localTransform = Translation(0.1f, 0.0f, 0.0f), .mesh = 1, .parent = 2});
   model.rootNodes = {0};
   return model;
}

}


TEST_CASE("A skin's joints become a skeleton asset, parents first, which its mesh is bound to", "[asset][split][animation]") {
   // The knee is listed before the hip, and the foot is left out.
   const pk::ImportedModel imported = pk::SplitModel(MakeSkinnedModel({2, 1}), s_SourceId, "Leg", {});

   REQUIRE(imported.skeletons.size() == 1);
   const auto& skeletonAsset = imported.skeletons[0];
   CHECK(skeletonAsset.key == "Skeleton/Hip");
   CHECK(skeletonAsset.id == pk::DeriveGuid(s_SourceId, "Skeleton/Hip"));
   // Shown with the model's name, since characters' root joints tend to share theirs.
   CHECK(skeletonAsset.asset.name == "Leg");
   const pk::Skeleton& skeleton = skeletonAsset.asset.skeleton;
   REQUIRE(skeleton.GetJointCount() == 2);
   CHECK(skeleton.GetJointNames()[0] == "Hip");
   CHECK(skeleton.GetJointNames()[1] == "Knee");
   CHECK(skeleton.GetParents()[0] == pk::NoParent);
   CHECK(skeleton.GetParents()[1] == 0);
   CHECK(rtm::vector_get_y(skeleton.GetRestPose()[0].translation) == 1.0f);
   CHECK(rtm::vector_get_y(skeleton.GetRestPose()[1].translation) == -0.5f);

   // The model knows which nodes are joints, and which node's mesh is bound to the skeleton.
   const pk::ModelAsset& model = imported.model.asset;
   REQUIRE(model.skeletons.size() == 1);
   CHECK(model.skeletons[0].skeleton == skeletonAsset.id);
   CHECK(model.skeletons[0].jointNodes == std::vector<uint32_t>{1, 2});
   CHECK(model.nodes[4].skeleton == 0u);
   CHECK_FALSE(model.nodes[5].skeleton);

   // The mesh's joint indices are the skin's, mapped to the skeleton's joints.
   REQUIRE(imported.meshes.size() == 2);
   const pk::MeshAsset& body = imported.meshes[0].asset;
   REQUIRE(body.skin);
   CHECK(body.skin->skeleton == skeletonAsset.id);
   CHECK(body.skin->joints == std::vector<uint16_t>{1, 0});
   CHECK(body.skin->inverseBindMatrices.size() == 2);
   CHECK(body.skin->vertices.size() == body.vertices.size());
   CHECK_FALSE(imported.meshes[1].asset.skin);
}


TEST_CASE("Nodes between a skin's joints become joints too", "[asset][split][animation]") {
   // The hip and foot are joints, so the knee between them must be too, to connect them.
   const pk::ImportedModel imported = pk::SplitModel(MakeSkinnedModel({1, 3}), s_SourceId, "Leg", {});

   REQUIRE(imported.skeletons.size() == 1);
   const pk::Skeleton& skeleton = imported.skeletons[0].asset.skeleton;
   REQUIRE(skeleton.GetJointCount() == 3);
   CHECK(skeleton.FindJoint("Knee") == uint16_t{1});
   CHECK(imported.model.asset.skeletons[0].jointNodes == std::vector<uint32_t>{1, 2, 3});
   CHECK(imported.meshes[0].asset.skin->joints == std::vector<uint16_t>{0, 2});
}


TEST_CASE("Animations become clips of their skeleton, resampled at the sample rate", "[asset][split][animation]") {
   pk::ModelData model = MakeSkinnedModel({1, 2});
   // The hip turns a quarter turn over a second; the knee is held still by a channel of two
   // equal keys; the prop, which is not a joint, moves too.
   const auto key = [](const float x, const float y, const float z, const float w = 0.0f) {
      return rtm::vector_set(x, y, z, w);
   };
   // A quarter turn about z is (0, 0, sin 45, cos 45).
   const float quarterTurn = std::sqrt(0.5f);
   pk::AnimationData walk{.name = "Walk"};
   walk.channels.push_back({.node = 1, .path = pk::AnimationPath::Rotation, .times = {0.0f, 1.0f}, .values = {key(0.0f, 0.0f, 0.0f, 1.0f), key(0.0f, 0.0f, quarterTurn, quarterTurn)}});
   walk.channels.push_back({.node = 2, .path = pk::AnimationPath::Translation, .times = {0.0f, 1.0f}, .values = {key(0.0f, -0.5f, 0.0f), key(0.0f, -0.5f, 0.0f)}});
   walk.channels.push_back({.node = 5, .path = pk::AnimationPath::Translation, .times = {0.0f, 1.0f}, .values = {key(0.0f, 0.0f, 0.0f), key(1.0f, 0.0f, 0.0f)}});
   model.animations.push_back(std::move(walk));

   const pk::ImportedModel imported = pk::SplitModel(std::move(model), s_SourceId, "Leg", {.clipSampleRate = 10.0f});

   REQUIRE(imported.clips.size() == 1);
   const auto& clipAsset = imported.clips[0];
   CHECK(clipAsset.key == "Clip/Walk");
   CHECK(clipAsset.asset.name == "Walk");
   CHECK(clipAsset.asset.skeleton == imported.skeletons[0].id);
   CHECK(imported.model.asset.skeletons[0].clips == std::vector<pk::AssetId>{clipAsset.id});

   // A second at 10 frames a second is 11 frames, from the first key to the last.
   const pk::Clip& clip = clipAsset.asset.clip;
   CHECK(clip.GetDuration() == 1.0f);
   CHECK(clip.GetFrameCount() == 11);
   REQUIRE(clip.GetJointCount() == 2);
   const pk::ClipJoint& hip = clip.GetJoints()[0];
   const pk::ClipJoint& knee = clip.GetJoints()[1];
   CHECK(hip.rotation.count == 11);
   CHECK(hip.translation.count == 0);
   CHECK(hip.scale.count == 0);
   // The knee's channel never changes, so it is kept as one value.
   CHECK(knee.translation.count == 1);
   CHECK(knee.rotation.count == 0);

   // Frame 5 is halfway: an eighth of a turn about z.
   const rtm::quatf middle = clip.GetRotations()[hip.rotation.first + 5];
   CHECK(std::abs(rtm::quat_get_z(middle) - std::sin(std::numbers::pi_v<float> / 8.0f)) < 1e-5f);
}


TEST_CASE("A clip of a skeleton rooted at a root node is scaled with the model", "[asset][split][animation]") {
   // The skin's joints reach up to the model's root node, so the skeleton starts there.
   pk::ModelData model = MakeSkinnedModel({0, 2});
   pk::AnimationData slide{.name = "Slide"};
   slide.channels.push_back({.node = 0, .path = pk::AnimationPath::Translation, .times = {0.0f, 2.0f}, .values = {rtm::vector_set(0.0f, 0.0f, 0.0f), rtm::vector_set(4.0f, 0.0f, 0.0f)}});
   slide.channels.push_back({.node = 1, .path = pk::AnimationPath::Translation, .times = {0.0f, 2.0f}, .values = {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 2.0f, 0.0f)}});
   model.animations.push_back(std::move(slide));

   const pk::ImportedModel imported = pk::SplitModel(std::move(model), s_SourceId, "Leg", {.scale = 0.5f});

   REQUIRE(imported.clips.size() == 1);
   const pk::Clip& clip = imported.clips[0].asset.clip;
   // 2 seconds at the default 30 frames a second.
   CHECK(clip.GetFrameCount() == 61);
   const pk::ClipJoint& root = clip.GetJoints()[0];
   const pk::ClipJoint& hip = clip.GetJoints()[1];
   // Only the root joint is scaled: the rest are relative to it.
   CHECK(rtm::vector_get_x(clip.GetTranslations()[root.translation.first + 60]) == 2.0f);
   CHECK(rtm::vector_get_y(clip.GetTranslations()[hip.translation.first + 60]) == 2.0f);
}


TEST_CASE("Animations that move no joint make no clip", "[asset][split][animation]") {
   pk::ModelData model = MakeSkinnedModel({1, 2});
   pk::AnimationData spin{.name = "Spin"};
   spin.channels.push_back({.node = 5, .path = pk::AnimationPath::Scale, .times = {0.0f}, .values = {rtm::vector_set(2.0f)}});
   model.animations.push_back(std::move(spin));

   const pk::ImportedModel imported = pk::SplitModel(std::move(model), s_SourceId, "Leg", {});
   CHECK(imported.clips.empty());
   CHECK(imported.model.asset.skeletons[0].clips.empty());
}


namespace {

// The leg of MakeSkinnedModel, its hip walking two metres along z over a second while bobbing
// up and down.
pk::ModelData
MakeWalkingModel() {
   pk::ModelData model = MakeSkinnedModel({1, 2});
   pk::AnimationData walk{.name = "Walk"};
   walk.channels.push_back({.node = 1, .path = pk::AnimationPath::Translation, .times = {0.0f, 0.5f, 1.0f}, .values = {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 0.9f, 1.0f), rtm::vector_set(0.0f, 1.0f, 2.0f)}});
   model.animations.push_back(std::move(walk));
   return model;
}

}


TEST_CASE("Root motion is taken out of the joint the settings name", "[asset][split][animation]") {
   pk::ModelImportSettings settings{.clipSampleRate = 2.0f};
   settings.rootMotion.joint = "Hip";
   const pk::ImportedModel imported = pk::SplitModel(MakeWalkingModel(), s_SourceId, "Leg", settings);

   REQUIRE(imported.clips.size() == 1);
   const pk::Clip& clip = imported.clips[0].asset.clip;
   REQUIRE(clip.GetRootMotion().size() == 3);
   CHECK(rtm::vector_get_z(clip.GetRootMotion()[2].translation) == Catch::Approx(2.0f));
   CHECK(rtm::vector_get_y(clip.GetRootMotion()[2].translation) == Catch::Approx(0.0f));

   // The hip keeps its bob, but stays where it started along z.
   const pk::ClipJoint& hip = clip.GetJoints()[0];
   REQUIRE(hip.translation.count == 3);
   const rtm::vector4f middle = clip.GetTranslations()[hip.translation.first + 1];
   CHECK(rtm::vector_get_y(middle) == Catch::Approx(0.9f));
   CHECK(rtm::vector_get_z(middle) == Catch::Approx(0.0f).margin(1e-6));
}


TEST_CASE("Root motion's axes are the model's, even when the skeleton hangs from a turned node", "[asset][split][animation]") {
   // The skeleton hangs from a root node turned a quarter turn back about x, as an FBX file's
   // z-up "Armature" is once converted to y up: the skeleton's +z is the model's up (+y), and
   // its +y the model's -z.
   pk::ModelData model = MakeSkinnedModel({1, 2});
   model.nodes[0].localTransform.rotation = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -std::numbers::pi_v<float> / 2.0f);
   model.nodes[1].localTransform = Translation(0.0f, 0.0f, 1.0f);

   // In the skeleton's axes, the hip walks two metres along y, bobbing along z, and turns a
   // quarter turn about z: across the model's ground, and about its up axis.
   const float quarterTurn = std::sqrt(0.5f);
   pk::AnimationData walk{.name = "Walk"};
   walk.channels.push_back({.node = 1, .path = pk::AnimationPath::Translation, .times = {0.0f, 0.5f, 1.0f}, .values = {rtm::vector_set(0.0f, 0.0f, 1.0f), rtm::vector_set(0.0f, 1.0f, 0.9f), rtm::vector_set(0.0f, 2.0f, 1.0f)}});
   walk.channels.push_back({.node = 1, .path = pk::AnimationPath::Rotation, .times = {0.0f, 1.0f}, .values = {rtm::vector_set(0.0f, 0.0f, 0.0f, 1.0f), rtm::vector_set(0.0f, 0.0f, quarterTurn, quarterTurn)}});
   model.animations.push_back(std::move(walk));

   // The default mask: the model's x and z, and yaw about its y.
   pk::ModelImportSettings settings{.clipSampleRate = 2.0f};
   settings.rootMotion.joint = "Hip";
   const pk::ImportedModel imported = pk::SplitModel(std::move(model), s_SourceId, "Leg", settings);

   // The root track is in the skeleton's space, where the runtime plays it: the walk along y
   // and the turn about z, without the bob.
   const pk::Clip& clip = imported.clips[0].asset.clip;
   REQUIRE(clip.GetRootMotion().size() == 3);
   const rtm::vqvf& end = clip.GetRootMotion()[2];
   CHECK(rtm::vector_get_x(end.translation) == Catch::Approx(0.0f).margin(1e-5));
   CHECK(rtm::vector_get_y(end.translation) == Catch::Approx(2.0f));
   CHECK(rtm::vector_get_z(end.translation) == Catch::Approx(0.0f).margin(1e-5));
   CHECK(std::abs(rtm::quat_get_z(end.rotation)) == Catch::Approx(quarterTurn));

   // The hip keeps its bob, and neither moves along y nor turns.
   const pk::ClipJoint& hip = clip.GetJoints()[0];
   REQUIRE(hip.translation.count == 3);
   const rtm::vector4f middle = clip.GetTranslations()[hip.translation.first + 1];
   CHECK(rtm::vector_get_y(middle) == Catch::Approx(0.0f).margin(1e-5));
   CHECK(rtm::vector_get_z(middle) == Catch::Approx(0.9f));
   const rtm::quatf hipEnd = clip.GetRotations()[hip.rotation.first + hip.rotation.count - 1];
   CHECK(std::abs(rtm::quat_get_w(hipEnd)) == Catch::Approx(1.0f));
}


TEST_CASE("A clip's own settings override the model's root motion, and give it events", "[asset][split][animation]") {
   pk::ModelImportSettings settings{.clipSampleRate = 2.0f};
   settings.rootMotion.joint = "Hip";
   settings.clips["Walk"] = {
      .rootMotion = pk::RootMotionSettings{.joint = "Hip", .isDiscarded = true},
      .events = {{.name = "Late", .time = 3.0f}, {.name = "Step", .time = 0.5f}},
   };
   const pk::ImportedModel imported = pk::SplitModel(MakeWalkingModel(), s_SourceId, "Leg", settings);

   // Discarded: the clip plays in place, with no root track.
   const pk::Clip& clip = imported.clips[0].asset.clip;
   CHECK_FALSE(clip.HasRootMotion());
   const pk::ClipJoint& hip = clip.GetJoints()[0];
   CHECK(rtm::vector_get_z(clip.GetTranslations()[hip.translation.first + 2]) == Catch::Approx(0.0f).margin(1e-6));

   // Events are sorted, and one after the clip's end is moved to it.
   REQUIRE(clip.GetEvents().size() == 2);
   CHECK(clip.GetEvents()[0] == pk::ClipEvent{.name = "Step", .time = 0.5f});
   CHECK(clip.GetEvents()[1] == pk::ClipEvent{.name = "Late", .time = 1.0f});
}


TEST_CASE("A root motion joint the skeleton does not have leaves the clip as authored", "[asset][split][animation]") {
   pk::ModelImportSettings settings{.clipSampleRate = 2.0f};
   settings.rootMotion.joint = "Pelvis";
   const pk::ImportedModel imported = pk::SplitModel(MakeWalkingModel(), s_SourceId, "Leg", settings);

   const pk::Clip& clip = imported.clips[0].asset.clip;
   CHECK_FALSE(clip.HasRootMotion());
   const pk::ClipJoint& hip = clip.GetJoints()[0];
   CHECK(rtm::vector_get_z(clip.GetTranslations()[hip.translation.first + 2]) == Catch::Approx(2.0f));
}


TEST_CASE("A clip's settings can make it additive, against the rest pose or a frame of a clip", "[asset][split][animation]") {
   pk::ModelData model = MakeWalkingModel();
   pk::AnimationData idle{.name = "Idle"};
   idle.channels.push_back({.node = 1, .path = pk::AnimationPath::Translation, .times = {0.0f, 1.0f}, .values = {rtm::vector_set(0.0f, 0.8f, 0.0f), rtm::vector_set(0.0f, 0.8f, 0.0f)}});
   model.animations.push_back(std::move(idle));
   pk::ModelImportSettings settings{.clipSampleRate = 2.0f};

   // The walk's hip frames are (0, 1, 0), (0, 0.9, 1) and (0, 1, 2): each is checked as the
   // difference from the reference.
   const auto checkHip = [](const pk::Clip& clip, const float y, const float z) {
      REQUIRE(clip.IsAdditive());
      const pk::ClipJoint& hip = clip.GetJoints()[0];
      REQUIRE(hip.translation.count == 3);
      const rtm::vector4f middle = clip.GetTranslations()[hip.translation.first + 1];
      CHECK(rtm::vector_get_y(middle) == Catch::Approx(y).margin(1e-6));
      CHECK(rtm::vector_get_z(middle) == Catch::Approx(z).margin(1e-6));
   };

   SECTION("The rest pose, with the hip at (0, 1, 0)") {
      settings.clips["Walk"].additive = pk::AdditiveSettings{};
      const pk::ImportedModel imported = pk::SplitModel(model, s_SourceId, "Leg", settings);
      REQUIRE(imported.clips.size() == 2);
      checkHip(imported.clips[0].asset.clip, -0.1f, 1.0f);
      CHECK_FALSE(imported.clips[1].asset.clip.IsAdditive());
   }

   SECTION("A frame of another clip, which stays as it is") {
      settings.clips["Walk"].additive = pk::AdditiveSettings{.reference = pk::AdditiveReference::ClipFrame, .clip = "Idle", .time = 0.5f};
      const pk::ImportedModel imported = pk::SplitModel(model, s_SourceId, "Leg", settings);
      checkHip(imported.clips[0].asset.clip, 0.1f, 1.0f);
      CHECK_FALSE(imported.clips[1].asset.clip.IsAdditive());
   }

   SECTION("A frame of the clip itself, its first by default") {
      settings.clips["Walk"].additive = pk::AdditiveSettings{.reference = pk::AdditiveReference::ClipFrame};
      const pk::ImportedModel imported = pk::SplitModel(model, s_SourceId, "Leg", settings);
      checkHip(imported.clips[0].asset.clip, -0.1f, 1.0f);
   }

   SECTION("A clip used as a reference while being made additive itself is sampled as imported") {
      settings.clips["Walk"].additive = pk::AdditiveSettings{.reference = pk::AdditiveReference::ClipFrame, .clip = "Idle"};
      settings.clips["Idle"].additive = pk::AdditiveSettings{};
      const pk::ImportedModel imported = pk::SplitModel(model, s_SourceId, "Leg", settings);
      checkHip(imported.clips[0].asset.clip, 0.1f, 1.0f);
      CHECK(imported.clips[1].asset.clip.IsAdditive());
   }

   SECTION("A reference clip that does not exist falls back to the rest pose") {
      settings.clips["Walk"].additive = pk::AdditiveSettings{.reference = pk::AdditiveReference::ClipFrame, .clip = "Run"};
      const pk::ImportedModel imported = pk::SplitModel(model, s_SourceId, "Leg", settings);
      checkHip(imported.clips[0].asset.clip, -0.1f, 1.0f);
   }
}


TEST_CASE("Clips are given curves for their feet, found before root motion is discarded, and those written by hand", "[asset][split][animation][curves]") {
   // The hip walks forwards while the knee, renamed as a foot, moves back under it as fast: a foot
   // planted throughout.
   pk::ModelData model = MakeWalkingModel();
   model.nodes[2].name = "LeftFoot";
   const rtm::vector4f rest = model.nodes[2].localTransform.translation;
   model.animations[0].channels[0].values = {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 1.0f, 1.0f), rtm::vector_set(0.0f, 1.0f, 2.0f)};
   model.animations[0].channels.push_back({.node = 2, .path = pk::AnimationPath::Translation, .times = {0.0f, 1.0f}, .values = {rest, rtm::vector_add(rest, rtm::vector_set(0.0f, 0.0f, -2.0f))}});
   pk::ModelImportSettings settings{.clipSampleRate = 30.0f};
   settings.rootMotion = {.joint = "Hip", .isDiscarded = true};
   const auto getCurves = [&] {
      const pk::ImportedModel imported = pk::SplitModel(model, s_SourceId, "Leg", settings);
      REQUIRE(imported.clips.size() == 1);
      const pk::Clip& clip = imported.clips[0].asset.clip;
      CHECK_FALSE(clip.HasRootMotion());
      return std::vector(clip.GetCurves().begin(), clip.GetCurves().end());
   };
   CHECK(getCurves() == std::vector<pk::ClipCurve>{{.name = "LeftFootPlant", .values = {1.0f}}});

   // One written by hand is kept beside it, or in its place if it has its name.
   settings.clips["Walk"].curves = {{.name = "Smile", .keys = {{.time = 0.0f, .value = 0.5f}}}};
   CHECK(getCurves() == std::vector<pk::ClipCurve>{{.name = "LeftFootPlant", .values = {1.0f}}, {.name = "Smile", .values = {0.5f}}});
   settings.clips["Walk"].curves = {{.name = "LeftFootPlant", .keys = {{.time = 0.0f, .value = 0.25f}}}};
   CHECK(getCurves() == std::vector<pk::ClipCurve>{{.name = "LeftFootPlant", .values = {0.25f}}});

   settings.clips.clear();
   settings.areFootPlantCurvesMade = false;
   CHECK(getCurves().empty());
}
