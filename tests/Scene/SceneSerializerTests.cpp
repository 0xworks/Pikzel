#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <limits>
#include <map>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-6f;

// A project laid out as  <project>/Scenes/*.pkscene  and  <project>/Models/*.gltf. Nothing is
// created on disk except by the test that saves a file.
const std::filesystem::path s_ProjectDirectory = std::filesystem::absolute("SceneSerializerTestProject");
const std::filesystem::path s_SceneDirectory = s_ProjectDirectory / "Scenes";
const pk::AssetId s_RobotMesh{.High = 0x0123456789abcdefull, .Low = 0x0011223344556677ull};


// The engine's own components, which decide what scene files contain.
const pk::ComponentRegistry&
GetComponents() {
   static const pk::ComponentRegistry registry = [] {
      pk::ComponentRegistry components;
      pk::RegisterSceneComponents(components);
      return components;
   }();
   return registry;
}


std::vector<pk::Entity>
GetChildren(const pk::Scene& scene, const pk::Entity parent) {
   std::vector<pk::Entity> children;
   scene.ForEachChild(parent, [&children](const pk::Entity child) {
      children.push_back(child);
   });
   return children;
}


std::string
GetName(const pk::Scene& scene, const pk::Entity entity) {
   return scene.Get<pk::Name>(entity).Value;
}


void
CheckVectorsEqual(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}


// Light
//  └ Robot (scaled, rotated, with a child that has a mesh and an unnamed child)
//     ├ Body  (MeshInstance)
//     └ <unnamed>
// Sun (directional)
pk::Scene
CreateTestScene() {
   pk::Scene scene(1234);

   const pk::Entity lamp = scene.CreateEntity("Lamp");
   scene.Get<pk::Transform>(lamp).Translation = rtm::vector_set(0.0f, 2.5f, -1.0f);
   scene.Add<pk::Light>(lamp, pk::Light{.Type = pk::LightType::Spot, .Color = {1.0f, 0.5f, 0.25f}, .Intensity = 800.0f, .Range = 12.0f, .InnerConeAngle = 0.1f, .OuterConeAngle = 0.6f});

   const pk::Entity robot = scene.CreateEntity("Robot", lamp);
   pk::Transform& robotTransform = scene.Get<pk::Transform>(robot);
   robotTransform.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float> / 2.0f);
   robotTransform.Scale = rtm::vector_set(2.0f, 2.0f, 2.0f);

   const pk::Entity body = scene.CreateEntity("Body", robot);
   scene.Add<pk::MeshInstance>(body, pk::MeshInstance{.Mesh = s_RobotMesh});
   scene.CreateEntity(robot);

   const pk::Entity sun = scene.CreateEntity("Sun");
   scene.Add<pk::Light>(sun, pk::Light{.Type = pk::LightType::Directional, .Intensity = 100'000.0f});
   return scene;
}


pk::Entity
FindByName(const pk::Scene& scene, const std::string& name) {
   pk::Entity found;
   scene.Each<const pk::Name>([&](const pk::Entity entity, const pk::Name& entityName) {
      if (entityName.Value == name) {
         found = entity;
      }
   });
   REQUIRE_FALSE(found.IsNull());
   return found;
}


// A minimal scene file around the given entities array.
std::string
MakeSceneFile(const std::string& entities, const int version = 2) {
   return std::format(R"({{"format": "Pikzel Scene", "version": {}, "entities": {}}})", version, entities);
}

}


