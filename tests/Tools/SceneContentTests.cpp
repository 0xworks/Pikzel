#include "PikzelContent/SceneContent.h"
#include "ContentTestUtils.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Prefab.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <rtm/vector4f.h>

#include <format>
#include <stdexcept>
#include <string>
#include <string_view>

namespace pk = Pikzel;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {

struct SceneFixture : ContentFixture {
   pk::Scene scene;

   std::string Edit(const std::string_view script) {
      pk::SceneEditor editor(scene, components, lookup, {});
      std::string output;
      for (const pk::ScriptedEdit& edit : pk::ParseEditScript(script)) {
         output += editor.Apply(edit.edit);
      }
      editor.Finish();
      return output;
   }

   std::string Query(const std::string_view target) {
      return pk::QueryScene(scene, components, pk::ParseTarget(target), {});
   }

   void CheckRefused(const std::string_view script, const std::string& reason) {
      INFO(script);
      CHECK_THROWS_MATCHES(Edit(script), std::runtime_error, MessageMatches(ContainsSubstring(reason)));
   }
};

}


TEST_CASE_METHOD(SceneFixture, "An outline shows a scene's hierarchy", "[tools][content]") {
   const pk::Entity room = scene.CreateEntityWithId(pk::Id{0x10});
   scene.Add<pk::Name>(room, "Room");
   const pk::Entity lamp = scene.CreateEntityWithId(pk::Id{0x5}, room);
   scene.Add<pk::Name>(lamp, "Lamp");
   scene.Add<pk::Light>(lamp);
   scene.Add<pk::Script>(lamp).ClassName = "Game.Flicker";
   scene.CreateEntityWithId(pk::Id{0x2});

   CHECK(pk::OutlineScene(scene, components) == "(no name)  0000000000000002\n"
                                                "Room  0000000000000010\n"
                                                "   Lamp  0000000000000005  Light, Script(Game.Flicker)\n");
}


TEST_CASE_METHOD(SceneFixture, "A query names entities, components, fields and parts of fields", "[tools][content]") {
   const pk::Entity player = scene.CreateEntityWithId(pk::Id{0x1});
   scene.Add<pk::Name>(player, "Player");
   scene.Add<pk::Animator>(player).Inputs["Speed"] = 0.1f;

   CHECK(Query("Player:Animator.inputs.Speed") == "{\"entity\":\"Player\",\"id\":\"0000000000000001\",\"Animator.inputs.Speed\":0.1}\n");
   CHECK(Query("0000000000000001:Name") == "{\"entity\":\"Player\",\"id\":\"0000000000000001\",\"Name\":{\"value\":\"Player\"}}\n");
   CHECK_THAT(Query("Player"), ContainsSubstring("\"Transform\":{\"translation\":[0.0,0.0,0.0]"));
   CHECK_THROWS_AS(Query("Player:Animator.inputs.Height"), std::runtime_error);
   CHECK_THROWS_AS(Query("Player:Light"), std::runtime_error);
   CHECK_THROWS_AS(Query("Nobody"), std::runtime_error);
}


TEST_CASE_METHOD(SceneFixture, "A script of edits builds an entity", "[tools][content]") {
   Edit("# A lamp in a room.\r\n"
        "add \"Living Room\"\n"
        "\n"
        "add Lamp \"Living Room\"\n"
        "add Lamp:Light\n"
        "set Lamp:Light.type Spot\n"
        "set Lamp:Light.range 12\n"
        "set Lamp:Transform.translation 1, 2.5, -3\n"
        "set Lamp:Name.value Lamp # 2\n");

   pk::Entity lamp;
   scene.Each<const pk::Light>([&](const pk::Entity entity, const pk::Light&) {
      lamp = entity;
   });
   REQUIRE(!lamp.IsNull());
   CHECK(scene.Get<pk::Name>(lamp).Value == "Lamp # 2");
   CHECK(scene.Get<pk::Name>(scene.GetParent(lamp)).Value == "Living Room");
   CHECK(scene.Get<pk::Light>(lamp).Type == pk::LightType::Spot);
   CHECK(scene.Get<pk::Light>(lamp).Range == 12.0f);
   CHECK(rtm::vector_all_near_equal3(scene.Get<pk::Transform>(lamp).Translation, rtm::vector_set(1.0f, 2.5f, -3.0f), 0.0f));
}


