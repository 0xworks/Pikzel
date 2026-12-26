#include "Editor/EditorTestUtils.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/EulerAngles.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/MultiEdit.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <any>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

const pk::AssetId s_LampPrefab = pk::DeriveGuid({}, "Prefabs/Lamp");
const pk::AssetId s_Brick = pk::DeriveGuid({}, "Materials/Brick");


// Edits the active entity and has it copied to the others selected, as the properties panel does.
struct Panel {
   EditorFixture& editor;
   pk::EntityEditRecorder recorder;
   pk::MultiEdit multiEdit;
   std::optional<pk::EulerAngleEdit> rotationEdit;

   std::vector<pk::Entity> GetOthers() const {
      std::vector<pk::Entity> others;
      for (const pk::Entity entity : editor.context.selection.GetEntities()) {
         if (entity != editor.context.selection.GetActive()) {
            others.push_back(entity);
         }
      }
      return others;
   }

   // One frame, in which a widget changes the active entity's T as change does.
   template<typename T, typename Change>
   void Edit(Change&& change, const bool isUnderWay = false) {
      pk::Scene& scene = editor.scene;
      const pk::Entity active = editor.context.selection.GetActive();
      const std::vector<pk::Entity> others = GetOthers();
      const pk::ComponentDescription& description = *editor.components.Find<T>();
      recorder.Begin(scene, editor.components, active);
      const std::any before = description.copy(scene, active);
      change(scene.Get<T>(active));
      recorder.Include(scene, editor.components, others);
      multiEdit.CopyChanges(scene, description, before, active, others, rotationEdit);
      recorder.End(editor.context, true, isUnderWay, "Edit");
   }

   // The widget is let go of, with no change in that frame.
   void Release() {
      recorder.Begin(editor.scene, editor.components, editor.context.selection.GetActive());
      recorder.End(editor.context, false, false, {});
   }

   // Sets one of the angles that shown, which the active entity's rotation has, as RotationEditor does.
   void EditAngle(std::array<float, 3>& shown, const std::size_t axis, const float degrees, const bool isUnderWay = false) {
      rotationEdit = pk::EulerAngleEdit{.before = shown};
      shown[axis] = degrees;
      const rtm::quatf rotation = pk::FromEulerDegrees(shown);
      rtm::quat_store(rotation, rotationEdit->rotation.data());
      rotationEdit->degrees[axis] = degrees;
      Edit<pk::Transform>([&](pk::Transform& transform) {
         transform.Rotation = rotation;
      },
                          isUnderWay);
      rotationEdit.reset();
   }
};


std::array<float, 3>
ToArray(const rtm::vector4f& vector) {
   std::array<float, 3> result = {};
   rtm::vector_store3(vector, result.data());
   return result;
}


void
CheckRotation(const pk::Transform& transform, const std::array<float, 3>& degrees) {
   // A quaternion and its negation are the same rotation.
   CHECK(std::abs(static_cast<float>(rtm::quat_dot(transform.Rotation, pk::FromEulerDegrees(degrees)))) == Catch::Approx(1.0f).margin(1e-5f));
}


// Three lights that differ in everything, the last of them active.
struct Lights {
   pk::Entity a;
   pk::Entity b;
   pk::Entity active;

   explicit Lights(EditorFixture& editor) {
      const auto make = [&](const char* name, const float value) {
         const pk::Entity entity = editor.scene.CreateEntity(name);
         editor.scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(value, value + 1.0f, value + 2.0f);
         editor.scene.Add<pk::Light>(entity, pk::Light{.Color = {0.1f * value, 0.2f * value, 0.3f * value}, .Intensity = value, .Range = value});
         return entity;
      };
      a = make("A", 1.0f);
      b = make("B", 2.0f);
      active = make("Active", 3.0f);
      editor.context.selection.Set({a, b, active});
   }
};