TEST_CASE("Saving and loading a scene preserves its entities and components", "[Scene][Serialization]") {
   const pk::Scene original = CreateTestScene();
   const pk::Scene loaded = pk::DeserializeScene(pk::SerializeScene(original, GetComponents(), s_SceneDirectory), GetComponents(), s_SceneDirectory);

   REQUIRE(loaded.GetEntityCount() == original.GetEntityCount());

   // Every entity keeps its Id, its parent and its name (or lack of one).
   original.Each<const pk::Id>([&](const pk::Entity entity, const pk::Id& id) {
      const pk::Entity copy = loaded.FindEntity(id);
      REQUIRE_FALSE(copy.IsNull());
      const pk::Entity parent = original.GetParent(entity);
      const pk::Entity copyParent = loaded.GetParent(copy);
      CHECK(parent.IsNull() == copyParent.IsNull());
      if (!parent.IsNull() && !copyParent.IsNull()) {
         CHECK(original.Get<const pk::Id>(parent) == loaded.Get<pk::Id>(copyParent));
      }
      CHECK(original.Has<pk::Name>(entity) == loaded.Has<pk::Name>(copy));
   });

   const pk::Entity lamp = FindByName(loaded, "Lamp");
   CheckVectorsEqual(loaded.Get<pk::Transform>(lamp).Translation, 0.0f, 2.5f, -1.0f);
   REQUIRE(loaded.Has<pk::Light>(lamp));
   const pk::Light& spot = loaded.Get<pk::Light>(lamp);
   CHECK(spot.Type == pk::LightType::Spot);
   CHECK(spot.Color == std::array{1.0f, 0.5f, 0.25f});
   CHECK(spot.Intensity == 800.0f);
   CHECK(spot.Range == 12.0f);
   CHECK(spot.InnerConeAngle == 0.1f);
   CHECK(spot.OuterConeAngle == 0.6f);

   const pk::Light& sun = loaded.Get<pk::Light>(FindByName(loaded, "Sun"));
   CHECK(sun.Type == pk::LightType::Directional);
   CHECK_FALSE(sun.Range.has_value());

   // Children keep their order.
   const pk::Entity robot = FindByName(loaded, "Robot");
   const std::vector<pk::Entity> children = GetChildren(loaded, robot);
   REQUIRE(children.size() == 2);
   CHECK(GetName(loaded, children[0]) == "Body");
   CHECK_FALSE(loaded.Has<pk::Name>(children[1]));

   REQUIRE(loaded.Has<pk::MeshInstance>(children[0]));
   CHECK(loaded.Get<pk::MeshInstance>(children[0]).Mesh == s_RobotMesh);

   // World transforms are computed on load: Body is at the origin of Robot, which is at the
   // Lamp's position.
   const rtm::matrix3x4f& bodyWorld = loaded.Get<pk::WorldTransform>(children[0]).Matrix;
   CheckVectorsEqual(bodyWorld.w_axis, 0.0f, 2.5f, -1.0f);
   CheckVectorsEqual(bodyWorld.x_axis, 0.0f, 0.0f, -2.0f);
}


TEST_CASE("Sky lights are saved with their panorama and sky", "[Scene][Serialization]") {
   pk::Scene original;
   const pk::SkyLight skyLight{.Panorama = s_RobotMesh, .Type = pk::SkyType::Atmosphere, .SkyColor = {0.1f, 0.2f, 0.3f}, .GroundColor = {0.4f, 0.5f, 0.6f}, .Intensity = 1234.0f, .IsBackgroundVisible = false, .AirDensity = 1.5f, .Haze = 3.0f};
   original.Add<pk::SkyLight>(original.CreateEntity("Sky"), skyLight);
   original.Add<pk::SkyLight>(original.CreateEntity("Default"));

   const pk::Scene loaded = pk::DeserializeScene(pk::SerializeScene(original, GetComponents(), s_SceneDirectory), GetComponents(), s_SceneDirectory);
   const pk::SkyLight& sky = loaded.Get<pk::SkyLight>(FindByName(loaded, "Sky"));
   CHECK(sky.Panorama == skyLight.Panorama);
   CHECK(sky.Type == pk::SkyType::Atmosphere);
   CHECK(sky.AirDensity == skyLight.AirDensity);
   CHECK(sky.Haze == skyLight.Haze);
   CHECK(sky.SkyColor == skyLight.SkyColor);
   CHECK(sky.GroundColor == skyLight.GroundColor);
   CHECK(sky.Intensity == skyLight.Intensity);
   CHECK_FALSE(sky.IsBackgroundVisible);
   // No panorama is saved as none, not as a null id that fails to load.
   CHECK(loaded.Get<pk::SkyLight>(FindByName(loaded, "Default")).Panorama.IsNull());
}


