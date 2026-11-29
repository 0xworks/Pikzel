#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Script fields: which fields a class exposes, the defaults the managed side reports for them, the
// values a Script component sets on its instance before OnCreate, and how those values are saved,
// survive changes to the class, and are changed while playing. The scripts are in
// tests/Scripting/TestScripts/FieldTestScripts.cs, and the reload ones in ReloadScripts. See
// "Script fields" in docs/Scripting.md.

using namespace Pikzel;
using Catch::Matchers::Equals;

namespace {

std::filesystem::path
GetScriptsPath(const std::string_view name) {
   return Filesystem::GetExecutableDirectory() / "TestScripts" / name;
}


// A world playing, with a script assembly loaded.
struct FieldFixture {
   ScriptHost host;
   TemporaryDirectory directory{"ScriptFieldTests"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, {}};
   ScriptSystem* scripts = nullptr;

   explicit FieldFixture(const std::filesystem::path& assembly = GetScriptsPath("TestScripts.dll")) {
      REQUIRE(host.LoadGameAssembly(assembly));
      auto system = std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets);
      scripts = system.get();
      world.AddGameplaySystem(std::move(system));
   }

   Scene& GetScene() {
      return world.GetScene();
   }

   Entity AddScripted(const std::string& name, const std::string& className, std::string fields = {}) {
      const Entity entity = GetScene().CreateEntity(name);
      GetScene().Add<Script>(entity, Script{.ClassName = className, .Fields = std::move(fields)});
      return entity;
   }

   void Frame() {
      world.Update({}, 1.0f / 60.0f);
   }

   const ScriptClassDescription& GetClass(const std::string_view name) const {
      const ScriptClassDescription* description = host.FindScriptClass(name);
      REQUIRE(description);
      return *description;
   }
};


// The components scene files are written with, scripts' and the physics views' included.
const ComponentRegistry&
GetComponents() {
   static const ComponentRegistry registry = [] {
      ComponentRegistry components;
      RegisterSceneComponents(components);
      RegisterPhysicsComponents(components);
      RegisterScriptComponents(components);
      return components;
   }();
   return registry;
}


std::vector<std::string>
GetFieldNames(const ScriptClassDescription& description) {
   std::vector<std::string> names;
   for (const ScriptFieldDescription& field : description.fields) {
      names.push_back(field.name);
   }
   return names;
}


ScriptFieldValue
Float(const double value) {
   return {.type = ScriptFieldType::Float, .value = value};
}


ScriptFieldValue
Int(const int64_t value) {
   return {.type = ScriptFieldType::Int, .value = value};
}


ScriptFieldValue
Text(std::string value) {
   return {.type = ScriptFieldType::String, .value = std::move(value)};
}


ScriptFieldValue
Enum(std::string value) {
   return {.type = ScriptFieldType::Enum, .value = std::move(value)};
}


// The value an entry of fields has, if it can be read.
std::optional<ScriptFieldValue>
FindEntry(const std::string_view fields, const std::string_view name) {
   const std::optional<std::vector<ScriptFieldEntry>> entries = ReadScriptFields(fields);
   REQUIRE(entries);
   for (const ScriptFieldEntry& entry : *entries) {
      if (entry.name == name) {
         return entry.value;
      }
   }
   return std::nullopt;
}

}


TEST_CASE("A class exposes its public fields and those marked [SerializeField]", "[Scripting][Fields]") {
   FieldFixture fixture;
   const ScriptClassDescription& rules = fixture.GetClass("Tests.Fields.FieldRules");
   // In declaration order. Not exposed: private and protected fields without [SerializeField],
   // [NonSerialized], readonly, static and const fields, and fields of types scripts cannot save.
   CHECK_THAT(GetFieldNames(rules), Equals(std::vector<std::string>{"Public", "_marked", "<Auto>k__BackingField"}));
   CHECK(rules.fields[0].label == "Public");
   CHECK(rules.fields[1].label == "Marked");
   CHECK(rules.fields[2].label == "Auto");
   CHECK(rules.fields[2].type == ScriptFieldType::String);
}