const pk::FieldComparison&
GetField(const pk::EntityComparison& comparison, const pk::ComponentDescription* component, const std::string_view field) {
   REQUIRE(component != nullptr);
   const pk::ComponentComparison* shared = comparison.FindShared(*component);
   REQUIRE(shared != nullptr);
   const pk::FieldComparison* found = shared->FindField(field);
   REQUIRE(found != nullptr);
   return *found;
}


std::optional<pk::ScriptFieldValue>
FindSavedField(const pk::Script& script, const std::string& name) {
   for (const pk::ScriptFieldEntry& entry : pk::ReadScriptFields(script.Fields).value()) {
      if (entry.name == name) {
         return entry.value;
      }
   }
   return std::nullopt;
}

}


TEST_CASE("Only the field that was edited is copied", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   Panel panel{editor};

   panel.Edit<pk::Light>([](pk::Light& light) {
      light.Intensity = 50.0f;
   });
   for (const pk::Entity entity : {lights.a, lights.b, lights.active}) {
      CHECK(scene.Get<pk::Light>(entity).Intensity == 50.0f);
   }
   CHECK(scene.Get<pk::Light>(lights.a).Range == 1.0f);
   CHECK(scene.Get<pk::Light>(lights.b).Range == 2.0f);
   CHECK(scene.Get<pk::Light>(lights.a).Color == std::array{0.1f, 0.2f, 0.3f});

   // A color is picked as one thing, so all of it is copied.
   panel.Edit<pk::Light>([](pk::Light& light) {
      light.Color[0] = 1.0f;
   });
   CHECK(scene.Get<pk::Light>(lights.a).Color == scene.Get<pk::Light>(lights.active).Color);
}


TEST_CASE("Editing one axis of a vector leaves the others' other axes alone", "[Editor][MultiEdit]") {
   EditorFixture editor;
   const Lights lights(editor);
   Panel panel{editor};
   panel.Edit<pk::Transform>([](pk::Transform& transform) {
      transform.Translation = rtm::vector_set_y(transform.Translation, 10.0f);
   });
   CHECK(ToArray(editor.scene.Get<pk::Transform>(lights.a).Translation) == std::array{1.0f, 10.0f, 3.0f});
   CHECK(ToArray(editor.scene.Get<pk::Transform>(lights.b).Translation) == std::array{2.0f, 10.0f, 4.0f});
   CHECK(ToArray(editor.scene.Get<pk::Transform>(lights.active).Translation) == std::array{3.0f, 10.0f, 5.0f});
}


TEST_CASE("Editing one angle of a rotation leaves the others' other angles alone", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   scene.Get<pk::Transform>(lights.a).Rotation = pk::FromEulerDegrees({10.0f, 20.0f, 30.0f});
   std::array<float, 3> shown = {0.0f, 0.0f, 0.0f};
   Panel panel{editor};

   panel.EditAngle(shown, 0, 45.0f);
   CheckRotation(scene.Get<pk::Transform>(lights.a), {45.0f, 20.0f, 30.0f});
   CheckRotation(scene.Get<pk::Transform>(lights.b), {45.0f, 0.0f, 0.0f});

   // Dragged past 90 degrees, where the rotation alone would give other angles.
   for (const float degrees : {80.0f, 89.0f, 95.0f, 120.0f}) {
      panel.EditAngle(shown, 1, degrees, true);
      CheckRotation(scene.Get<pk::Transform>(lights.a), {45.0f, degrees, 30.0f});
   }
   panel.Release();

   // The angles are worked out afresh once something else has turned the entity.
   scene.Get<pk::Transform>(lights.a).Rotation = pk::FromEulerDegrees({5.0f, 6.0f, 7.0f});
   panel.EditAngle(shown, 2, 15.0f);
   CheckRotation(scene.Get<pk::Transform>(lights.a), {5.0f, 6.0f, 15.0f});
   CheckRotation(scene.Get<pk::Transform>(lights.b), {45.0f, 120.0f, 15.0f});
}