TEST_CASE("Mesh instances are saved with their material overrides, and none when they have none", "[Scene][Serialization]") {
   const pk::AssetId red{.High = 1, .Low = 2};
   pk::Scene original;
   original.Add<pk::MeshInstance>(original.CreateEntity("Painted"), pk::MeshInstance{.Mesh = s_RobotMesh, .Materials = {{}, {.Material = red}}});
   original.Add<pk::MeshInstance>(original.CreateEntity("Plain"), pk::MeshInstance{.Mesh = s_RobotMesh});

   const std::string text = pk::SerializeScene(original, GetComponents(), s_SceneDirectory);
   const pk::Scene loaded = pk::DeserializeScene(text, GetComponents(), s_SceneDirectory);
   const pk::MeshInstance& painted = loaded.Get<pk::MeshInstance>(FindByName(loaded, "Painted"));
   CHECK(painted.Materials == original.Get<pk::MeshInstance>(FindByName(original, "Painted")).Materials);
   CHECK_FALSE(pk::FindMaterialOverride(painted, 0));
   CHECK(pk::FindMaterialOverride(painted, 1) == red);
   CHECK_FALSE(pk::FindMaterialOverride(painted, 2));
   CHECK(loaded.Get<pk::MeshInstance>(FindByName(loaded, "Plain")).Materials.empty());
}


TEST_CASE("Cameras are saved with their lens, exposure and bloom settings and whether they are primary", "[Scene][Serialization]") {
   pk::Scene original;
   const pk::Camera camera{.VerticalFov = 0.8f, .NearDistance = 0.05f, .Ev100 = 12.5f, .IsAutoExposureEnabled = true, .ExposureCompensation = -0.5f, .MinEv100 = 1.0f, .MaxEv100 = 14.0f, .BloomStrength = 0.25f, .IsPrimary = true};
   original.Add<pk::Camera>(original.CreateEntity("Camera"), camera);

   const pk::Scene loaded = pk::DeserializeScene(pk::SerializeScene(original, GetComponents(), s_SceneDirectory), GetComponents(), s_SceneDirectory);
   const pk::Camera& loadedCamera = loaded.Get<pk::Camera>(FindByName(loaded, "Camera"));
   CHECK_THAT(loadedCamera.VerticalFov, WithinAbs(camera.VerticalFov, s_Tolerance));
   CHECK_THAT(loadedCamera.NearDistance, WithinAbs(camera.NearDistance, s_Tolerance));
   CHECK_THAT(loadedCamera.Ev100, WithinAbs(camera.Ev100, s_Tolerance));
   CHECK(loadedCamera.IsAutoExposureEnabled);
   CHECK_THAT(loadedCamera.ExposureCompensation, WithinAbs(camera.ExposureCompensation, s_Tolerance));
   CHECK_THAT(loadedCamera.MinEv100, WithinAbs(camera.MinEv100, s_Tolerance));
   CHECK_THAT(loadedCamera.MaxEv100, WithinAbs(camera.MaxEv100, s_Tolerance));
   CHECK_THAT(loadedCamera.BloomStrength, WithinAbs(camera.BloomStrength, s_Tolerance));
   CHECK(loadedCamera.IsPrimary);
}


