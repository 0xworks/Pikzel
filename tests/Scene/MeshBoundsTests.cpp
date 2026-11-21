#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/MeshBounds.h"
#include "Pikzel/Scene/Scene.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstdint>
#include <numbers>
#include <optional>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_Mesh{.High = 7, .Low = 1};
const pk::AssetId s_Skeleton{.High = 7, .Low = 2};

void CheckVector(const rtm::vector4f actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, 1e-4f));
}

}


TEST_CASE("Mesh bounds are measured in the root's space", "[scene][bounds]") {
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   assets.Add(s_Mesh, pk::MeshAsset{.name = "Box", .bounds = {rtm::vector_set(-1.0f, 0.0f, -0.5f), rtm::vector_set(1.0f, 2.0f, 0.5f)}});

   pk::Scene scene{uint64_t{1}};
   const pk::Entity root = scene.CreateEntity();
   // Moved, turned and scaled, none of which changes the box in its own space.
   pk::Transform& rootTransform = scene.Get<pk::Transform>(root);
   rootTransform.Translation = rtm::vector_set(5.0f, 0.0f, 0.0f);
   rootTransform.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f * std::numbers::pi_v<float>);
   rootTransform.Scale = rtm::vector_set(2.0f);
   const pk::Entity child = scene.CreateEntity();
   scene.SetParent(child, root);
   scene.Get<pk::Transform>(child).Translation = rtm::vector_set(0.0f, 1.0f, 0.0f);

   SECTION("Nothing without meshes") {
      scene.UpdateWorldTransforms();
      CHECK_FALSE(pk::ComputeMeshBounds(scene, root, assets));
   }

   SECTION("Around the meshes below it") {
      scene.Add<pk::MeshInstance>(child, pk::MeshInstance{.Mesh = s_Mesh});
      scene.UpdateWorldTransforms();
      const std::optional<pk::BoundingBox> bounds = pk::ComputeMeshBounds(scene, root, assets);
      REQUIRE(bounds);
      CheckVector(bounds->min, -1.0f, 1.0f, -0.5f);
      CheckVector(bounds->max, 1.0f, 3.0f, 0.5f);
   }

   SECTION("Nothing for a root scaled to nothing") {
      scene.Add<pk::MeshInstance>(child, pk::MeshInstance{.Mesh = s_Mesh});
      rootTransform.Scale = rtm::vector_set(1.0f, 0.0f, 1.0f);
      scene.UpdateWorldTransforms();
      CHECK_FALSE(pk::ComputeMeshBounds(scene, root, assets));
   }
}


TEST_CASE("Skinned mesh bounds are of the bind pose", "[scene][bounds]") {
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   pk::MeshAsset mesh{.name = "Skinned", .bounds = {rtm::vector_set(-30.0f, 0.0f, -20.0f), rtm::vector_set(30.0f, 180.0f, 20.0f)}};
   mesh.skin = pk::MeshSkin{.skeleton = s_Skeleton};
   assets.Add(s_Mesh, std::move(mesh));

   // The skeleton hangs from an armature scaled from centimetres, as exporters often leave it,
   // under the character's root. The mesh's own entity is somewhere else entirely: a skinned mesh
   // is drawn in its skeleton's space.
   pk::Scene scene{uint64_t{1}};
   const pk::Entity root = scene.CreateEntity();
   const pk::Entity armature = scene.CreateEntity();
   scene.SetParent(armature, root);
   scene.Get<pk::Transform>(armature).Scale = rtm::vector_set(0.01f);
   // Posed far from the bind pose, which makes no difference.
   const rtm::quatf quarterTurn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), 0.5f * std::numbers::pi_v<float>);
   scene.Add<pk::SkeletonPose>(armature, pk::SkeletonPose{.Skeleton = s_Skeleton, .ModelPose = {rtm::vqv_set(quarterTurn, rtm::vector_set(0.0f, 500.0f, 0.0f), rtm::vector_set(1.0f))}, .PoseSkeleton = s_Skeleton});
   const pk::Entity body = scene.CreateEntity();
   scene.SetParent(body, armature);
   scene.Get<pk::Transform>(body).Translation = rtm::vector_set(0.0f, 1000.0f, 0.0f);
   scene.Add<pk::MeshInstance>(body, pk::MeshInstance{.Mesh = s_Mesh});
   scene.UpdateWorldTransforms();

   const std::optional<pk::BoundingBox> bounds = pk::ComputeMeshBounds(scene, root, assets);
   REQUIRE(bounds);
   CheckVector(bounds->min, -0.3f, 0.0f, -0.2f);
   CheckVector(bounds->max, 0.3f, 1.8f, 0.2f);

   SECTION("Left out without a skeleton above it") {
      scene.Remove<pk::SkeletonPose>(armature);
      CHECK_FALSE(pk::ComputeMeshBounds(scene, root, assets));
   }
}