TEST_CASE("Entities with the same rotation still have the same one after an angle is edited", "[Editor][MultiEdit]") {
   // The panel shows the active entity's angles as 0, 100, 0. The others' rotations alone could as
   // well be 180, 80, 180, which setting Y would turn another way.
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   std::array<float, 3> shown = {0.0f, 100.0f, 0.0f};
   for (const pk::Entity entity : editor.context.selection.GetEntities()) {
      scene.Get<pk::Transform>(entity).Rotation = pk::FromEulerDegrees(shown);
   }
   Panel panel{editor};

   panel.EditAngle(shown, 1, 110.0f);
   for (const pk::Entity entity : editor.context.selection.GetEntities()) {
      CheckRotation(scene.Get<pk::Transform>(entity), {0.0f, 110.0f, 0.0f});
   }
}


TEST_CASE("A drag of several entities is one step, which restores each one's own value", "[Editor][MultiEdit][Undo]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   // Properties are local, so an entity and one below it are both changed.
   scene.SetParent(lights.a, lights.active);
   const std::string before = editor.GetState();
   Panel panel{editor};
   for (int frame = 1; frame <= 4; ++frame) {
      panel.Edit<pk::Light>([&](pk::Light& light) {
         light.Intensity = 10.0f * static_cast<float>(frame);
      },
                            true);
      CHECK_FALSE(editor.history.CanUndo());
   }
   panel.Release();
   const std::string after = editor.GetState();
   CHECK(scene.Get<pk::Light>(lights.a).Intensity == 40.0f);

   editor.Undo();
   CHECK(editor.GetState() == before);
   CHECK_FALSE(editor.history.CanUndo());
   CHECK(editor.context.selection.GetEntities().size() == 3);
   CHECK(editor.context.selection.GetActive() == lights.active);
   editor.Redo();
   CHECK(editor.GetState() == after);
}


TEST_CASE("Entities can be deselected, selected or destroyed during an edit", "[Editor][MultiEdit][Undo]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   const pk::Entity late = scene.CreateEntity("Late");
   scene.Add<pk::Light>(late, pk::Light{.Intensity = 4.0f});
   Panel panel{editor};
   const auto drag = [&](const float intensity) {
      panel.Edit<pk::Light>([&](pk::Light& light) {
         light.Intensity = intensity;
      },
                            true);
   };
   drag(10.0f);

   SECTION("Deselected or selected") {
      editor.context.selection.Set({lights.b, late, lights.active});
      drag(20.0f);
      panel.Release();
      CHECK(scene.Get<pk::Light>(lights.a).Intensity == 10.0f);
      CHECK(scene.Get<pk::Light>(lights.b).Intensity == 20.0f);
      CHECK(scene.Get<pk::Light>(late).Intensity == 20.0f);
      editor.Undo();
      CHECK(scene.Get<pk::Light>(lights.a).Intensity == 1.0f);
      CHECK(scene.Get<pk::Light>(late).Intensity == 4.0f);
   }

   SECTION("Destroyed") {
      scene.DestroyEntity(lights.a);
      editor.context.selection.RemoveInvalid(scene);
      drag(20.0f);
      panel.Release();
      editor.Undo();
      CHECK(scene.Get<pk::Light>(lights.b).Intensity == 2.0f);
      CHECK(scene.Get<pk::Light>(lights.active).Intensity == 3.0f);
   }

   SECTION("All deselected") {
      editor.context.selection.Clear();
      panel.recorder.End(editor.context, false, false, {});
      editor.Undo();
      CHECK(scene.Get<pk::Light>(lights.a).Intensity == 1.0f);
   }
}