TEST_CASE("Skeletons and Animators are saved without their runtime state", "[Scene][Serialization]") {
   pk::Scene original;
   const pk::Entity character = original.CreateEntity("Character");
   const pk::Entity armature = original.CreateEntity("Armature", character);
   original.Add<pk::SkeletonPose>(armature, pk::SkeletonPose{.Skeleton = s_RobotMesh, .ModelPose = {rtm::vqv_identity()}, .PoseSkeleton = s_RobotMesh});
   original.Add<pk::Animator>(character, pk::Animator{.Speed = 2.0f, .IsLooping = false, .Inputs = {{"speed", 1.5f}, {"lean", -0.25f}}, .ClipInputs = {{"walk", s_RobotMesh}, {"none", pk::AssetId{}}}, .Time = 0.5f});

   const std::string text = pk::SerializeScene(original, GetComponents(), s_SceneDirectory);
   const pk::Scene loaded = pk::DeserializeScene(text, GetComponents(), s_SceneDirectory);
   const pk::SkeletonPose& pose = loaded.Get<pk::SkeletonPose>(FindByName(loaded, "Armature"));
   CHECK(pose.Skeleton == s_RobotMesh);
   CHECK(pose.ModelPose.empty());
   CHECK(pose.PoseSkeleton.IsNull());
   const pk::Animator& animator = loaded.Get<pk::Animator>(FindByName(loaded, "Character"));
   CHECK(animator.Clip.IsNull());
   CHECK(animator.Speed == 2.0f);
   CHECK_FALSE(animator.IsLooping);
   CHECK(animator.Time == 0.0f);
   // Graph input values are saved by name, sorted, so the file does not depend on the order
   // they were set in.
   CHECK(animator.Inputs == std::map<std::string, float>{{"lean", -0.25f}, {"speed", 1.5f}});
   CHECK(animator.ClipInputs == std::map<std::string, pk::AssetId>{{"none", pk::AssetId{}}, {"walk", s_RobotMesh}});
   CHECK_THAT(text, ContainsSubstring(R"("inputs": {
)"));
   CHECK(text.find(R"("lean": -0.25)") < text.find(R"("speed": 1.5)"));
}


TEST_CASE("Sockets are saved with their joint, without the joint's transform", "[Scene][Serialization]") {
   pk::Scene original;
   const pk::Entity armature = original.CreateEntity("Armature");
   const pk::Entity sword = original.CreateEntity("Sword", armature);
   original.Add<pk::Socket>(sword, pk::Socket{.Joint = "RightHand", .JointTransform = {.Translation = rtm::vector_set(1.0f, 2.0f, 3.0f)}});

   const pk::Scene loaded = pk::DeserializeScene(pk::SerializeScene(original, GetComponents(), s_SceneDirectory), GetComponents(), s_SceneDirectory);
   const pk::Socket& socket = loaded.Get<pk::Socket>(FindByName(loaded, "Sword"));
   CHECK(socket.Joint == "RightHand");
   CHECK(rtm::vector_get_x(socket.JointTransform.Translation) == 0.0f);
}


TEST_CASE("An Animator's Vector3 and Quaternion input values are saved", "[Scene][Serialization]") {
   pk::Scene original;
   const pk::Entity character = original.CreateEntity("Character");
   pk::Animator& saved = original.Add<pk::Animator>(character);
   saved.Vector3Inputs["reach"] = rtm::vector_set(1.0f, 2.5f, -3.0f);
   const rtm::quatf grip = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f);
   saved.QuaternionInputs["grip"] = grip;

   const pk::Scene loaded = pk::DeserializeScene(pk::SerializeScene(original, GetComponents(), s_SceneDirectory), GetComponents(), s_SceneDirectory);
   const pk::Animator& animator = loaded.Get<pk::Animator>(FindByName(loaded, "Character"));
   REQUIRE(animator.Vector3Inputs.size() == 1);
   CHECK(rtm::vector_distance3(animator.Vector3Inputs.at("reach"), rtm::vector_set(1.0f, 2.5f, -3.0f)) < 1e-6f);
   REQUIRE(animator.QuaternionInputs.size() == 1);
   CHECK(std::abs(rtm::quat_dot(animator.QuaternionInputs.at("grip"), grip)) > 0.99999f);
}


TEST_CASE("Saving an unchanged scene gives an identical file", "[Scene][Serialization]") {
   // The loaded scene's entities are created in a different order, and so sit in different
   // storage slots, from the original's. The file must not depend on that.
   const std::string first = pk::SerializeScene(CreateTestScene(), GetComponents(), s_SceneDirectory);
   const std::string second = pk::SerializeScene(pk::DeserializeScene(first, GetComponents(), s_SceneDirectory), GetComponents(), s_SceneDirectory);
   CHECK(first == second);
}


