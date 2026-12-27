#include "Pikzel/AI/SteeringAgent.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Gameplay/ThirdPersonCamera.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptApi.h"
#include "Pikzel/Scripting/ScriptComponents.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptInterop.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// Typed component access from C# (docs/Scripting.md, "Component access"): the generated wrappers
// in Pikzel.Managed/Generated/Components.g.cs, the table they carry, how the engine resolves it,
// and the generic field functions behind them.

using namespace Pikzel;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::Equals;

namespace {

std::filesystem::path
GetTestScriptsPath() {
   return Filesystem::GetExecutableDirectory() / "TestScripts" / "TestScripts.dll";
}


std::string
ReadText(const std::filesystem::path& path) {
   std::ifstream file(path, std::ios::binary);
   std::stringstream text;
   text << file.rdbuf();
   return text.str();
}


std::string
WithoutCarriageReturns(std::string text) {
   std::erase(text, '\r');
   return text;
}


// A world running scripts, as in ScriptSystemTests.cpp.
struct ScriptFixture {
   ScriptHost host;
   TemporaryDirectory directory{"ScriptComponentTests"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, {}};
   ScriptSystem* scripts = nullptr;

   ScriptFixture() {
      REQUIRE(host.LoadGameAssembly(GetTestScriptsPath()));
      auto system = std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets);
      scripts = system.get();
      world.AddGameplaySystem(std::move(system));
   }

   Scene& GetScene() {
      return world.GetScene();
   }

   Entity AddScripted(const std::string& name, const std::string& className) {
      const Entity entity = GetScene().CreateEntity(name);
      GetScene().Add<Script>(entity, Script{.ClassName = className});
      return entity;
   }

   void Frame() {
      world.Update({}, 1.0f / 60.0f);
   }
};


// The NativeApi's functions called directly, as Pikzel.Managed calls them, without a script: for
// what the generated C# never does, such as setting a read-only field, which has no setter there.
struct NativeFixture {
   TemporaryDirectory directory{"ScriptComponentNativeTests"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, {}};
   NativeApi api{};
   std::vector<ScriptComponentBinding> bindings;
   std::unordered_set<uint64_t> reportedStaleHandles;
   std::set<std::pair<uint64_t, int32_t>> reportedMissingComponents;
   std::vector<Entity> pendingDestroys;
   std::vector<Entity> queryResults;
   ScriptContext context;
   static constexpr uint32_t Session = 1;

   explicit NativeFixture(const ComponentRegistry& registry = GetScriptTestComponents())
   : bindings(ResolveScriptComponents(registry, MakeScriptComponentTable(GetScriptTestComponents())).value())
   , context{.scene = world.GetScene(), .actions = world.GetInputMap(), .physics = world.GetPhysics(), .cameras = world.GetCameras(), .session = Session, .reportedStaleHandles = reportedStaleHandles, .reportedMissingComponents = reportedMissingComponents, .pendingDestroys = pendingDestroys, .queryResults = queryResults, .components = bindings} {
      SetScriptComponentApiFunctions(api);
   }

   uint64_t Handle(const Entity entity) const {
      return ToScriptHandle(entity, Session);
   }

   // The indices the generated wrappers use for a component and one of its fields.
   int32_t ComponentIndex(const std::string_view component) const {
      const auto found = std::ranges::find(bindings, component, &ScriptComponentBinding::name);
      REQUIRE(found != bindings.end());
      return static_cast<int32_t>(found - bindings.begin());
   }

   int32_t FieldIndex(const std::string_view component, const std::string_view field) const {
      const std::vector<ScriptComponentName> table = MakeScriptComponentTable(GetScriptTestComponents());
      const ScriptComponentName& entry = table[static_cast<size_t>(ComponentIndex(component))];
      const auto found = std::ranges::find(entry.fields, field, &ScriptComponentName::Field::name);
      REQUIRE(found != entry.fields.end());
      return static_cast<int32_t>(found - entry.fields.begin());
   }
};


// A component registered under an engine component's name, with fields of other names and types:
// what a Pikzel.Managed generated from another version of the engine would find.
struct OtherLight {
   float Brightness = 1.0f;
   uint32_t Type = 0;
   float Intensity = 1.0f;
};

}