TEST_CASE("Changes made by something else are not taken for edits", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   Panel panel{editor};
   for (int frame = 1; frame <= 3; ++frame) {
      // The active entity falls as it is edited.
      pk::Transform& falling = scene.Get<pk::Transform>(lights.active);
      falling.Translation = rtm::vector_set_y(falling.Translation, -1.0f * static_cast<float>(frame));
      panel.Edit<pk::Transform>([&](pk::Transform& transform) {
         transform.Translation = rtm::vector_set_x(transform.Translation, 10.0f * static_cast<float>(frame));
      },
                                true);
   }
   CHECK(ToArray(scene.Get<pk::Transform>(lights.a).Translation) == std::array{30.0f, 2.0f, 3.0f});
}


TEST_CASE("Narrowing a light's outer cone narrows each one's own inner cone", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   for (const auto& [entity, inner] : {std::pair(lights.a, 0.1f), std::pair(lights.b, 0.6f), std::pair(lights.active, 0.5f)}) {
      scene.Get<pk::Light>(entity).InnerConeAngle = inner;
      scene.Get<pk::Light>(entity).OuterConeAngle = 0.8f;
   }
   Panel panel{editor};
   panel.Edit<pk::Light>([](pk::Light& light) {
      light.OuterConeAngle = 0.3f;
      light.InnerConeAngle = 0.3f;
   });
   CHECK(scene.Get<pk::Light>(lights.a).InnerConeAngle == 0.1f);
   CHECK(scene.Get<pk::Light>(lights.b).InnerConeAngle == 0.3f);
   CHECK(scene.Get<pk::Light>(lights.b).OuterConeAngle == 0.3f);
}


TEST_CASE("Entities are not made to refer to themselves", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::RegisterPhysicsComponents(editor.components);
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   const pk::Id old = editor.GetId(scene.CreateEntity("Old"));
   const pk::AssetId graph = pk::DeriveGuid({}, "Graph");
   for (const pk::Entity entity : {lights.a, lights.b, lights.active}) {
      scene.Add<pk::FixedJoint>(entity).ConnectedBody = old;
      scene.Add<pk::Animator>(entity).Graph = graph;
   }
   const pk::Id chosen = editor.GetId(lights.a);
   Panel panel{editor};
   panel.Edit<pk::FixedJoint>([&](pk::FixedJoint& joint) {
      joint.ConnectedBody = chosen;
   });
   CHECK(scene.Get<pk::FixedJoint>(lights.a).ConnectedBody == old);
   CHECK(scene.Get<pk::FixedJoint>(lights.b).ConnectedBody == chosen);

   panel.Edit<pk::Animator>([&](pk::Animator& animator) {
      animator.Targets["Hand"] = chosen;
   });
   CHECK(scene.Get<pk::Animator>(lights.a).Targets.empty());
   CHECK(scene.Get<pk::Animator>(lights.b).Targets.at("Hand") == chosen);
}


