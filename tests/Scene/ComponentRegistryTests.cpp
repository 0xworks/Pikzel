#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

namespace pk = Pikzel;

using Catch::Matchers::ContainsSubstring;

namespace {

// A component the serializer has never heard of, with a field of most FieldTypes. If scenes
// holding it save and load correctly, the serializer works from descriptions alone.
enum class Mood : int16_t {
   Calm = 1,
   Grumpy = -3,
};

struct Settings {
   uint32_t Level = 0;
};

struct Gadget {
   Settings Options;
   bool IsArmed = false;
   uint32_t Charges = 0;
   std::string Label;
   std::optional<float> Fuse;
   Mood Temper = Mood::Calm;
   float RuntimeTimer = 0.0f;
};

constexpr std::array s_MoodValues = {
   pk::EnumValue{"Calm", static_cast<int64_t>(Mood::Calm)},
   pk::EnumValue{"Grumpy", static_cast<int64_t>(Mood::Grumpy)},
};


pk::ComponentRegistry
CreateRegistry() {
   pk::ComponentRegistry registry;
   pk::RegisterSceneComponents(registry);
   registry.Register<Gadget>("Gadget")
      .Field<&Gadget::IsArmed>("isArmed")
      .Field<&Gadget::Charges>("charges")
      .Field<&Gadget::Label>("label")
      .Field<&Gadget::Fuse>("fuse")
      .Field<&Gadget::Temper>("mood", {.enumValues = s_MoodValues})
      .Field<&Gadget::RuntimeTimer>("runtimeTimer", {.isSaved = false});
   return registry;
}

}


TEST_CASE("Display labels are made from field and component names", "[Reflection]") {
   CHECK(pk::MakeDisplayLabel("intensity") == "Intensity");
   CHECK(pk::MakeDisplayLabel("innerConeAngle") == "Inner Cone Angle");
   CHECK(pk::MakeDisplayLabel("MeshInstance") == "Mesh Instance");
   CHECK(pk::MakeDisplayLabel("useHDR") == "Use HDR");
}


TEST_CASE("Field descriptions reach the fields they describe", "[Reflection]") {
   const pk::FieldDescription intensity = pk::MakeField<&pk::Light::Intensity>("intensity", {.unit = "cd"});
   CHECK(intensity.type == pk::FieldType::Float);
   CHECK(intensity.label == "Intensity");

   pk::Light light;
   intensity.Get<float>(&light) = 250.0f;
   CHECK(light.Intensity == 250.0f);

   // A chain of members reaches into a nested struct.
   const pk::FieldDescription level = pk::MakeField<&Gadget::Options, &Settings::Level>("level");
   CHECK(level.type == pk::FieldType::Uint32);
   Gadget levelled;
   level.Get<uint32_t>(&levelled) = 7;
   CHECK(levelled.Options.Level == 7);

   // Asset references.
   const pk::FieldDescription mesh = pk::MakeField<&pk::MeshInstance::Mesh>("mesh");
   CHECK(mesh.type == pk::FieldType::Guid);
   pk::MeshInstance instance;
   mesh.Get<pk::AssetId>(&instance) = {.High = 1, .Low = 2};
   CHECK(instance.Mesh == pk::AssetId{.High = 1, .Low = 2});

   // Enums are read and written as integers, whatever their underlying type, and named.
   const pk::FieldDescription mood = pk::MakeField<&Gadget::Temper>("mood", {.enumValues = s_MoodValues});
   CHECK(mood.type == pk::FieldType::Enum);
   Gadget gadget;
   mood.SetEnum(&gadget, static_cast<int64_t>(Mood::Grumpy));
   CHECK(gadget.Temper == Mood::Grumpy);
   CHECK(mood.GetEnumName(mood.GetEnum(&gadget)) == "Grumpy");
   CHECK(mood.FindEnumValue("Calm") == static_cast<int64_t>(Mood::Calm));
   CHECK_FALSE(mood.FindEnumValue("Elated").has_value());
}