TEST_CASE("The order of roots and siblings is saved", "[Scene][Serialization][Order]") {
   pk::Scene scene;
   const pk::Entity c = scene.CreateEntityWithId({3});
   const pk::Entity a = scene.CreateEntityWithId({1});
   scene.CreateEntityWithId({2});
   scene.CreateEntityWithId({20}, a);
   const pk::Entity child = scene.CreateEntityWithId({10}, a);
   scene.PlaceChild(c, {}, a);
   scene.PlaceChild(child, a, {});

   const std::string text = pk::SerializeScene(scene, GetComponents(), s_SceneDirectory);
   const pk::Scene loaded = pk::DeserializeScene(text, GetComponents(), s_SceneDirectory);
   std::vector<uint64_t> roots;
   loaded.ForEachRoot([&](const pk::Entity root) {
      roots.push_back(loaded.Get<pk::Id>(root).Value);
   });
   CHECK(roots == std::vector<uint64_t>{1, 3, 2});
   std::vector<uint64_t> children;
   loaded.ForEachChild(loaded.FindEntity({1}), [&](const pk::Entity entity) {
      children.push_back(loaded.Get<pk::Id>(entity).Value);
   });
   CHECK(children == std::vector<uint64_t>{10, 20});
   CHECK(pk::SerializeScene(loaded, GetComponents(), s_SceneDirectory) == text);
}


TEST_CASE("Scene files store Ids and asset ids as text", "[Scene][Serialization]") {
   const pk::Scene scene = CreateTestScene();
   const std::string text = pk::SerializeScene(scene, GetComponents(), s_SceneDirectory);

   CHECK_THAT(text, ContainsSubstring(R"("format": "Pikzel Scene")"));
   CHECK_THAT(text, ContainsSubstring(std::format(R"("id": "{}")", scene.Get<const pk::Id>(FindByName(scene, "Lamp")))));
   CHECK_THAT(text, ContainsSubstring(R"("mesh": "0123456789abcdef0011223344556677")"));
   // Floats are written in their shortest form.
   CHECK_THAT(text, ContainsSubstring("0.1,"));

   // Parents come before their children.
   CHECK(text.find(R"("value": "Lamp")") < text.find(R"("value": "Robot")"));
   CHECK(text.find(R"("value": "Robot")") < text.find(R"("value": "Body")"));
}


TEST_CASE("Loading a scene file whose children come before their parents", "[Scene][Serialization]") {
   const pk::Scene scene = pk::DeserializeScene(MakeSceneFile(R"([
      {"id": "2", "parent": "1", "components": {"Name": {"value": "First child"}}},
      {"id": "3", "parent": "1", "components": {"Name": {"value": "Second child"}}},
      {"id": "1", "components": {"Name": {"value": "Parent"}, "Transform": {"translation": [1, 2, 3]}}}
   ])"),
                                                GetComponents(), s_SceneDirectory);

   const pk::Entity parent = scene.FindEntity({1});
   const std::vector<pk::Entity> children = GetChildren(scene, parent);
   REQUIRE(children.size() == 2);
   CHECK(GetName(scene, children[0]) == "First child");
   CHECK(GetName(scene, children[1]) == "Second child");

   // Fields left out keep their defaults.
   const pk::Transform& transform = scene.Get<pk::Transform>(parent);
   CheckVectorsEqual(transform.Translation, 1.0f, 2.0f, 3.0f);
   CheckVectorsEqual(transform.Scale, 1.0f, 1.0f, 1.0f);
   CheckVectorsEqual(scene.Get<pk::WorldTransform>(children[0]).Matrix.w_axis, 1.0f, 2.0f, 3.0f);
}


TEST_CASE("Loading skips unknown components and fields", "[Scene][Serialization]") {
   const pk::Scene scene = pk::DeserializeScene(MakeSceneFile(R"([
      {"id": "a", "flavour": "strange", "components": {"Name": {"value": "Thing", "colour": "blue"}, "Teleporter": {"target": "b"}}}
   ])"),
                                                GetComponents(), s_SceneDirectory);

   REQUIRE(scene.GetEntityCount() == 1);
   CHECK(GetName(scene, scene.FindEntity({0xa})) == "Thing");
}