TEST_CASE("Graph inputs are copied one by one, to Animators playing the same graph", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   const pk::AssetId walk = pk::DeriveGuid({}, "Walk");
   const pk::AssetId swim = pk::DeriveGuid({}, "Swim");
   scene.Add<pk::Animator>(lights.a, pk::Animator{.Graph = walk, .Inputs = {{"Lean", 1.0f}, {"Speed", 1.0f}}, .Vector3Inputs = {{"Aim", rtm::vector_set(1.0f, 2.0f, 3.0f)}}});
   scene.Add<pk::Animator>(lights.b, pk::Animator{.Graph = swim, .Inputs = {{"Speed", 1.0f}}});
   scene.Add<pk::Animator>(lights.active, pk::Animator{.Graph = walk, .Inputs = {{"Lean", 5.0f}}});
   Panel panel{editor};

   panel.Edit<pk::Animator>([](pk::Animator& animator) {
      animator.Inputs["Speed"] = 2.0f;
   });
   CHECK(scene.Get<pk::Animator>(lights.a).Inputs == std::map<std::string, float>{{"Lean", 1.0f}, {"Speed", 2.0f}});
   CHECK(scene.Get<pk::Animator>(lights.b).Inputs.at("Speed") == 1.0f);

   // Reset removes the value.
   panel.Edit<pk::Animator>([](pk::Animator& animator) {
      animator.Inputs.erase("Speed");
   });
   CHECK(scene.Get<pk::Animator>(lights.a).Inputs == std::map<std::string, float>{{"Lean", 1.0f}});
   CHECK(scene.Get<pk::Animator>(lights.b).Inputs.contains("Speed"));

   // The active Animator had no value for the vector: it showed the graph's default.
   const pk::AnimationVectorInput aim{.name = "Aim", .type = pk::AnimationVectorType::Vector3, .defaultValue = {7.0f, 8.0f, 9.0f, 0.0f}};
   panel.multiEdit.CopyGraphVector(scene, panel.GetOthers(), walk, aim, aim.defaultValue, {70.0f, 8.0f, 9.0f, 0.0f}, {});
   CHECK(ToArray(scene.Get<pk::Animator>(lights.a).Vector3Inputs.at("Aim")) == std::array{70.0f, 2.0f, 3.0f});
   CHECK(scene.Get<pk::Animator>(lights.b).Vector3Inputs.empty());

   const pk::EntityComparison comparison = pk::CompareEntities(scene, editor.components, lights.active, panel.GetOthers());
   const pk::FieldComparison& inputs = GetField(comparison, editor.components.Find<pk::Animator>(), "inputs");
   CHECK(inputs.differingParts == std::vector<std::string>{"Lean"});
   CHECK(inputs.unsharedReason == pk::UnsharedReason::Graph);
   CHECK(inputs.unsharedCount == 1);

   // The graph itself is an ordinary field.
   panel.Edit<pk::Animator>([&](pk::Animator& animator) {
      animator.Graph = swim;
   });
   CHECK(scene.Get<pk::Animator>(lights.a).Graph == swim);
   CHECK(scene.Get<pk::Animator>(lights.a).Inputs.contains("Lean"));
}


TEST_CASE("A list is edited only on entities whose list is the same", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   const pk::JiggleBonesChain tail{.Start = "Tail1", .End = "Tail5"};
   const pk::JiggleBonesChain ear{.Start = "Ear1", .End = "Ear2"};
   scene.Add<pk::JiggleBones>(lights.a, pk::JiggleBones{.Chains = {tail, ear}, .Weight = 0.5f});
   scene.Add<pk::JiggleBones>(lights.b, pk::JiggleBones{.Chains = {ear}});
   scene.Add<pk::JiggleBones>(lights.active, pk::JiggleBones{.Chains = {tail, ear}});
   Panel panel{editor};

   const pk::EntityComparison comparison = pk::CompareEntities(scene, editor.components, lights.active, panel.GetOthers());
   const pk::FieldComparison& chains = GetField(comparison, editor.components.Find<pk::JiggleBones>(), "chains");
   CHECK(chains.isDiffering);
   CHECK(chains.unsharedReason == pk::UnsharedReason::List);
   CHECK(chains.unsharedCount == 1);

   panel.Edit<pk::JiggleBones>([](pk::JiggleBones& jiggle) {
      jiggle.Chains[1].Frequency = 9.0f;
   });
   CHECK(scene.Get<pk::JiggleBones>(lights.a).Chains[1].Frequency == 9.0f);
   CHECK(scene.Get<pk::JiggleBones>(lights.a).Weight == 0.5f);
   CHECK(scene.Get<pk::JiggleBones>(lights.b).Chains[0].Frequency == ear.Frequency);

   panel.Edit<pk::JiggleBones>([](pk::JiggleBones& jiggle) {
      jiggle.Chains.erase(jiggle.Chains.begin());
   });
   REQUIRE(scene.Get<pk::JiggleBones>(lights.a).Chains.size() == 1);
   CHECK(scene.Get<pk::JiggleBones>(lights.a).Chains[0].Start == "Ear1");
   CHECK(scene.Get<pk::JiggleBones>(lights.b).Chains.size() == 1);
}