TEST_CASE("The checked-in component wrappers are up to date", "[Scripting]") {
   // The build regenerates Components.g.cs whenever the engine changes (see
   // src/Pikzel.Managed/CMakeLists.txt), and the file is checked in. If this fails, the engine's
   // components changed and the file was not rebuilt and committed with them.
   const std::filesystem::path path = std::filesystem::path(PKZL_SOURCE_DIRECTORY) / "src" / "Pikzel.Managed" / "Generated" / "Components.g.cs";
   REQUIRE(std::filesystem::exists(path));
   CHECK(WithoutCarriageReturns(ReadText(path)) == WithoutCarriageReturns(GenerateScriptComponents(GetScriptTestComponents())));
}


TEST_CASE("Changing a component changes the generated wrappers", "[Scripting]") {
   ComponentRegistry registry;
   RegisterSceneComponents(registry);
   const std::string before = GenerateScriptComponents(registry);

   registry.Register<OtherLight>("Glow").Field<&OtherLight::Brightness>("brightness").Field<&OtherLight::Intensity>("intensity", {.isEditable = false});
   const std::string after = GenerateScriptComponents(registry);
   CHECK(after != before);
   CHECK_THAT(after, ContainsSubstring("public readonly partial struct Glow"));
   CHECK_THAT(after, ContainsSubstring("public float Brightness {"));
   // Read only: a getter and no setter.
   CHECK_THAT(after, ContainsSubstring("public float Intensity {\n      get => ComponentAccess.GetFloat(Entity, ComponentIndex, 1);\n   }\n"));
}


TEST_CASE("The component table survives writing and reading", "[Scripting]") {
   const std::vector<ScriptComponentName> table = MakeScriptComponentTable(GetScriptTestComponents());
   const auto parsed = ParseScriptComponentTable(WriteScriptComponentTable(table));
   REQUIRE(parsed.has_value());
   REQUIRE(parsed->size() == table.size());
   for (size_t i = 0; i < table.size(); ++i) {
      CHECK((*parsed)[i].name == table[i].name);
      REQUIRE((*parsed)[i].fields.size() == table[i].fields.size());
      for (size_t j = 0; j < table[i].fields.size(); ++j) {
         CHECK((*parsed)[i].fields[j].name == table[i].fields[j].name);
         CHECK((*parsed)[i].fields[j].type == table[i].fields[j].type);
         CHECK((*parsed)[i].fields[j].isEditable == table[i].fields[j].isEditable);
      }
   }

   CHECK_FALSE(ParseScriptComponentTable("").has_value());
   CHECK_FALSE(ParseScriptComponentTable("{}").has_value());
   CHECK_FALSE(ParseScriptComponentTable(R"([{"name": "Light"}])").has_value());
   CHECK_FALSE(ParseScriptComponentTable(R"([{"name": "Light", "fields": [{"name": "intensity", "type": "Float"}]}])").has_value());
}


TEST_CASE("Components with nothing scripts see have no wrapper", "[Scripting]") {
   const std::vector<ScriptComponentName> table = MakeScriptComponentTable(GetScriptTestComponents());
   const auto has = [&](const std::string_view name) {
      return std::ranges::contains(table, name, &ScriptComponentName::name);
   };
   CHECK(has("Light"));
   CHECK(has("Animator"));
   CHECK(has("HingeJoint"));
   CHECK_FALSE(has("Name"));
   CHECK_FALSE(has("Script"));

   // Strings and maps are left out of a component that has them.
   const auto animator = std::ranges::find(table, "Animator", &ScriptComponentName::name);
   CHECK(std::ranges::contains(animator->fields, "speed", &ScriptComponentName::Field::name));
   CHECK_FALSE(std::ranges::contains(animator->fields, "inputs", &ScriptComponentName::Field::name));
}