TEST_CASE_METHOD(SceneFixture, "Assets are named by path, by name and by id", "[tools][content]") {
   Edit("add Crate\n"
        "add Crate:MeshInstance\n"
        "set Crate:MeshInstance.mesh Models/Crate.glb\n"
        "set Crate:MeshInstance.materials.0.material Models\\Crate.glb:Wood\n");
   const pk::Entity crate = scene.FindEntity([&] {
      pk::Id id;
      scene.Each<const pk::Id, const pk::MeshInstance>([&](pk::Entity, const pk::Id& found, const pk::MeshInstance&) {
         id = found;
      });
      return id;
   }());
   pk::MeshInstance& mesh = scene.Get<pk::MeshInstance>(crate);
   // The model's one mesh, although the path alone would otherwise mean the model.
   CHECK(mesh.Mesh == CrateMesh);
   REQUIRE(mesh.Materials.size() == 1);
   CHECK(mesh.Materials[0].Material == WoodMaterial);

   Edit("set Crate:MeshInstance.mesh Box");
   CHECK(mesh.Mesh == Box);
   Edit(std::format("set Crate:MeshInstance.mesh {}", RobotHead));
   CHECK(mesh.Mesh == RobotHead);
   Edit("set Crate:MeshInstance.materials.0.material none");
   CHECK(mesh.Materials[0].Material.IsNull());
   Edit("remove Crate:MeshInstance.materials.0");
   CHECK(mesh.Materials.empty());

   CheckRefused("set Crate:MeshInstance.mesh Models/Robot.glb", "Models/Robot.glb:Head");
   CheckRefused("set Crate:MeshInstance.mesh Models/Crate.glb:Wood", "is a material, not a mesh");
   CheckRefused("set Crate:MeshInstance.mesh Models/Chair.glb", "no compiled asset");
   CheckRefused("set Crate:MeshInstance.materials.1.material none", "the next is 0");
   CheckRefused("set Crate:MeshInstance.materials.0.matrial none", "no field 'matrial'");
   CheckRefused("set Crate:MeshInstance.materials [{\"matrial\": \"\"}]", "matrial");
}


TEST_CASE_METHOD(SceneFixture, "A name with a star edits every entity that matches", "[tools][content]") {
   for (const char* const name : {"Lamp 1", "Lamp 2", "Sun"}) {
      scene.Add<pk::Light>(scene.CreateEntity(name));
   }
   scene.CreateEntity("Lamp Post");
   Edit("set \"Lamp*:Light.intensity\" 5");
   int changedCount = 0;
   scene.Each<const pk::Name, const pk::Light>([&](pk::Entity, const pk::Name& name, const pk::Light& light) {
      CHECK((light.Intensity == 5.0f) == name.Value.starts_with("Lamp"));
      changedCount += light.Intensity == 5.0f ? 1 : 0;
   });
   CHECK(changedCount == 2);

   scene.CreateEntity("Sun");
   CheckRefused("set Sun:Light.intensity 1", "2 entities are named 'Sun'");
}


TEST_CASE_METHOD(SceneFixture, "Script fields are set by the types their class gives them", "[tools][content]") {
   const pk::Entity player = scene.CreateEntity("Player");
   scene.Add<pk::Script>(player).ClassName = "Game.Player";
   scene.CreateEntityWithId(pk::Id{0x77}, player);
   scene.Add<pk::Name>(scene.FindEntity(pk::Id{0x77}), "Goal");

   Edit("set Player:Script.Precise 0.123456789012\n"
        "set Player:Script.Speed 2.5\n"
        "set Player:Script.Target Goal\n"
        "set Player:Script.Offset 0,1,0\n"
        "set Player:Script.Mode Run\n");
   const std::string& fields = scene.Get<pk::Script>(player).Fields;
   CHECK_THAT(fields, ContainsSubstring("0.123456789012"));
   CHECK_THAT(fields, ContainsSubstring("0000000000000077"));
   CHECK_THAT(Query("Player:Script.Speed"), ContainsSubstring("\"Script.Speed\":2.5"));

   CheckRefused("set Player:Script.Sped 1", "exposes no field 'Sped', only: Speed");
   CheckRefused("set Player:Script.Speed fast", "is a float");
   CheckRefused("set Player:Script.Mode Fly", "one of Walk, Run");
   CheckRefused("remove Goal", "refers to entity 0000000000000077");
}