TEST_CASE("The defaults of a class's fields are reported for the editor", "[Scripting][Fields]") {
   FieldFixture fixture;
   const ScriptClassDescription& defaults = fixture.GetClass("Tests.Fields.FieldDefaults");
   const auto defaultOf = [&](const std::string_view name) {
      const ScriptFieldDescription* field = defaults.FindField(name);
      REQUIRE(field);
      return field->defaultValue;
   };

   CHECK(defaultOf("Flag") == ScriptFieldValue{.type = ScriptFieldType::Bool, .value = true});
   CHECK(defaultOf("Count") == Int(-3));
   CHECK(defaultOf("Mask") == ScriptFieldValue{.type = ScriptFieldType::Uint, .value = uint64_t{7}});
   CHECK(defaultOf("Big") == ScriptFieldValue{.type = ScriptFieldType::Long, .value = int64_t{1} << 40});
   CHECK(defaultOf("Huge") == ScriptFieldValue{.type = ScriptFieldType::Ulong, .value = std::numeric_limits<uint64_t>::max()});
   CHECK(defaultOf("Speed") == Float(2.5));
   CHECK(defaultOf("Precise") == ScriptFieldValue{.type = ScriptFieldType::Double, .value = 0.125});
   CHECK(defaultOf("Text") == Text("hello"));
   CHECK(defaultOf("Size") == ScriptFieldValue{.type = ScriptFieldType::Vector2, .value = std::array{1.0f, 2.0f, 0.0f, 0.0f}});
   CHECK(defaultOf("Offset") == ScriptFieldValue{.type = ScriptFieldType::Vector3, .value = std::array{1.0f, 2.0f, 3.0f, 0.0f}});
   CHECK(defaultOf("Color") == ScriptFieldValue{.type = ScriptFieldType::Vector4, .value = std::array{0.1f, 0.2f, 0.3f, 1.0f}});
   CHECK(defaultOf("Mood") == Enum("Angry"));
   CHECK(defaultOf("Target") == ScriptFieldValue{.type = ScriptFieldType::Entity, .value = Id{}});
   CHECK(defaultOf("Body") == ScriptFieldValue{.type = ScriptFieldType::RigidBody, .value = Id{}});
   // A null string is shown, and saved, as an empty one.
   CHECK(defaultOf("Nothing") == Text(""));
   CHECK(defaultOf("FromConstructor") == Int(42));

   const ScriptFieldValue turn = defaultOf("Turn");
   REQUIRE(turn.type == ScriptFieldType::Quaternion);
   const auto& rotation = std::get<std::array<float, 4>>(turn.value);
   CHECK(std::abs(rotation[1] - std::sin(0.25f)) < 1.0e-6f);
   CHECK(std::abs(rotation[3] - std::cos(0.25f)) < 1.0e-6f);

   const ScriptFieldDescription* mood = defaults.FindField("Mood");
   CHECK_THAT(mood->enumValues, Equals(std::vector<std::string>{"Calm", "Angry", "Sleepy"}));
   const ScriptFieldDescription* ranged = defaults.FindField("Ranged");
   CHECK(ranged->min == 0.0f);
   CHECK(ranged->max == 10.0f);
   CHECK(ranged->tooltip == "How fast it goes");
   CHECK(ranged->units == "m/s");
   CHECK(defaults.FindField("Speed")->units.empty());
   CHECK(defaults.FindField("Speed")->min == defaults.FindField("Speed")->max);
}


TEST_CASE("A constructor that uses the engine leaves its class's defaults as the types' own", "[Scripting][Fields]") {
   LogCapture capture;
   FieldFixture fixture;
   const ScriptClassDescription& description = fixture.GetClass("Tests.Fields.EngineInConstructor");
   CHECK(description.FindField("Speed")->defaultValue == Float(0.0));
   CHECK(capture.GetMessages("The constructor of script Tests.Fields.EngineInConstructor threw").size() == 1);

   // It still runs on an entity, where the engine is there to use.
   capture.Clear();
   fixture.AddScripted("Engine", "Tests.Fields.EngineInConstructor");
   fixture.Frame();
   CHECK_FALSE(capture.Contains("disabled"));
}