TEST_CASE("The registry reaches components through a scene without naming their types", "[Reflection][Scene]") {
   const pk::ComponentRegistry registry = CreateRegistry();

   const pk::ComponentDescription* light = registry.Find("Light");
   REQUIRE(light != nullptr);
   CHECK(registry.Find<pk::Light>() == light);
   CHECK(light->label == "Light");
   CHECK_FALSE(light->isCore);
   CHECK(light->FindField("outerConeAngle") != nullptr);
   CHECK(registry.Find("Teleporter") == nullptr);

   const pk::ComponentDescription* transform = registry.Find<pk::Transform>();
   REQUIRE(transform != nullptr);
   CHECK(transform->isCore);
   CHECK(transform->add == nullptr);
   CHECK(transform->remove == nullptr);

   pk::Scene scene(1);
   const pk::Entity entity = scene.CreateEntity();
   CHECK_FALSE(light->has(scene, entity));
   CHECK(light->tryGet(scene, entity) == nullptr);

   void* added = light->add(scene, entity);
   CHECK(added == &scene.Get<pk::Light>(entity));
   CHECK(light->has(scene, entity));
   light->FindField("intensity")->Get<float>(added) = 42.0f;
   CHECK(scene.Get<pk::Light>(entity).Intensity == 42.0f);

   light->remove(scene, entity);
   CHECK_FALSE(scene.Has<pk::Light>(entity));
}


TEST_CASE("Components are found by their former names", "[Reflection]") {
   pk::ComponentRegistry registry;
   registry.Register<Gadget>("Gadget").FormerName("Widget").FormerName("Gizmo");

   const pk::ComponentDescription* gadget = registry.Find<Gadget>();
   REQUIRE(gadget != nullptr);
   CHECK(registry.Find("Gadget") == gadget);
   CHECK(registry.Find("Widget") == gadget);
   CHECK(registry.Find("Gizmo") == gadget);
   CHECK(registry.Find("Gadge") == nullptr);
   CHECK(gadget->name == "Gadget");
}


TEST_CASE("The serializer saves components it knows only from their descriptions", "[Reflection][Serialization]") {
   const pk::ComponentRegistry registry = CreateRegistry();

   pk::Scene scene(1);
   const pk::Entity entity = scene.CreateEntity("Contraption");
   scene.Add<Gadget>(entity, Gadget{.IsArmed = true, .Charges = 3, .Label = "Do not touch", .Fuse = 2.5f, .Temper = Mood::Grumpy, .RuntimeTimer = 9.0f});
   const pk::Entity unfused = scene.CreateEntity("Spare");
   scene.Add<Gadget>(unfused);

   const std::string text = pk::SerializeScene(scene, registry, {});
   CHECK_THAT(text, ContainsSubstring(R"("mood": "Grumpy")"));
   // Runtime-only fields are not saved, and neither are optional values that are not set.
   CHECK_THAT(text, !ContainsSubstring("runtimeTimer"));
   CHECK(text.find("\"fuse\"") == text.rfind("\"fuse\""));

   const pk::Scene loaded = pk::DeserializeScene(text, registry, {});
   const Gadget& gadget = loaded.Get<Gadget>(loaded.FindEntity(std::as_const(scene).Get<pk::Id>(entity)));
   CHECK(gadget.IsArmed);
   CHECK(gadget.Charges == 3);
   CHECK(gadget.Label == "Do not touch");
   CHECK(gadget.Fuse == 2.5f);
   CHECK(gadget.Temper == Mood::Grumpy);
   CHECK(gadget.RuntimeTimer == 0.0f);
   CHECK_FALSE(loaded.Get<Gadget>(loaded.FindEntity(std::as_const(scene).Get<pk::Id>(unfused))).Fuse.has_value());

   // A registry without the component skips it, with a warning, rather than failing.
   pk::ComponentRegistry sceneOnly;
   pk::RegisterSceneComponents(sceneOnly);
   const pk::Scene withoutGadgets = pk::DeserializeScene(text, sceneOnly, {});
   CHECK(withoutGadgets.GetEntityCount() == 2);

   // Values of the wrong type are reported by component and field.
   const auto load = [&registry](const std::string& gadgetJson) {
      return pk::DeserializeScene(R"({"format": "Pikzel Scene", "version": 1, "entities": [{"id": "1", "components": {"Gadget": )" + gadgetJson + "}}]}", registry, {});
   };
   CHECK_THROWS_WITH(load(R"({"isArmed": 1})"), ContainsSubstring("'Gadget.isArmed' must be true or false"));
   CHECK_THROWS_WITH(load(R"({"mood": "Elated"})"), ContainsSubstring("must be one of Calm, Grumpy"));
}