TEST_CASE("A table from other components is refused", "[Scripting]") {
   const std::vector<ScriptComponentName> table = MakeScriptComponentTable(GetScriptTestComponents());

   SECTION("The engine's own resolve, every field bound") {
      const auto bindings = ResolveScriptComponents(GetScriptTestComponents(), table);
      REQUIRE(bindings.has_value());
      REQUIRE(bindings->size() == table.size());
      for (size_t i = 0; i < table.size(); ++i) {
         CHECK((*bindings)[i].component != nullptr);
         CHECK((*bindings)[i].fields.size() == table[i].fields.size());
         CHECK(std::ranges::none_of((*bindings)[i].fields, [](const FieldDescription* field) {
            return field == nullptr;
         }));
      }
   }

   SECTION("A component the program does not register is left unbound") {
      ComponentRegistry registry;
      RegisterSceneComponents(registry);
      const auto bindings = ResolveScriptComponents(registry, table);
      REQUIRE(bindings.has_value());
      const auto player = std::ranges::find(*bindings, "PlayerCharacter", &ScriptComponentBinding::name);
      REQUIRE(player != bindings->end());
      CHECK(player->component == nullptr);
   }

   SECTION("A field renamed, retyped, or made read only") {
      std::vector<ScriptComponentName> changed = table;
      ScriptComponentName& light = *std::ranges::find(changed, "Light", &ScriptComponentName::name);
      std::ranges::find(light.fields, "intensity", &ScriptComponentName::Field::name)->name = "brightness";
      std::ranges::find(light.fields, "color", &ScriptComponentName::Field::name)->type = "Vector3";
      std::ranges::find(light.fields, "type", &ScriptComponentName::Field::name)->type = "Enum(Directional=0,Point=1)";
      std::ranges::find(light.fields, "innerConeAngle", &ScriptComponentName::Field::name)->isEditable = false;

      const auto bindings = ResolveScriptComponents(GetScriptTestComponents(), changed);
      REQUIRE_FALSE(bindings.has_value());
      CHECK_THAT(bindings.error(), ContainsSubstring("Light.brightness: the component has no such field"));
      CHECK_THAT(bindings.error(), ContainsSubstring("Light.color: the scripts have it as Vector3, the engine as Float3"));
      CHECK_THAT(bindings.error(), ContainsSubstring("Light.type: the scripts have it as Enum(Directional=0,Point=1), the engine as Enum(Directional=0,Point=1,Spot=2)"));
      CHECK_THAT(bindings.error(), ContainsSubstring("Light.innerConeAngle: the scripts have it as read-only, the engine as editable"));
   }

   SECTION("The script system refuses to start") {
      ComponentRegistry registry;
      registry.Register<OtherLight>("Light").Field<&OtherLight::Brightness>("brightness").Field<&OtherLight::Type>("type").Field<&OtherLight::Intensity>("intensity", {.isScriptVisible = false});
      ScriptHost host;
      const TemporaryDirectory directory("ScriptComponentRefusal");
      JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
      AssetManager assets({.directory = directory.GetPath()}, backgroundJobs);
      CHECK_THROWS_WITH(ScriptSystem(host, registry, assets), ContainsSubstring("Light.type: the scripts have it as Enum(Directional=0,Point=1,Spot=2), the engine as Uint32") && ContainsSubstring("Light.intensity: the scripts have it as Float, the engine as a field scripts do not see"));
   }
}