TEST_CASE_METHOD(SceneFixture, "Without built scripts, only values already there can be set", "[tools][content]") {
   scriptClasses.reset();
   const pk::Entity player = scene.CreateEntity("Player");
   scene.Add<pk::Script>(player, pk::Script{.ClassName = "Game.Player", .Fields = R"({"Speed":{"type":"float","value":1.0}})"});
   Edit("set Player:Script.Speed 3");
   CHECK_THAT(Query("Player:Script.Speed"), ContainsSubstring("3.0"));
   CheckRefused("set Player:Script.Mode Run", "not built");
   Edit("remove Player:Script.Speed");
   CHECK(scene.Get<pk::Script>(player).Fields.empty());
}


TEST_CASE_METHOD(SceneFixture, "Removing puts back what there was before", "[tools][content]") {
   const pk::Entity lamp = scene.CreateEntity("Lamp");
   scene.Add<pk::Light>(lamp, pk::Light{.Intensity = 9.0f, .Range = 3.0f});
   scene.Add<pk::Animator>(lamp).Inputs = {{"Speed", 1.0f}, {"Height", 2.0f}};
   scene.CreateEntity("Bulb", lamp);

   Edit("remove Lamp:Light.intensity\nremove Lamp:Light.range\nremove Lamp:Animator.inputs.Speed");
   CHECK(scene.Get<pk::Light>(lamp).Intensity == pk::Light().Intensity);
   CHECK(!scene.Get<pk::Light>(lamp).Range);
   CHECK(scene.Get<pk::Animator>(lamp).Inputs == std::map<std::string, float>{{"Height", 2.0f}});

   Edit("remove Lamp:Light");
   CHECK(!scene.Has<pk::Light>(lamp));
   CheckRefused("remove Lamp:Light", "has no Light");
   CheckRefused("remove Lamp:Transform", "cannot be removed");
   Edit("remove Lamp");
   CHECK(scene.GetEntityCount() == 0);
}


TEST_CASE_METHOD(SceneFixture, "An edit that makes no sense is refused, saying why", "[tools][content]") {
   scene.Add<pk::Light>(scene.CreateEntity("Lamp"));
   CheckRefused("set Lamp:Light.intesity 5", "no field 'intesity', only: type");
   CheckRefused("set Lamp:Light.type Spt", "Directional, Point, Spot");
   CheckRefused("set Lamp:Light.intensity bright", "is a Float");
   CheckRefused("set Lamp:Lihgt.intensity 5", "no component 'Lihgt'");
   CheckRefused("set Lamp:Animator.speed 5", "add Lamp:Animator");
   CheckRefused("set Lamp:Light 5", "which field");
   CheckRefused("add Lamp", "already an entity");
   CheckRefused("add Lamp:Light", "already has a Light");
   CheckRefused("add Bulb Nobody", "no entity 'Nobody'");
   CheckRefused("\n\nmove Lamp", "line 3: 'move'");
   CheckRefused("add Big Red Lamp", "double quotes");
   CheckRefused("add \"Lamp", "not closed");
}


