#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/AssetReferences.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>
#include <rtm/vector4f.h>

#include <format>
#include <memory>
#include <string>
#include <vector>

// Scripts that reshape the scene: moving entities in the hierarchy, spawning prefabs, and playing
// sounds, with the test script assembly (tests/Scripting/TestScripts/HierarchyTestScripts.cs).

using namespace Pikzel;
using Catch::Matchers::Equals;
using Catch::Matchers::WithinAbs;

namespace {

constexpr AssetId s_BulletPrefab = {.High = 0xb0, .Low = 0x11e7};


struct HierarchyFixture {
   ScriptHost host;
   TemporaryDirectory directory{"ScriptHierarchyTests"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, {}};

   HierarchyFixture() {
      REQUIRE(host.LoadGameAssembly(Filesystem::GetExecutableDirectory() / "TestScripts" / "TestScripts.dll"));
      world.AddGameplaySystem(std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets));
   }

   Scene& GetScene() {
      return world.GetScene();
   }

   Entity AddScripted(const std::string& name, const std::string& className, const std::string& fields = {}) {
      const Entity entity = GetScene().CreateEntity(name);
      GetScene().Add<Script>(entity, Script{.ClassName = className, .Fields = fields});
      return entity;
   }

   void Frame() {
      world.Update({}, 1.0f / 60.0f);
   }

   // A prefab of a weightless ball named Bullet, with a child named Tip, given to the asset
   // manager as a compiled prefab is.
   void AddBulletPrefab() {
      Scene prefab;
      const Entity bullet = prefab.CreateEntity("Bullet");
      prefab.Add<Collider>(bullet, Collider{.Shape = ColliderShape::Sphere, .Radius = 0.1f});
      prefab.Add<RigidBody>(bullet, RigidBody{.GravityScale = 0.0f});
      prefab.CreateEntity("Tip", bullet);
      assets.Add<PrefabAsset>(s_BulletPrefab, PrefabAsset{.name = "Bullet", .text = SerializeScene(prefab, GetScriptTestComponents(), {})});
   }

   // The root entity named name, or null.
   Entity FindRoot(const std::string& name) {
      Entity found;
      GetScene().Each<const Name>([&](const Entity entity, const Name& entityName) {
         if (entityName.Value == name && GetScene().GetParent(entity).IsNull()) {
            found = entity;
         }
      });
      return found;
   }
};

}


TEST_CASE("Scripts read the hierarchy and move entities in it", "[Scripting]") {
   HierarchyFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   const Entity holder = fixture.AddScripted("Holder", "Tests.HierarchyScript");
   const Entity hand = scene.CreateEntity("Hand", holder);
   scene.Get<Transform>(hand).Translation = rtm::vector_set(1.0f, 0.0f, 0.0f);
   const Entity item = scene.CreateEntity("Item");
   scene.Get<Transform>(item).Translation = rtm::vector_set(0.0f, 2.0f, 0.0f);
   const Entity crowd = scene.CreateEntity("Crowd");
   // More children than GetChildren first asks for.
   for (int i = 0; i < 20; ++i) {
      scene.CreateEntity(std::format("C{}", i), crowd);
   }

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Hierarchy "), Equals(std::vector<std::string>{
                                                    "Hierarchy children=Hand handParent='Holder' rootParent='' missing=True",
                                                    // Kept where it was in the world: its Transform is now relative to the hand.
                                                    "Hierarchy kept parent='Hand' world=(0,2,0) local=(-1,2,0)",
                                                    // Kept its Transform, so moved by the hand's offset.
                                                    "Hierarchy moved parent='' world=(-1,2,0)",
                                                    "Hierarchy cycle parent=''",
                                                    "Hierarchy crowd=20 last='C19'",
                                                 }));
   CHECK(capture.Contains("would make the hierarchy a cycle"));
   CHECK(scene.GetParent(item).IsNull());
   CHECK(scene.GetParent(holder).IsNull());
}


