#include "Pikzel/Scene/SceneMigration.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;
using Catch::Matchers::ContainsSubstring;

namespace {

const pk::ComponentRegistry&
GetComponents() {
   static const pk::ComponentRegistry s_Components = [] {
      pk::ComponentRegistry components;
      pk::RegisterSceneComponents(components);
      pk::RegisterPhysicsComponents(components);
      return components;
   }();
   return s_Components;
}


// A scene file of one entity, with one component.
std::string
MakeSceneFile(const std::string_view component, const std::string_view json, const int version = 2) {
   return std::format(R"({{"format": "Pikzel Scene", "version": {}, "entities": [{{"id": "a", "components": {{"{}": {}}}}}]}})", version, component, json);
}


pk::Ragdoll
LoadRagdoll(const std::string_view json, const int version = 2) {
   const pk::Scene scene = pk::DeserializeScene(MakeSceneFile("Ragdoll", json, version), GetComponents(), {});
   return scene.Get<pk::Ragdoll>(scene.FindEntity({0xa}));
}


std::vector<std::string>
GetNotes(const std::string_view json) {
   pk::Json document = pk::Json::parse(MakeSceneFile("Ragdoll", json));
   return pk::MigrateScene(document);
}

}


TEST_CASE("A Ragdoll saved with switches loads in the mode they meant, with its other settings", "[Scene][Serialization][ragdoll]") {
   SECTION("Neither switch on is Animated") {
      const pk::Ragdoll ragdoll = LoadRagdoll(R"({"isSimulated": false, "isPowered": false, "strength": 0.9, "hitStrength": 0.15, "recoveryTime": 0.5, "fallDeviation": 0.25, "fallStrength": 0.3, "fallToneTime": 0.4})");
      CHECK(ragdoll.Mode == pk::RagdollMode::Animated);
      CHECK(ragdoll.Strength == 0.9f);
      CHECK(ragdoll.HitStrength == 0.15f);
      CHECK(ragdoll.RecoveryTime == 0.5f);
      CHECK(ragdoll.KnockdownDistance == 0.25f);
      CHECK(ragdoll.KnockdownStrength == 0.3f);
      CHECK(ragdoll.FadeTime == 0.4f);
   }
   SECTION("Powered keeps its strength") {
      const pk::Ragdoll ragdoll = LoadRagdoll(R"({"isSimulated": false, "isPowered": true, "strength": 0.7, "fallDeviation": 0.35})");
      CHECK(ragdoll.Mode == pk::RagdollMode::Powered);
      CHECK(ragdoll.Strength == 0.7f);
      CHECK(ragdoll.KnockdownDistance == 0.35f);
      // It fell limp, as it had no strength of its own for a fall.
      CHECK(ragdoll.KnockdownStrength == 0.0f);
   }
   SECTION("Simulated is Falling, with the strength it fell with") {
      CHECK(LoadRagdoll(R"({"isSimulated": true, "strength": 1.0, "fallStrength": 0.2})").Mode == pk::RagdollMode::Falling);
      CHECK(LoadRagdoll(R"({"isSimulated": true, "strength": 1.0, "fallStrength": 0.2})").Strength == 0.2f);
      CHECK(LoadRagdoll(R"({"isSimulated": true, "strength": 1.0})").Strength == 0.0f);
      CHECK(LoadRagdoll(R"({"isSimulated": true, "isPowered": true})").Mode == pk::RagdollMode::Falling);
   }
}


TEST_CASE("Settings of an old Ragdoll that a script now has to set are reported", "[Scene][Serialization][ragdoll]") {
   CHECK(GetNotes(R"({"isSimulated": false, "isPowered": true, "strength": 1.0, "fallStrength": 0.0})").empty());
   CHECK(GetNotes(R"({"isSimulated": true, "fallStrength": 0.3})").empty());

   const std::vector<std::string> fallStrength = GetNotes(R"({"isSimulated": false, "fallStrength": 0.3})");
   REQUIRE(fallStrength.size() == 1);
   CHECK_THAT(fallStrength[0], ContainsSubstring("entity a") && ContainsSubstring("0.3") && ContainsSubstring("Knockdown Strength"));
   const std::vector<std::string> both = GetNotes(R"({"isSimulated": true, "isPowered": true})");
   REQUIRE(both.size() == 1);
   CHECK_THAT(both[0], ContainsSubstring("both Simulated and Powered"));
}


TEST_CASE("A Ragdoll in today's form is loaded as it is, and saved in it", "[Scene][Serialization][ragdoll]") {
   // Even in a file that says it is older, as one written by hand may.
   for (const int version : {2, 3}) {
      CAPTURE(version);
      const pk::Ragdoll ragdoll = LoadRagdoll(R"({"mode": "Powered", "strength": 0.5, "knockdownStrength": 0.1, "fadeTime": 2.0})", version);
      CHECK(ragdoll.Mode == pk::RagdollMode::Powered);
      CHECK(ragdoll.Strength == 0.5f);
      CHECK(ragdoll.KnockdownStrength == 0.1f);
      CHECK(ragdoll.FadeTime == 2.0f);
   }

   const pk::Scene scene = pk::DeserializeScene(MakeSceneFile("Ragdoll", R"({"isPowered": true, "fallToneTime": 0.4})"), GetComponents(), {});
   const std::string text = pk::SerializeScene(scene, GetComponents(), {});
   CHECK_THAT(text, ContainsSubstring(R"("version": 3)") && ContainsSubstring(R"("mode": "Powered")") && ContainsSubstring(R"("fadeTime": 0.4)"));
   CHECK_THAT(text, !ContainsSubstring("isPowered") && !ContainsSubstring("fallToneTime") && !ContainsSubstring("isKnockedDown"));
}


TEST_CASE("Prefab instances keep their overrides of a Ragdoll's old settings", "[Scene][Serialization][Prefab]") {
   const pk::Scene scene = pk::DeserializeScene(MakeSceneFile("PrefabInstance", R"({"prefab": "", "overrides": [
      {"entity": "b", "component": "Ragdoll", "field": "isSimulated"},
      {"entity": "b", "component": "Ragdoll", "field": "isPowered"},
      {"entity": "b", "component": "Ragdoll", "field": "strength"},
      {"entity": "b", "component": "Ragdoll", "field": "fallStrength"},
      {"entity": "c", "component": "Ragdoll", "field": "fallDeviation"},
      {"entity": "c", "component": "Ragdoll", "field": "fallToneTime"},
      {"entity": "c", "component": "Ragdoll", "field": ""},
      {"entity": "c", "component": "Light", "field": "intensity"}
   ]})"),
                                                GetComponents(), {});
   const pk::PrefabInstance& instance = scene.Get<pk::PrefabInstance>(scene.FindEntity({0xa}));
   std::string overrides;
   for (const pk::PrefabOverride& entry : instance.Overrides) {
      overrides += std::format("{}:{}.{} ", entry.Entity, entry.Component, entry.Field);
   }
   CHECK_THAT(overrides, Catch::Matchers::Equals("000000000000000b:Ragdoll.mode 000000000000000b:Ragdoll.strength 000000000000000b:Ragdoll.knockdownStrength 000000000000000c:Ragdoll.knockdownDistance 000000000000000c:Ragdoll.fadeTime 000000000000000c:Ragdoll. 000000000000000c:Light.intensity "));
}