TEST_CASE("A Script component's field values are set before OnCreate", "[Scripting][Fields]") {
   FieldFixture fixture;
   LogCapture capture;
   const Entity target = fixture.GetScene().CreateEntity("Target");
   const Id targetId = fixture.GetScene().Get<const Id>(target);
   const Entity door = fixture.GetScene().CreateEntity("Door");
   const Id doorId = fixture.GetScene().Get<const Id>(door);

   std::string fields;
   fields = SetScriptField(fields, "Count", Int(5));
   fields = SetScriptField(fields, "Speed", Float(2.5));
   fields = SetScriptField(fields, "Text", Text("set"));
   fields = SetScriptField(fields, "Mood", Enum("Sleepy"));
   fields = SetScriptField(fields, "Target", {.type = ScriptFieldType::Entity, .value = targetId});
   fields = SetScriptField(fields, "Offset", {.type = ScriptFieldType::Vector3, .value = std::array{1.0f, -2.0f, 0.5f, 0.0f}});
   fields = SetScriptField(fields, "Hinge", {.type = ScriptFieldType::HingeJoint, .value = doorId});
   fixture.AddScripted("Cube", "Tests.Fields.FieldReporter", fields);
   // Nothing set: the class's defaults.
   fixture.AddScripted("Plain", "Tests.Fields.FieldReporter");
   fixture.Frame();

   CHECK_THAT(capture.GetMessages("FieldReporter Cube On"), Equals(std::vector<std::string>{
                                                               "FieldReporter Cube OnCreate Count=5 Speed=2.50 Text=set Mood=Sleepy Target=Target Offset=(1,-2,0.5) Hinge=Door TurnW=1.00",
                                                               "FieldReporter Cube OnUpdate Count=5 Speed=2.50 Text=set Mood=Sleepy Target=Target Offset=(1,-2,0.5) Hinge=Door TurnW=1.00",
                                                            }));
   CHECK(capture.GetMessages("FieldReporter Plain OnCreate") == std::vector<std::string>{"FieldReporter Plain OnCreate Count=1 Speed=1.00 Text=default Mood=Calm Target=null Offset=(0,0,0) Hinge=null TurnW=1.00"});
}


TEST_CASE("Values that do not fit their field leave it with its default", "[Scripting][Fields]") {
   FieldFixture fixture;
   LogCapture capture;
   std::string fields;
   // A value of another type, as if the field were retyped; an enum value that has been removed;
   // a field the class does not have; and an entity that is not in the scene.
   fields = SetScriptField(fields, "Count", Float(5.0));
   fields = SetScriptField(fields, "Mood", Enum("Furious"));
   fields = SetScriptField(fields, "Missing", Int(3));
   fields = SetScriptField(fields, "Target", {.type = ScriptFieldType::Entity, .value = Id{0x1234}});
   fields = SetScriptField(fields, "Speed", Float(4.0));
   fixture.AddScripted("Cube", "Tests.Fields.FieldReporter", fields);
   fixture.Frame();

   CHECK(capture.GetMessages("FieldReporter Cube OnCreate") == std::vector<std::string>{"FieldReporter Cube OnCreate Count=1 Speed=4.00 Text=default Mood=Calm Target=null Offset=(0,0,0) Hinge=null TurnW=1.00"});
   CHECK_FALSE(capture.Contains("disabled"));

   // The editor sees which entries are stale, and the component keeps them all.
   const ScriptClassDescription& reporter = fixture.GetClass("Tests.Fields.FieldReporter");
   const std::optional<std::vector<ScriptFieldEntry>> entries = ReadScriptFields(fields);
   REQUIRE(entries);
   REQUIRE(entries->size() == 5);
   for (const ScriptFieldEntry& entry : *entries) {
      const ScriptFieldDescription* field = reporter.FindField(entry.name);
      const bool isAccepted = field && field->Accepts(entry);
      CHECK(isAccepted == (entry.name == "Speed" || entry.name == "Target"));
   }
}