TEST_CASE("Scripts read and write every kind of field", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();

   const Entity lamp = scene.CreateEntity("Lamp");
   scene.Add<Light>(lamp, Light{.Type = LightType::Point, .Color = {1.0f, 0.5f, 0.25f}});
   const Entity camera = scene.CreateEntity("Camera");
   const Entity player = fixture.AddScripted("Player", "Tests.ComponentRoundTripScript");
   scene.Add<ThirdPersonCamera>(camera, ThirdPersonCamera{.Target = scene.Get<const Id>(player)});
   scene.Add<Animator>(player, Animator{.Speed = 0.5f, .IsLooping = false});
   scene.Add<Collider>(player, Collider{.Center = rtm::vector_set(0.0f, 1.0f, 0.0f), .Layer = 2});
   scene.Get<Transform>(player).Rotation = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), 0.5f);

   fixture.Frame();

   CHECK_THAT(capture.GetMessages("Components read"), Equals(std::vector<std::string>{"Components read looping=False speed=0.50 layer=2 color=(1.00,0.50,0.25) center=(0.00,1.00,0.00) rotation=(0.25,0.00,0.00,0.97) type=Point graph=00000000000000000000000000000000 target=Player"}));
   CHECK_THAT(capture.GetMessages("Components wrote"), Equals(std::vector<std::string>{"Components wrote looping=True speed=1.50 layer=3 color=(0.25,0.50,1.00) center=(1.00,2.00,3.00) rotation=(0.00,0.25,0.00,0.97) type=Spot graph=0123456789abcdef0011223344556677 target=Player"}));

   // What the script wrote reached the components.
   const Animator& animator = scene.Get<Animator>(player);
   CHECK(animator.IsLooping);
   CHECK(animator.Speed == 1.5f);
   CHECK(animator.Graph == AssetId{.High = 0x0123456789abcdef, .Low = 0x0011223344556677});
   const Collider& collider = scene.Get<Collider>(player);
   CHECK(collider.Layer == 3);
   CHECK(rtm::vector_get_z(collider.Center) == 3.0f);
   const Light& light = scene.Get<Light>(lamp);
   CHECK(light.Type == LightType::Spot);
   CHECK(light.Color == std::array{0.25f, 0.5f, 1.0f});
   CHECK(std::abs(rtm::quat_get_y(scene.Get<Transform>(player).Rotation) - std::sin(0.25f)) < 1e-5f);
   CHECK(scene.Get<ThirdPersonCamera>(camera).Target == scene.Get<const Id>(player));
}


TEST_CASE("Missing components and stale entities fail safely", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   const Entity lamp = scene.CreateEntity("Lamp");
   scene.Add<Light>(lamp, Light{.Intensity = 3.0f});
   fixture.AddScripted("Player", "Tests.MissingComponentScript");

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Missing has"), Equals(std::vector<std::string>{"Missing has=False try=False lamp=True null=False"}));
   // Defaults are read from a component the entity does not have, and writing it does nothing.
   CHECK_THAT(capture.GetMessages("Missing read"), Equals(std::vector<std::string>{"Missing read intensity=0.00 type=Directional color=(0.00,0.00,0.00)"}));
   CHECK(capture.GetMessages("as a Light, which it does not have").size() == 1);

   // OnUpdate, in the same frame, wrote the lamp; its use of the missing Light is not reported again.
   CHECK(scene.Get<Light>(lamp).Intensity == 7.0f);
   fixture.Frame();
   CHECK(capture.GetMessages("as a Light, which it does not have").size() == 1);

   // The lamp goes; the script's Light of it is stale, and reads and writes nothing.
   scene.DestroyEntity(lamp);
   fixture.Frame();
   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Missing frame"), Equals(std::vector<std::string>{"Missing frame=1 lamp=3.00 valid=True", "Missing frame=2 lamp=7.00 valid=True", "Missing frame=3 lamp=0.00 valid=False", "Missing frame=4 lamp=0.00 valid=False"}));
}


TEST_CASE("Scripts add and remove components", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   const Entity entity = fixture.AddScripted("Player", "Tests.AddRemoveComponentScript");
   scene.Add<Collider>(entity, Collider{});

   fixture.Frame();
   // Adding one the entity has returns the one it has; removing one it does not have says so.
   CHECK_THAT(capture.GetMessages("AddRemove"), Equals(std::vector<std::string>{"AddRemove light=True intensity=12.00 removed=True again=False collider=False transform=False"}));
   CHECK(capture.Contains("A script removed an entity's Transform, which every entity has"));
   REQUIRE(scene.Has<Light>(entity));
   CHECK(scene.Get<Light>(entity).Intensity == 12.0f);
   CHECK_FALSE(scene.Has<Collider>(entity));
}