TEST_CASE("A joint is copied only between entities on the same skeleton", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::AssetId human = pk::DeriveGuid({}, "Human");
   const pk::AssetId horse = pk::DeriveGuid({}, "Horse");
   const auto makeProp = [&](const pk::AssetId skeleton) {
      const pk::Entity character = scene.CreateEntity("Character");
      scene.Add<pk::SkeletonPose>(character).Skeleton = skeleton;
      const pk::Entity prop = scene.CreateEntity("Prop", character);
      scene.Add<pk::Socket>(prop).Joint = "Root";
      return prop;
   };
   const pk::Entity same = makeProp(human);
   const pk::Entity other = makeProp(horse);
   const pk::Entity active = makeProp(human);
   editor.context.selection.Set({same, other, active});
   Panel panel{editor};
   panel.Edit<pk::Socket>([](pk::Socket& socket) {
      socket.Joint = "Hand";
   });
   CHECK(scene.Get<pk::Socket>(same).Joint == "Hand");
   CHECK(scene.Get<pk::Socket>(other).Joint == "Root");

   const pk::EntityComparison comparison = pk::CompareEntities(scene, editor.components, active, panel.GetOthers());
   const pk::FieldComparison& joint = GetField(comparison, editor.components.Find<pk::Socket>(), "joint");
   CHECK(joint.isDiffering);
   CHECK(joint.unsharedReason == pk::UnsharedReason::Skeleton);
   CHECK(joint.unsharedCount == 1);
}


TEST_CASE("Script fields are copied to scripts of the same class", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::RegisterScriptComponents(editor.components);
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   const pk::ScriptFieldDescription offset{.name = "Offset", .type = pk::ScriptFieldType::Vector3, .defaultValue = {.type = pk::ScriptFieldType::Vector3, .value = std::array{1.0f, 1.0f, 1.0f, 0.0f}}};
   const pk::ScriptFieldDescription target{.name = "Target", .type = pk::ScriptFieldType::Entity, .defaultValue = pk::MakeDefaultScriptFieldValue(pk::ScriptFieldType::Entity)};
   const pk::ScriptFieldValue own{.type = pk::ScriptFieldType::Vector3, .value = std::array{4.0f, 5.0f, 6.0f, 0.0f}};
   scene.Add<pk::Script>(lights.a, pk::Script{.ClassName = "Coin", .Fields = pk::SetScriptField("", "Offset", own)});
   scene.Add<pk::Script>(lights.b, pk::Script{.ClassName = "Door", .Fields = pk::SetScriptField("", "Offset", own)});
   scene.Add<pk::Script>(lights.active, pk::Script{.ClassName = "Coin"});
   Panel panel{editor};
   const std::vector<pk::Entity> others = panel.GetOthers();

   const pk::EntityComparison comparison = pk::CompareEntities(scene, editor.components, lights.active, others);
   const pk::ComponentDescription* script = editor.components.Find<pk::Script>();
   CHECK(GetField(comparison, script, "className").isDiffering);
   CHECK(GetField(comparison, script, "fields").IsPartDiffering("Offset"));
   CHECK(GetField(comparison, script, "fields").unsharedReason == pk::UnsharedReason::ScriptClass);

   // One axis, from the class's default.
   pk::ScriptFieldValue after = offset.defaultValue;
   std::get<std::array<float, 4>>(after.value)[2] = 9.0f;
   panel.multiEdit.CopyScriptField(editor.context, others, "Coin", offset, offset.defaultValue, after, {});
   CHECK(FindSavedField(scene.Get<pk::Script>(lights.a), "Offset")->value == pk::ScriptValue(std::array{4.0f, 5.0f, 9.0f, 0.0f}));
   CHECK(FindSavedField(scene.Get<pk::Script>(lights.b), "Offset") == own);

   pk::RemoveScriptFieldValue(editor.context, others, "Coin", "Offset", &offset);
   CHECK(scene.Get<pk::Script>(lights.a).Fields.empty());
   CHECK_FALSE(scene.Get<pk::Script>(lights.b).Fields.empty());

   // An entity is not made to refer to itself.
   panel.multiEdit.CopyScriptField(editor.context, others, "Coin", target, target.defaultValue, {.type = pk::ScriptFieldType::Entity, .value = editor.GetId(lights.a)}, {});
   CHECK(scene.Get<pk::Script>(lights.a).Fields.empty());

   // The class itself is an ordinary field, and takes no values with it.
   panel.Edit<pk::Script>([](pk::Script& edited) {
      edited.ClassName = "Key";
   });
   CHECK(scene.Get<pk::Script>(lights.b).ClassName == "Key");
   CHECK(FindSavedField(scene.Get<pk::Script>(lights.b), "Offset") == own);
}