TEST_CASE("Components saved under a former name load, and are saved under the current one", "[Scene][Serialization]") {
   // SkyLight was called Environment, and scenes saved before the rename say so.
   const pk::Scene scene = pk::DeserializeScene(MakeSceneFile(R"([
      {"id": "a", "components": {"Name": {"value": "Sky"}, "Environment": {"intensity": 250.0, "isBackgroundVisible": false}}}
   ])"),
                                                GetComponents(), s_SceneDirectory);

   const pk::SkyLight& skyLight = scene.Get<pk::SkyLight>(scene.FindEntity({0xa}));
   CHECK(skyLight.Intensity == 250.0f);
   // Saved before there was a sky type: a gradient, as every sky without a panorama was then.
   CHECK(skyLight.Type == pk::SkyType::Gradient);
   CHECK_FALSE(skyLight.IsBackgroundVisible);

   const std::string text = pk::SerializeScene(scene, GetComponents(), s_SceneDirectory);
   CHECK_THAT(text, ContainsSubstring(R"("SkyLight": {)"));
   CHECK_THAT(text, !ContainsSubstring("Environment"));
}


TEST_CASE("Loading rejects invalid scene files", "[Scene][Serialization]") {
   const auto check = [](const std::string& text, const std::string& expectedMessage) {
      CHECK_THROWS_WITH(pk::DeserializeScene(text, GetComponents(), s_SceneDirectory), ContainsSubstring(expectedMessage));
   };

   check("{ not json", "not valid JSON");
   check(R"({"format": "Some Other Thing", "version": 1, "entities": []})", "not a scene file");
   check(R"({"format": "Pikzel Scene", "version": 999, "entities": []})", "version 999");
   check(MakeSceneFile(R"([{"components": {}}])"), "'id' is missing");
   check(MakeSceneFile(R"([{"id": 5}])"), "must be a string");
   check(MakeSceneFile(R"([{"id": "0"}])"), "zero");
   check(MakeSceneFile(R"([{"id": "xyz"}])"), "not a valid Id");
   check(MakeSceneFile(R"([{"id": "1"}, {"id": "1"}])"), "more than one entity");
   check(MakeSceneFile(R"([{"id": "1", "parent": "2"}])"), "not in the file");
   check(MakeSceneFile(R"([{"id": "1", "parent": "1"}])"), "cycle");
   check(MakeSceneFile(R"([{"id": "1", "parent": "2"}, {"id": "2", "parent": "1"}])"), "cycle");
   check(MakeSceneFile(R"([{"id": "1", "components": {"Transform": {"scale": [1, 2]}}}])"), "Transform.scale");
   check(MakeSceneFile(R"([{"id": "1", "components": {"Transform": {"rotation": [0, 0, 0, 0]}}}])"), "must not be zero");
   check(MakeSceneFile(R"([{"id": "1", "components": {"Light": {"type": "Laser"}}}])"), "Light.type");
   check(MakeSceneFile(R"([{"id": "1", "components": {"MeshInstance": {}}}])"), "MeshInstance.mesh");
   check(MakeSceneFile(R"([{"id": "1", "components": {"MeshInstance": {"mesh": "not an id"}}}])"), "MeshInstance.mesh");
   check(MakeSceneFile(R"([{"id": "1", "components": {"Animator": {"inputs": [1, 2]}}}])"), "Animator.inputs");
   check(MakeSceneFile(R"([{"id": "1", "components": {"Animator": {"inputs": {"speed": "fast"}}}}])"), "Animator.inputs.speed");

   // Errors say which entity they are in.
   check(MakeSceneFile(R"([{"id": "1"}, {"id": "2", "components": {"Light": {"intensity": "bright"}}}])"), "entity 1 (id 2)");
}