TEST_CASE("Scripts give a steering agent its goal", "[Scripting]") {
   ScriptFixture fixture;
   const Entity entity = fixture.AddScripted("Drone", "Tests.SteeringScript");
   fixture.GetScene().Add<SteeringAgent>(entity);

   fixture.Frame();
   const SteeringAgent& agent = fixture.GetScene().Get<SteeringAgent>(entity);
   CHECK(agent.HasGoal);
   CHECK(rtm::vector_all_near_equal3(agent.Goal, rtm::vector_set(1.0f, 2.0f, 3.0f), 1e-6f));
   CHECK(rtm::vector_all_near_equal3(agent.GoalVelocity, rtm::vector_set(4.0f, 0.0f, 0.0f), 1e-6f));

   fixture.Frame();
   CHECK_FALSE(agent.HasGoal);
}


TEST_CASE("Read-only fields have no setter in C#", "[Scripting]") {
   // The C# compiler is what enforces this: "joint.CurrentAngle = 1.0f;" does not compile. The
   // script asks by reflection whether each property can be written.
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Player", "Tests.ReadOnlyFieldsScript");
   fixture.Frame();
   CHECK_THAT(capture.GetMessages("ReadOnly"), Equals(std::vector<std::string>{"ReadOnly mesh=False angle=False broken=True speed=True"}));
}


TEST_CASE("Values the engine would not hold are refused", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   const Entity entity = fixture.AddScripted("Player", "Tests.InvalidValuesScript");
   scene.Add<Light>(entity, Light{.Type = LightType::Spot, .Intensity = 2.0f});

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Invalid"), Equals(std::vector<std::string>{"Invalid intensity=2.00 color=(1.00,1.00,1.00) type=Spot"}));
   CHECK(capture.Contains("A script set intensity to a value that is not finite"));
   CHECK(capture.Contains("A script set color to a value that is not finite"));
   CHECK(capture.Contains("A script set type to 99, which is none of its values"));
}


TEST_CASE("The field functions refuse what the wrappers never ask", "[Scripting]") {
   NativeFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.world.GetScene();
   const Entity entity = scene.CreateEntity("Door");
   scene.Add<Light>(entity, Light{.Intensity = 2.0f});
   const uint64_t handle = fixture.Handle(entity);
   const int32_t light = fixture.ComponentIndex("Light");
   const int32_t intensity = fixture.FieldIndex("Light", "intensity");

   float value = 0.0f;
   REQUIRE(fixture.api.getFloatField(&fixture.context, handle, light, intensity, &value) != 0);
   CHECK(value == 2.0f);
   CHECK(fixture.api.setFloatField(&fixture.context, handle, light, intensity, 4.0f) != 0);
   CHECK(scene.Get<Light>(entity).Intensity == 4.0f);

   SECTION("A read-only field is not written") {
      const int32_t joint = fixture.ComponentIndex("HingeJoint");
      const int32_t angle = fixture.FieldIndex("HingeJoint", "currentAngle");
      scene.Add<HingeJoint>(entity, HingeJoint{});
      CHECK(fixture.api.setFloatField(&fixture.context, handle, joint, angle, 1.0f) == 0);
      CHECK(scene.Get<HingeJoint>(entity).CurrentAngle == 0.0f);
      CHECK(capture.Contains("A script set HingeJoint.currentAngle, which is read only"));
   }

   SECTION("A field asked for as another type, or out of range, is not touched") {
      uint32_t number = 0;
      CHECK(fixture.api.getUint32Field(&fixture.context, handle, light, intensity, &number) == 0);
      CHECK(fixture.api.setFloatField(&fixture.context, handle, light, 1000, 1.0f) == 0);
      CHECK(fixture.api.setFloatField(&fixture.context, handle, -1, intensity, 1.0f) == 0);
      CHECK(scene.Get<Light>(entity).Intensity == 4.0f);
   }

   SECTION("A stale entity is refused") {
      scene.DestroyEntity(entity);
      CHECK(fixture.api.getFloatField(&fixture.context, handle, light, intensity, &value) == 0);
      CHECK(fixture.api.hasComponent(&fixture.context, handle, light) == 0);
   }
}