TEST_CASE("A material is given to a slot of each mesh that has it", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   const pk::AssetId one = pk::DeriveGuid({}, "One");
   const pk::AssetId two = pk::DeriveGuid({}, "Two");
   editor.assets.Add(one, pk::MeshAsset{.submeshes = std::vector<pk::MeshSubmesh>(1)});
   editor.assets.Add(two, pk::MeshAsset{.submeshes = std::vector<pk::MeshSubmesh>(2)});
   scene.Add<pk::MeshInstance>(lights.a).Mesh = one;
   scene.Add<pk::MeshInstance>(lights.b).Mesh = two;
   scene.Add<pk::MeshInstance>(lights.active).Mesh = two;
   Panel panel{editor};
   const std::vector<pk::Entity> others = panel.GetOthers();

   pk::SetMaterialOverrides(editor.context, others, 1, s_Brick);
   CHECK(scene.Get<pk::MeshInstance>(lights.a).Materials.empty());
   CHECK(pk::FindMaterialOverride(scene.Get<pk::MeshInstance>(lights.b), 1) == s_Brick);

   const pk::EntityComparison comparison = pk::CompareEntities(scene, editor.components, lights.active, others);
   const pk::FieldComparison& materials = GetField(comparison, editor.components.Find<pk::MeshInstance>(), "materials");
   CHECK(materials.differingParts == std::vector<std::string>{"1"});
   CHECK(materials.unsharedCount == 0);

   pk::SetMaterialOverrides(editor.context, others, 1, {});
   CHECK(scene.Get<pk::MeshInstance>(lights.b).Materials.empty());
}


TEST_CASE("Comparing entities finds what they share and where they differ", "[Editor][MultiEdit]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   scene.Get<pk::Light>(lights.a).Intensity = 3.0f;
   scene.Get<pk::Light>(lights.b).Intensity = 3.0f;
   scene.Add<pk::Animator>(lights.a);
   Panel panel{editor};

   const pk::EntityComparison comparison = pk::CompareEntities(scene, editor.components, lights.active, panel.GetOthers());
   const pk::ComponentDescription* light = editor.components.Find<pk::Light>();
   CHECK(comparison.shared.size() == 2);
   CHECK_FALSE(GetField(comparison, light, "intensity").isDiffering);
   CHECK(GetField(comparison, light, "range").isDiffering);
   CHECK(GetField(comparison, editor.components.Find<pk::Transform>(), "translation").isDiffering);
   CHECK_FALSE(GetField(comparison, editor.components.Find<pk::Transform>(), "scale").isDiffering);
   CHECK(comparison.unshared == std::vector{editor.components.Find<pk::Animator>()});
}