TEST_CASE("Field values are saved with the scene, and only those set", "[Scripting][Fields]") {
   FieldFixture fixture;
   const Entity target = fixture.GetScene().CreateEntity("Target");
   const Id targetId = fixture.GetScene().Get<const Id>(target);
   std::string fields;
   fields = SetScriptField(fields, "Speed", Float(0.1));
   fields = SetScriptField(fields, "Target", {.type = ScriptFieldType::Entity, .value = targetId});
   fields = SetScriptField(fields, "Mood", Enum("Angry"));
   fields = SetScriptField(fields, "Turn", {.type = ScriptFieldType::Quaternion, .value = std::array{0.0f, 0.70710677f, 0.0f, 0.70710677f}});
   const Entity cube = fixture.AddScripted("Cube", "Tests.Fields.FieldReporter", fields);
   const Entity plain = fixture.AddScripted("Plain", "Tests.Fields.FieldReporter");

   const std::string text = SerializeScene(fixture.GetScene(), GetComponents(), fixture.directory.GetPath());
   // A nested object, which the entity's Id is written into as the rest of the file writes Ids.
   CHECK(text.find(std::format(R"("value": "{}")", targetId)) != std::string::npos);
   // A component with nothing set has no "fields".
   CHECK(text.find(R"("fields")") != std::string::npos);
   CHECK(text.find(R"("fields")") == text.rfind(R"("fields")"));

   Scene loaded = DeserializeScene(text, GetComponents(), fixture.directory.GetPath());
   const Entity loadedCube = loaded.FindEntity(fixture.GetScene().Get<const Id>(cube));
   const Entity loadedPlain = loaded.FindEntity(fixture.GetScene().Get<const Id>(plain));
   REQUIRE_FALSE(loadedCube.IsNull());
   REQUIRE_FALSE(loadedPlain.IsNull());
   CHECK(loaded.Get<Script>(loadedPlain).Fields.empty());
   const std::string& loadedFields = loaded.Get<Script>(loadedCube).Fields;
   // Scene files keep numbers as floats, which is all a float field needs.
   const std::optional<ScriptFieldValue> speed = FindEntry(loadedFields, "Speed");
   REQUIRE(speed);
   CHECK(static_cast<float>(std::get<double>(speed->value)) == 0.1f);
   CHECK(FindEntry(loadedFields, "Target") == ScriptFieldValue{.type = ScriptFieldType::Entity, .value = targetId});
   CHECK(FindEntry(loadedFields, "Mood") == Enum("Angry"));
   CHECK(FindEntry(loadedFields, "Turn") == ScriptFieldValue{.type = ScriptFieldType::Quaternion, .value = std::array{0.0f, 0.70710677f, 0.0f, 0.70710677f}});

   // The loaded scene plays with them.
   LogCapture capture;
   fixture.world.SetScene(std::move(loaded));
   fixture.Frame();
   CHECK(capture.GetMessages("FieldReporter Cube OnCreate") == std::vector<std::string>{"FieldReporter Cube OnCreate Count=1 Speed=0.10 Text=default Mood=Angry Target=Target Offset=(0,0,0) Hinge=null TurnW=0.71"});
}