TEST_CASE("A component the program does not register is never found", "[Scripting]") {
   ComponentRegistry registry;
   RegisterSceneComponents(registry);
   NativeFixture fixture(registry);
   const LogCapture capture;
   const Entity entity = fixture.world.GetScene().CreateEntity("Player");
   const int32_t player = fixture.ComponentIndex("PlayerCharacter");
   const int32_t field = 0;

   CHECK(fixture.api.hasComponent(&fixture.context, fixture.Handle(entity), player) == 0);
   CHECK(fixture.api.addComponent(&fixture.context, fixture.Handle(entity), player) == 0);
   float value = 0.0f;
   CHECK(fixture.api.getFloatField(&fixture.context, fixture.Handle(entity), player, field, &value) == 0);
   CHECK(capture.Contains("which this program does not register"));
}


TEST_CASE("Scripts swap a mesh's materials", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   constexpr AssetId alarm{.High = 0xa1a, .Low = 1};
   constexpr AssetId other{.High = 0xa1a, .Low = 2};
   const Entity entity = fixture.AddScripted("Lamp", "Tests.MaterialScript");
   scene.Add<MeshInstance>(entity);
   Script& script = scene.Get<Script>(entity);
   script.Fields = SetScriptField(script.Fields, "Alarm", {.type = ScriptFieldType::Material, .value = alarm});
   script.Fields = SetScriptField(script.Fields, "Others", {.type = ScriptFieldType::Material, .isList = true, .items = {ScriptValue(other), ScriptValue(Guid{})}});

   // What the renderer is asked to load: every material the fields name, and no null.
   CHECK_THAT(ListScriptMaterials(scene), Equals(std::vector<AssetId>{alarm, other}));

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Material own"), Equals(std::vector<std::string>{"Material own=True given=True others=2"}));
   CHECK(capture.Contains("A script used material -1 of a MeshInstance"));
   // Part 0 keeps the mesh's own.
   CHECK(scene.Get<MeshInstance>(entity).Materials == std::vector<MaterialOverride>{{}, {.Material = alarm}});
   const std::span<const AssetId> created = fixture.scripts->GetCreatedMaterials();
   CHECK_THAT(std::vector<AssetId>(created.begin(), created.end()), Equals(std::vector<AssetId>{alarm, other}));

   // Given back, it leaves no overrides behind, and no script started this frame.
   fixture.Frame();
   CHECK(scene.Get<MeshInstance>(entity).Materials.empty());
   CHECK(fixture.scripts->GetCreatedMaterials().empty());
}


TEST_CASE("Scripts drive an Animator's graph inputs and triggers, and read its curves", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   const Entity lamp = scene.CreateEntity("Lamp");
   const Entity entity = fixture.AddScripted("Player", "Tests.AnimatorInputScript");
   scene.Add<Animator>(entity, Animator{.Curves = {{.name = "RightHandGrip", .value = 0.75f}}});

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Animator speed"), Equals(std::vector<std::string>{"Animator speed=2.50 crouching=1.00 lookAt=(1.00,2.00,3.00) missing=False"}));
   // A curve the pose does not have reads as 0.
   CHECK_THAT(capture.GetMessages("Animator curves"), Equals(std::vector<std::string>{"Animator curves grip=0.75 missing=0.00"}));

   // The script wrote them where the C++ PlayerCharacter does: what the animation system hands the
   // graph on its next update (tests/Animation cover the graph reading them). With no graph to play,
   // nothing consumes the trigger, so it is still there.
   const Animator& animator = scene.Get<Animator>(entity);
   CHECK(animator.Inputs.at("Speed") == 2.5f);
   CHECK(animator.Inputs.at("IsCrouching") == 1.0f);
   CHECK(rtm::vector_get_y(animator.Vector3Inputs.at("LookAt")) == 2.0f);
   CHECK(std::abs(rtm::quat_get_x(animator.QuaternionInputs.at("Aim")) - std::sin(0.125f)) < 1e-5f);
   CHECK(std::ranges::contains(animator.Triggers, std::string("Jump")));
   CHECK(animator.Targets.at("Hand") == scene.Get<const Id>(lamp));
   CHECK(rtm::vector_get_z(animator.TargetTransforms.at("Grip").Translation) == 6.0f);
   CHECK_FALSE(animator.TargetTransforms.contains("Dropped"));
}