TEST_CASE_METHOD(SceneFixture, "A change to a prefab instance outlasts a change to the prefab", "[tools][content][prefab]") {
   const pk::Entity prefabLamp = prefab.CreateEntity("Lamp");
   const pk::Entity prefabBulb = prefab.CreateEntity("Bulb", prefabLamp);
   prefab.Add<pk::Light>(prefabBulb, pk::Light{.Intensity = 1.0f, .InnerConeAngle = 0.1f});
   const pk::Entity instance = pk::InstantiatePrefab(scene, components, prefab, Prefab, {});
   // Changed since the scene was last saved: not a change the instance made.
   prefab.Get<pk::Light>(prefabBulb).InnerConeAngle = 0.2f;

   Edit("set Bulb:Light.intensity 5");
   const std::vector<pk::PrefabOverride>& overrides = scene.Get<pk::PrefabInstance>(instance).Overrides;
   REQUIRE(overrides.size() == 1);
   CHECK(overrides[0].Component == "Light");
   CHECK(overrides[0].Field == "intensity");

   prefab.Get<pk::Light>(prefabBulb).Intensity = 2.0f;
   prefab.Get<pk::Light>(prefabBulb).InnerConeAngle = 0.3f;
   pk::UpdatePrefabInstance(scene, components, instance, prefab);
   scene.Each<const pk::Light>([](pk::Entity, const pk::Light& light) {
      CHECK(light.Intensity == 5.0f);
      CHECK(light.InnerConeAngle == 0.3f);
   });

   Edit("remove Bulb");
   CHECK(scene.Get<pk::PrefabInstance>(instance).RemovedEntities.size() == 1);
   CheckRefused("remove Lamp:PrefabInstance", "kept by the engine");

   // An instance of a prefab that has gone could not keep the change.
   scene.Get<pk::PrefabInstance>(instance).Prefab = CrateModel;
   CheckRefused("set Lamp:Transform.scale 2,2,2", "could not be kept");
}


TEST_CASE_METHOD(SceneFixture, "Lists take the names of assets and entities", "[tools][content]") {
   const std::string friendId = std::format("{}", scene.Get<const pk::Id>(scene.CreateEntity("Best Friend")));
   const std::string rivalId = std::format("{}", scene.Get<const pk::Id>(scene.CreateEntity("Rival")));
   Edit("add Player\n"
        "add Player:Script\n"
        "set Player:Script.className Game.Player\n"
        "add Player:MeshInstance\n");

   // With commas, as JSON, and by id.
   const std::string friends = std::format("[\"{}\",\"{}\"]", friendId, rivalId);
   CHECK_THAT(Edit("set Player:Script.Friends Best Friend, Rival"), ContainsSubstring(friends));
   CHECK_THAT(Edit("set Player:Script.Friends [\"Best Friend\", \"Rival\"]"), ContainsSubstring(friends));
   CHECK_THAT(Edit(std::format("set Player:Script.Friends {}, {}", friendId, rivalId)), ContainsSubstring(friends));
   CHECK_THAT(Edit("set Player:Script.Skins Models/Crate.glb:Wood, none"), ContainsSubstring(std::format("[\"{}\",\"\"]", WoodMaterial)));
   CHECK_THAT(Edit("set Player:Script.Skins none"), ContainsSubstring("\"Script.Skins\":[]"));
   CHECK_THAT(Edit("set Player:Script.Words one, two"), ContainsSubstring("[\"one\",\"two\"]"));

   CheckRefused("set Player:Script.Friends Rival, Nobody", "Nobody");
   CheckRefused("set Player:Script.Skins Box", "material");
   CheckRefused("set Player:Script.Skins [1, 2]", "not a list of names");

   // In the JSON of a component's list, whole and by its elements.
   const std::string material = std::format("\"material\":\"{}\"", WoodMaterial);
   CHECK_THAT(Edit("set Player:MeshInstance.materials [{\"material\": \"Models/Crate.glb:Wood\"}]"), ContainsSubstring(material));
   Edit("remove Player:MeshInstance.materials");
   CHECK_THAT(Edit("set Player:MeshInstance.materials.0 {\"material\": \"Models/Crate.glb:Wood\"}"), ContainsSubstring(material));
   CheckRefused("set Player:MeshInstance.materials [{\"material\": \"Box\"}]", "material");
}
