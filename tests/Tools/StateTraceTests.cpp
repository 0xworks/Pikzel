#include "PikzelRun/StateTrace.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/vector4f.h>

#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

struct TraceFixture {
   TraceFixture() {
      pk::RegisterSceneComponents(components);
   }

   pk::ComponentRegistry components;
   pk::Scene scene;
   // What every script's fields are, for a trace that reads one.
   std::optional<std::string> scriptFields;
   pk::StateTrace trace{components, [this](pk::Entity) {
                           return scriptFields;
                        }};
};

}


TEST_CASE_METHOD(TraceFixture, "A trace is a table of values by frame", "[tools][trace]") {
   const pk::Entity player = scene.CreateEntity("Player");
   scene.Get<pk::Transform>(player).Translation = rtm::vector_set(1.0f, 2.5f, -3.0f);
   scene.Add<pk::Animator>(player).Inputs["Speed"] = 4.0f;
   const pk::Entity hand = scene.CreateEntity("Hand, left");
   scene.SetParent(hand, player);
   scene.Add<pk::Light>(hand, pk::Light{.Type = pk::LightType::Spot});
   scene.UpdateWorldTransforms();

   trace.Add("Player:Transform.translation");
   trace.Add("Player:Animator.inputs.Speed");
   trace.Add("Hand, left:Light.type");
   trace.Add("Hand, left:WorldTransform.translation");
   trace.Record(scene, 0, 0.5f);
   scene.Get<pk::Animator>(player).Inputs["Speed"] = 0.1f;
   trace.Record(scene, 1, 1.0f);

   CHECK(trace.ToCsv() == "frame,time,Player:Transform.translation.x,Player:Transform.translation.y,Player:Transform.translation.z,Player:Animator.inputs.Speed,\"Hand, left:Light.type\",\"Hand, left:WorldTransform.translation.x\",\"Hand, left:WorldTransform.translation.y\",\"Hand, left:WorldTransform.translation.z\"\n"
                          "0,0.5000,1,2.5,-3,4,Spot,1,2.5,-3\n"
                          "1,1.0000,1,2.5,-3,0.1,Spot,1,2.5,-3\n");
   CHECK(trace.GetMissingTargets().empty());
}


TEST_CASE_METHOD(TraceFixture, "A trace follows an entity that comes and goes", "[tools][trace]") {
   trace.Add("Ball:Transform.scale");
   trace.Add("Nobody:Transform.scale");
   trace.Record(scene, 0, 0.0f);
   const pk::Entity ball = scene.CreateEntity("Ball");
   trace.Record(scene, 1, 0.0f);
   scene.DestroyEntity(ball);
   trace.Record(scene, 2, 0.0f);

   CHECK(trace.ToCsv() == "frame,time,Ball:Transform.scale.x,Ball:Transform.scale.y,Ball:Transform.scale.z,Nobody:Transform.scale\n"
                          "0,0.0000,,,,\n"
                          "1,0.0000,1,1,1,\n"
                          "2,0.0000,,,,\n");
   CHECK(trace.GetMissingTargets() == std::vector<std::string>{"Nobody:Transform.scale"});
}


TEST_CASE_METHOD(TraceFixture, "A trace finds an entity by its id", "[tools][trace]") {
   scene.CreateEntity("Crate");
   const pk::Entity second = scene.CreateEntity("Crate");
   const std::string target = std::format("{}:Name.value", scene.Get<const pk::Id>(second));
   scene.Get<pk::Name>(second).Value = "Other";
   trace.Add(target);
   trace.Record(scene, 0, 0.0f);
   CHECK(trace.ToCsv() == std::format("frame,time,{}\n0,0.0000,Other\n", target));
}


TEST_CASE_METHOD(TraceFixture, "A trace reads the fields a script exposes", "[tools][trace]") {
   scene.CreateEntity("Player");
   scriptFields = R"({"Health": {"type": "float", "value": 0.1}, "Aim": {"type": "Vector2", "value": [1.0, 2.0]}, "State": {"type": "string", "value": "Run, \"fast\""}})";
   trace.Add("Player:Script.Health");
   trace.Add("Player:Script.Aim");
   trace.Add("Player:Script.State");
   trace.Add("Player:Script.Missing");
   trace.Record(scene, 0, 0.0f);
   CHECK(trace.ToCsv() == "frame,time,Player:Script.Health,Player:Script.Aim.x,Player:Script.Aim.y,Player:Script.State,Player:Script.Missing\n"
                          "0,0.0000,0.1,1,2,\"Run, \"\"fast\"\"\",\n");
   CHECK(trace.GetMissingTargets() == std::vector<std::string>{"Player:Script.Missing"});
}


TEST_CASE_METHOD(TraceFixture, "A trace refuses what does not exist", "[tools][trace]") {
   for (const char* target : {"Player", "Player:Transform", "Player:Transform.", ":Transform.scale", "Player:Transfrom.scale", "Player:Transform.size", "Player:Transform.scale.x", "Player:Animator.inputs", "Player:WorldTransform.position", "Player:JiggleBones.chains"}) {
      CAPTURE(target);
      CHECK_THROWS_AS(trace.Add(target), std::runtime_error);
   }
}