TEST_CASE("A component is added where it is missing, and removed from all, in one step each", "[Editor][MultiEdit][Undo]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const Lights lights(editor);
   const pk::ComponentDescription& light = *editor.components.Find<pk::Light>();
   scene.Remove<pk::Light>(lights.a);
   scene.Remove<pk::Light>(lights.active);
   const std::vector<pk::Entity> all = {lights.a, lights.b, lights.active};
   const std::string before = editor.GetState();
   Panel panel{editor};

   panel.recorder.Begin(scene, editor.components, lights.active);
   panel.recorder.Include(scene, editor.components, panel.GetOthers());
   CHECK(pk::AddMissingComponent(scene, light, all) == std::vector{lights.a, lights.active});
   panel.recorder.End(editor.context, true, false, "Add Light");
   CHECK(scene.Get<pk::Light>(lights.a).Intensity == pk::Light{}.Intensity);
   CHECK(scene.Get<pk::Light>(lights.b).Intensity == 2.0f);
   const std::string added = editor.GetState();

   panel.recorder.Begin(scene, editor.components, lights.active);
   panel.recorder.Include(scene, editor.components, panel.GetOthers());
   pk::RemoveComponent(scene, light, all);
   panel.recorder.End(editor.context, true, false, "Remove Light");
   CHECK_FALSE(scene.Has<pk::Light>(lights.b));

   editor.Undo();
   CHECK(editor.GetState() == added);
   editor.Undo();
   CHECK(editor.GetState() == before);
   CHECK_FALSE(editor.history.CanUndo());
}


TEST_CASE("Editing several prefab instances overrides the field on each, and reverting puts each back", "[Editor][MultiEdit][Prefab]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   pk::Scene prefab(7);
   prefab.Add<pk::Light>(prefab.CreateEntity("Bulb", prefab.CreateEntity("Lamp")), pk::Light{.Intensity = 100.0f});
   editor.prefabs.Set(s_LampPrefab, std::move(prefab));
   std::vector<pk::Entity> roots;
   std::vector<pk::Entity> bulbs;
   for (int i = 0; i < 3; ++i) {
      roots.push_back(pk::InstantiatePrefabAsset(editor.context, s_LampPrefab, {}));
      bulbs.push_back(editor.GetChildren(roots.back()).at(0));
   }
   scene.Get<pk::Light>(bulbs[0]).Range = 3.0f;
   editor.history.Clear();
   editor.context.selection.Set(std::vector(bulbs));
   const std::string before = editor.GetState();
   const auto getOverrides = [&](const pk::Entity root) {
      std::vector<std::string> fields;
      for (const pk::PrefabOverride& entry : pk::FindPrefabOverrides(scene, editor.components, root, *editor.prefabs.Find(s_LampPrefab)).Overrides) {
         fields.push_back(entry.Component + "." + entry.Field);
      }
      std::ranges::sort(fields);
      return fields;
   };

   Panel panel{editor};
   panel.Edit<pk::Light>([](pk::Light& light) {
      light.Intensity = 5.0f;
   });
   CHECK(getOverrides(roots[0]) == std::vector<std::string>{"Light.intensity", "Light.range"});
   CHECK(getOverrides(roots[1]) == std::vector<std::string>{"Light.intensity"});
   CHECK(getOverrides(roots[2]) == std::vector<std::string>{"Light.intensity"});
   const std::string edited = editor.GetState();

   pk::RevertPrefabChange(editor.context, bulbs, "Light", "intensity");
   CHECK(getOverrides(roots[0]) == std::vector<std::string>{"Light.range"});
   CHECK(getOverrides(roots[1]).empty());
   CHECK(scene.Get<pk::Light>(bulbs[2]).Intensity == 100.0f);
   CHECK(editor.history.GetUndoDescription() == "Revert 3 Entities Light.intensity");

   editor.Undo();
   CHECK(editor.GetState() == edited);
   CHECK(editor.context.selection.GetEntities().size() == 3);
   CHECK(editor.context.selection.GetActive() == bulbs[2]);
   editor.Undo();
   CHECK(editor.GetState() == before);
}