TEST_CASE("A field's new default reaches the scripts that do not set it, and changed fields keep their values", "[Scripting][Fields]") {
   FieldFixture fixture(GetScriptsPath("ReloadV1/ReloadScripts.dll"));
   LogCapture capture;
   CHECK(fixture.GetClass("Tests.Reload.Tuned").FindField("Speed")->defaultValue == Float(1.0));
   std::string fields;
   fields = SetScriptField(fields, "Count", Int(7));
   fields = SetScriptField(fields, "Label", Text("tuned"));
   const Entity set = fixture.AddScripted("Set", "Tests.Reload.Tuned", fields);
   fixture.AddScripted("Unset", "Tests.Reload.Tuned");
   fixture.Frame();
   CHECK(capture.Contains("Tuned v1 Set Speed=1.00 Count=7 Label=tuned"));
   CHECK(capture.Contains("Tuned v1 Unset Speed=1.00 Count=1 Label=v1"));

   // Stop playing, and change the code: Speed's default is now 2, Count is a float, and Label is
   // gone. The scene is as it was before playing, as the editor keeps it.
   fixture.world.SetSimulating(false);
   fixture.scripts->ReloadScripts(GetScriptsPath("ReloadV2/ReloadScripts.dll"));
   const ScriptClassDescription& tuned = fixture.GetClass("Tests.Reload.Tuned");
   CHECK(tuned.FindField("Speed")->defaultValue == Float(2.0));
   CHECK(tuned.FindField("Count")->type == ScriptFieldType::Float);
   CHECK_FALSE(tuned.FindField("Label"));

   capture.Clear();
   fixture.world.SetSimulating(true);
   fixture.Frame();
   CHECK(capture.Contains("Tuned v2 Set Speed=2.00 Count=1.50"));
   CHECK(capture.Contains("Tuned v2 Unset Speed=2.00 Count=1.50"));

   // The values that no longer fit are still there, for the editor to show as stale, and to go
   // back into effect if the code changes back.
   const std::string& saved = fixture.GetScene().Get<Script>(set).Fields;
   CHECK(FindEntry(saved, "Count") == Int(7));
   CHECK(FindEntry(saved, "Label") == Text("tuned"));

   fixture.world.SetSimulating(false);
   fixture.scripts->ReloadScripts(GetScriptsPath("ReloadV1/ReloadScripts.dll"));
   capture.Clear();
   fixture.world.SetSimulating(true);
   fixture.Frame();
   CHECK(capture.Contains("Tuned v1 Set Speed=1.00 Count=7 Label=tuned"));
}


TEST_CASE("A playing script's fields can be read and set", "[Scripting][Fields]") {
   FieldFixture fixture;
   LogCapture capture;
   const Entity cube = fixture.AddScripted("Cube", "Tests.Fields.FieldReporter", SetScriptField({}, "Count", Int(5)));
   const Entity target = fixture.GetScene().CreateEntity("Target");
   fixture.Frame();

   const std::optional<std::string> live = fixture.scripts->GetScriptFields(cube);
   REQUIRE(live);
   // Every exposed field, set or not, entities by Id.
   CHECK(FindEntry(*live, "Count") == Int(5));
   CHECK(FindEntry(*live, "Speed") == Float(1.0));
   CHECK(FindEntry(*live, "Target") == ScriptFieldValue{.type = ScriptFieldType::Entity, .value = Id{}});

   CHECK(fixture.scripts->SetScriptField(cube, "Speed", Float(3.0)));
   CHECK(fixture.scripts->SetScriptField(cube, "Mood", Enum("Angry")));
   CHECK(fixture.scripts->SetScriptField(cube, "Target", {.type = ScriptFieldType::Entity, .value = fixture.GetScene().Get<const Id>(target)}));
   // A field it does not have, a value of another type, and an enum value it does not have.
   CHECK_FALSE(fixture.scripts->SetScriptField(cube, "Missing", Float(3.0)));
   CHECK_FALSE(fixture.scripts->SetScriptField(cube, "Count", Float(3.0)));
   CHECK_FALSE(fixture.scripts->SetScriptField(cube, "Mood", Enum("Furious")));

   capture.Clear();
   fixture.Frame();
   CHECK(capture.GetMessages("FieldReporter Cube OnUpdate") == std::vector<std::string>{"FieldReporter Cube OnUpdate Count=5 Speed=3.00 Text=default Mood=Angry Target=Target Offset=(0,0,0) Hinge=null TurnW=1.00"});
   // Setting a field is not a call into the script: OnCreate does not run again.
   CHECK_FALSE(capture.Contains("OnCreate"));

   // An entity with no script instance has nothing to read or set.
   CHECK_FALSE(fixture.scripts->GetScriptFields(target));
   CHECK_FALSE(fixture.scripts->SetScriptField(target, "Speed", Float(3.0)));
}