TEST_CASE("Saving a scene to a file and loading it back", "[Scene][Serialization]") {
   const std::filesystem::path path = s_SceneDirectory / "Test.pkscene";
   std::filesystem::create_directories(s_SceneDirectory);

   pk::SaveScene(CreateTestScene(), GetComponents(), path);
   const pk::Scene loaded = pk::LoadScene(path, GetComponents());
   CHECK(loaded.GetEntityCount() == 5);

   CHECK(loaded.Get<pk::MeshInstance>(FindByName(loaded, "Body")).Mesh == s_RobotMesh);

   CHECK_THROWS_WITH(pk::LoadScene(s_SceneDirectory / "Missing.pkscene", GetComponents()), ContainsSubstring("Missing.pkscene"));

   std::filesystem::remove_all(s_ProjectDirectory);
}


TEST_CASE("Version 1 mesh instances, which referred to model files, are skipped", "[Scene][Serialization]") {
   const pk::Scene scene = pk::DeserializeScene(MakeSceneFile(R"([
      {"id": "1", "components": {"Name": {"value": "Body"}, "MeshInstance": {"model": "../Models/Robot.gltf", "meshIndex": 3}}}
   ])",
                                                              1),
                                                GetComponents(), s_SceneDirectory);

   const pk::Entity body = scene.FindEntity({1});
   CHECK(GetName(scene, body) == "Body");
   CHECK_FALSE(scene.Has<pk::MeshInstance>(body));
}


namespace {

struct Document {
   std::filesystem::path File;
};

}


TEST_CASE("Path fields are saved relative to the scene file", "[Scene][Serialization]") {
   pk::ComponentRegistry registry;
   pk::RegisterSceneComponents(registry);
   registry.Register<Document>("Document").Field<&Document::File>("file");

   pk::Scene scene;
   const pk::Entity entity = scene.CreateEntity("Notes");
   scene.Add<Document>(entity, Document{.File = s_ProjectDirectory / "Docs" / "Notes.txt"});

   const std::string text = pk::SerializeScene(scene, registry, s_SceneDirectory);
   CHECK_THAT(text, ContainsSubstring(R"("file": "../Docs/Notes.txt")"));

   const pk::Scene loaded = pk::DeserializeScene(text, registry, s_SceneDirectory);
   CHECK(loaded.Get<Document>(FindByName(loaded, "Notes")).File == s_ProjectDirectory / "Docs" / "Notes.txt");
}


// As gameplay code that divides by zero may leave them. Every field type is covered by
// Core/FieldSerializationTests.cpp.
TEST_CASE("A scene holding numbers JSON cannot hold still saves a file that loads", "[Scene][Serialization]") {
   constexpr float infinity = std::numeric_limits<float>::infinity();
   constexpr float nan = std::numeric_limits<float>::quiet_NaN();
   pk::Scene scene;
   const pk::Entity entity = scene.CreateEntity("Lamp");
   scene.Get<pk::Transform>(entity) = {.Translation = rtm::vector_set(1.0f, nan, 3.0f), .Rotation = rtm::quat_set(nan, nan, nan, nan)};
   scene.Add<pk::Light>(entity, pk::Light{.Color = {1.0f, infinity, 0.5f}, .Intensity = infinity});
   scene.Add<pk::Animator>(entity, pk::Animator{.Inputs = {{"speed", nan}}});

   pk::Scene loaded;
   REQUIRE_NOTHROW(loaded = pk::DeserializeScene(pk::SerializeScene(scene, GetComponents(), s_SceneDirectory), GetComponents(), s_SceneDirectory));
   const pk::Entity lamp = FindByName(loaded, "Lamp");
   const pk::Transform& transform = loaded.Get<pk::Transform>(lamp);
   CHECK(rtm::vector_all_near_equal3(transform.Translation, rtm::vector_set(1.0f, 0.0f, 3.0f), 0.0f));
   CHECK(rtm::quat_near_equal(transform.Rotation, rtm::quat_identity(), 0.0f));
   CHECK(loaded.Get<pk::Light>(lamp).Intensity == std::numeric_limits<float>::max());
   CHECK(loaded.Get<pk::Light>(lamp).Color == std::array{1.0f, std::numeric_limits<float>::max(), 0.5f});
   CHECK(loaded.Get<pk::Animator>(lamp).Inputs.at("speed") == 0.0f);
}