TEST_CASE("Scripts instantiate prefabs, and fire what they spawn", "[Scripting]") {
   HierarchyFixture fixture;
   const LogCapture capture;
   fixture.AddBulletPrefab();
   const std::string fields = SetScriptField({}, "Bullet", {.type = ScriptFieldType::Prefab, .value = s_BulletPrefab});
   const Entity gun = fixture.AddScripted("Gun", "Tests.PrefabScript", fields);

   fixture.Frame();
   // The script's own lines, not the engine's error, which also mentions a Prefab.
   std::vector<std::string> lines = capture.GetMessages("Prefab ");
   std::erase_if(lines, [](const std::string& line) {
      return !line.starts_with("Prefab ");
   });
   CHECK_THAT(lines, Equals(std::vector<std::string>{
                        "Prefab spawned name='Bullet' at=(0,5,0) children=Tip parent=''",
                        "Prefab child name='Bullet' parent='Gun'",
                        "Prefab null=True",
                     }));
   CHECK(capture.Contains("names no prefab"));

   // The velocity set in the frame it was spawned carried it along X, before its body was built.
   const Entity bullet = fixture.FindRoot("Bullet");
   REQUIRE_FALSE(bullet.IsNull());
   for (int frame = 0; frame < 30; ++frame) {
      fixture.Frame();
   }
   const rtm::vector4f position = fixture.GetScene().Get<Transform>(bullet).Translation;
   CHECK_THAT(rtm::vector_get_x(position), WithinAbs(5.0f, 0.3f));
   CHECK_THAT(rtm::vector_get_y(position), WithinAbs(5.0f, 0.01f));

   bool hasChild = false;
   fixture.GetScene().ForEachChild(gun, [&](const Entity child) {
      hasChild = hasChild || fixture.GetScene().Get<Name>(child).Value == "Bullet";
   });
   CHECK(hasChild);

   SECTION("A prefab that cannot be loaded is reported once, and spawns nothing") {
      const LogCapture missing;
      const std::string badFields = SetScriptField({}, "Bullet", {.type = ScriptFieldType::Prefab, .value = AssetId{.High = 1, .Low = 2}});
      fixture.AddScripted("Broken", "Tests.PrefabScript", badFields);
      fixture.Frame();
      CHECK(missing.GetMessages("Prefab spawned name=''").size() == 1);
      CHECK(missing.GetMessages("cannot be loaded").size() == 1);
   }
}


TEST_CASE("Script Prefab fields are saved as asset ids, and are the scene's dependencies", "[Scripting]") {
   const std::string fields = SetScriptField({}, "Bullet", {.type = ScriptFieldType::Prefab, .value = s_BulletPrefab});
   CHECK(fields == R"({"Bullet":{"type":"Prefab","value":"00000000000000b000000000000011e7"}})");
   const auto entries = ReadScriptFields(fields);
   REQUIRE(entries);
   REQUIRE(entries->size() == 1);
   REQUIRE(entries->front().value);
   CHECK(std::get<Guid>(entries->front().value->value) == s_BulletPrefab);

   // None is written as "", as an entity field's none is.
   CHECK(SetScriptField({}, "Bullet", MakeDefaultScriptFieldValue(ScriptFieldType::Prefab)) == R"({"Bullet":{"type":"Prefab","value":""}})");

   Scene scene;
   scene.Add<Script>(scene.CreateEntity("Gun"), Script{.ClassName = "Tests.PrefabScript", .Fields = fields});
   CHECK_THAT(ListAssetReferences(scene, GetScriptTestComponents()), Equals(std::vector<AssetId>{s_BulletPrefab}));

   SECTION("The class describes the field as a Prefab, with none as its default") {
      ScriptHost host;
      REQUIRE(host.LoadGameAssembly(Filesystem::GetExecutableDirectory() / "TestScripts" / "TestScripts.dll"));
      const auto& classes = host.GetScriptClassDescriptions();
      const auto found = std::ranges::find(classes, "Tests.PrefabScript", &ScriptClassDescription::name);
      REQUIRE(found != classes.end());
      const ScriptFieldDescription* field = found->FindField("Bullet");
      REQUIRE(field != nullptr);
      CHECK(field->type == ScriptFieldType::Prefab);
      CHECK(field->defaultValue == MakeDefaultScriptFieldValue(ScriptFieldType::Prefab));
   }
}


TEST_CASE("Scripts play AudioEmitters", "[Scripting][Audio]") {
   HierarchyFixture fixture;
   const LogCapture capture;
   fixture.GetScene().Add<AudioEmitter>(fixture.GetScene().CreateEntity("Speaker"));
   fixture.AddScripted("Microphone", "Tests.AudioScript");

   fixture.Frame();
   fixture.Frame();
   // The test world has no audio device, so the audio system has no mixer and drops each request
   // as it is made: the script reaches the emitter, but nothing plays.
   CHECK_THAT(capture.GetMessages("Audio "), Equals(std::vector<std::string>{"Audio was=False now=False", "Audio was=False now=False"}));
   // The script's own entity has no AudioEmitter: reported once.
   CHECK(capture.GetMessages("which it does not have").size() == 1);
   // A one-shot of no clip is refused, each time.
   CHECK(capture.GetMessages("names no clip").size() == 2);
}


TEST_CASE("Scripts set the audio buses' volumes", "[Scripting][Audio]") {
   HierarchyFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Options", "Tests.AudioBusScript");

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Bus "), Equals(std::vector<std::string>{"Bus volume=0.5 muted=True effects=1 False"}));
   // A volume below zero is refused.
   CHECK(capture.GetMessages("negative or not finite").size() == 1);
}
