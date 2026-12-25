#include "Editor/EditorTestUtils.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Prefab.h"
#include "PikzelEd/EntityCommands.h"
#include "PikzelEd/EntityEdits.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_LampPrefab = pk::DeriveGuid({}, "Prefabs/Lamp");


void
CheckVector(const rtm::vector4f& actual, const rtm::vector4f& expected) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(rtm::vector_get_x(expected), 1e-4));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(rtm::vector_get_y(expected), 1e-4));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(rtm::vector_get_z(expected), 1e-4));
}


void
CheckTransform(const pk::Transform& actual, const pk::Transform& expected) {
   CheckVector(actual.Translation, expected.Translation);
   CheckVector(actual.Scale, expected.Scale);
   // q and -q are the same rotation.
   CHECK_THAT(std::abs(rtm::quat_dot(actual.Rotation, expected.Rotation)), WithinAbs(1.0, 1e-4));
}


bool
AreIdentical(const pk::Transform& a, const pk::Transform& b) {
   return rtm::vector_all_equal3(a.Translation, b.Translation) && rtm::vector_all_equal(rtm::quat_to_vector(a.Rotation), rtm::quat_to_vector(b.Rotation)) && rtm::vector_all_equal3(a.Scale, b.Scale);
}


std::string
Run(pk::EditorContext& context, const pk::EntityCommand command) {
   return pk::RunEntityCommand(context, command);
}


// A second document of the same editor, as the prefab editor's is, or the next scene opened: it
// shares the clipboard and the component types, and nothing else that matters here.
struct OtherDocument {
   pk::Scene scene{2};
   pk::UndoHistory history;
   pk::PrefabLibrary prefabs;
   pk::EditorContext context;

   explicit OtherDocument(EditorFixture& editor)
   : prefabs(editor.assets, editor.components)
   , context{.scene = scene, .components = editor.components, .history = history, .assetDatabase = editor.database, .assetManager = editor.assets, .prefabs = prefabs, .clipboard = editor.clipboard, .collisionLayers = editor.collisionLayers, .scriptClasses = editor.scriptClasses, .scriptClassDescriptions = editor.scriptClassDescriptions} {}
};


// A version of a prefab of a lamp with a bulb. Each version has the same Ids, as a prefab's file does.
pk::Scene
MakeLampPrefab(const float intensity, const float range) {
   pk::Scene prefab(7);
   const pk::Entity root = prefab.CreateEntity("Lamp");
   const pk::Entity bulb = prefab.CreateEntity("Bulb", root);
   prefab.Add<pk::Light>(bulb, pk::Light{.Intensity = intensity, .Range = range});
   return prefab;
}

}


TEST_CASE("Copying changes nothing, and pasting is one step", "[Editor][Clipboard]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity room = scene.CreateEntity("Room");
   const pk::Entity lamp = scene.CreateEntity("Lamp", room);
   scene.CreateEntity("Bulb", lamp);
   scene.Get<pk::Transform>(room).Translation = rtm::vector_set(0.1f, 0.2f, 0.3f);
   scene.Get<pk::Transform>(lamp).Translation = rtm::vector_set(0.7f, 0.0f, 0.1f);
   const std::string before = editor.GetState();

   CHECK_FALSE(pk::HasEntityCommandTarget(editor.context, pk::EntityCommand::Paste));
   CHECK(Run(editor.context, pk::EntityCommand::Paste).empty());
   editor.context.selection.Set(lamp);
   CHECK(Run(editor.context, pk::EntityCommand::Copy).empty());
   CHECK(editor.GetState() == before);
   CHECK_FALSE(editor.history.CanUndo());
   CHECK(editor.context.selection.GetActive() == lamp);

   CHECK(Run(editor.context, pk::EntityCommand::Paste).empty());
   REQUIRE(editor.GetChildren(room).size() == 2);
   const pk::Entity copy = editor.GetChildren(room).at(1);
   const pk::Id copyId = editor.GetId(copy);
   CHECK(editor.context.selection.GetActive() == copy);
   CHECK(editor.GetChildren(copy).size() == 1);
   // Exactly where it was, with no rounding.
   CHECK(AreIdentical(scene.Get<pk::Transform>(copy), scene.Get<pk::Transform>(lamp)));
   CHECK(editor.history.GetUndoDescription() == "Paste Lamp");
   const std::string after = editor.GetState();

   editor.Undo();
   CHECK(editor.GetState() == before);
   CHECK_FALSE(editor.history.CanUndo());
   editor.Redo();
   CHECK(editor.GetState() == after);
   CHECK(editor.GetId(editor.context.selection.GetActive()) == copyId);

   // The clipboard can be pasted again, making another.
   Run(editor.context, pk::EntityCommand::Paste);
   CHECK(editor.GetChildren(room).size() == 3);
}


TEST_CASE("What was copied can be pasted once the originals have changed or gone", "[Editor][Clipboard]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity lamp = scene.CreateEntity("Lamp");
   scene.CreateEntity("Bulb", lamp);
   scene.Get<pk::Transform>(lamp).Translation = rtm::vector_set(1.0f, 2.0f, 3.0f);
   const pk::Transform original = scene.Get<pk::Transform>(lamp);
   editor.context.selection.Set(lamp);
   Run(editor.context, pk::EntityCommand::Copy);

   scene.Get<pk::Transform>(lamp).Translation = rtm::vector_zero();
   scene.Get<pk::Name>(lamp).Value = "Broken Lamp";
   SECTION("Changed") {}
   SECTION("Deleted") {
      Run(editor.context, pk::EntityCommand::Delete);
      REQUIRE(scene.GetEntityCount() == 0);
   }
   const std::vector<pk::Entity> pasted = pk::PasteEntities(editor.context);
   REQUIRE(pasted.size() == 1);
   CHECK(scene.Get<pk::Name>(pasted[0]).Value == "Lamp");
   CHECK(editor.GetChildren(pasted[0]).size() == 1);
   CheckTransform(scene.Get<pk::Transform>(pasted[0]), original);
}


TEST_CASE("Several entities are copied, topmost only, and pasted together", "[Editor][Clipboard][MultiSelect]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity shelf = scene.CreateEntity("Shelf");
   scene.Get<pk::Transform>(shelf) = {.Translation = rtm::vector_set(3.0f, 0.0f, 1.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f), .Scale = rtm::vector_set(2.0f, 1.0f, 2.0f)};
   const pk::Entity book = scene.CreateEntity("Book", shelf);
   scene.Get<pk::Transform>(book).Translation = rtm::vector_set(0.5f, 1.0f, 0.0f);
   const pk::Entity page = scene.CreateEntity("Page", book);
   const pk::Entity robot = scene.CreateEntity("Robot");
   const pk::Entity table = scene.CreateEntity("Table");
   scene.Get<pk::Transform>(table) = {.Translation = rtm::vector_set(-1.0f, 2.0f, 0.0f), .Scale = rtm::vector_set(0.5f)};
   const pk::Entity cup = scene.CreateEntity("Cup", table);
   scene.Add<pk::Animator>(robot).Targets["page"] = editor.GetId(page);
   scene.Get<pk::Animator>(robot).Targets["cup"] = editor.GetId(cup);
   const pk::Transform bookWorld = scene.ComputeWorldTransform(book);

   editor.context.selection.Set({page, book, robot});
   Run(editor.context, pk::EntityCommand::Copy);
   // Pasted beside the cup: both keep their places in the world under the table.
   editor.context.selection.Set(cup);
   CHECK(Run(editor.context, pk::EntityCommand::Paste).empty());
   const std::vector<pk::Entity> children = editor.GetChildren(table);
   REQUIRE(children.size() == 3);
   const auto find = [&](const std::string& name) {
      return *std::ranges::find_if(children, [&](const pk::Entity entity) {
         return scene.Get<pk::Name>(entity).Value == name;
      });
   };
   const pk::Entity bookCopy = find("Book");
   const pk::Entity robotCopy = find("Robot");
   CheckTransform(scene.ComputeWorldTransform(bookCopy), bookWorld);
   CheckTransform(scene.ComputeWorldTransform(robotCopy), scene.ComputeWorldTransform(robot));

   // References within what was copied are to the copies, and others to what they were.
   CHECK(scene.Get<pk::Animator>(robotCopy).Targets.at("page") == editor.GetId(editor.GetChildren(bookCopy).at(0)));
   CHECK(scene.Get<pk::Animator>(robotCopy).Targets.at("cup") == editor.GetId(cup));
   CHECK(editor.context.selection.GetEntities().size() == 2);
   CHECK(editor.context.selection.GetActive() == robotCopy);
   CHECK(editor.history.GetUndoDescription() == "Paste 2 Entities");
   editor.Undo();
   CHECK(scene.GetEntityCount() == 6);
   CHECK_FALSE(editor.history.CanUndo());
}


TEST_CASE("Cutting is one step, and what was cut can be pasted", "[Editor][Clipboard]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity lamp = scene.CreateEntity("Lamp");
   scene.CreateEntity("Bulb", lamp);
   const pk::Entity chair = scene.CreateEntity("Chair");
   editor.context.selection.Set({chair, lamp});
   const std::string before = editor.GetState();

   CHECK(Run(editor.context, pk::EntityCommand::Cut).empty());
   CHECK(scene.GetEntityCount() == 0);
   CHECK(editor.context.selection.IsEmpty());
   CHECK(editor.history.GetUndoDescription() == "Cut 2 Entities");
   Run(editor.context, pk::EntityCommand::Paste);
   CHECK(scene.GetEntityCount() == 3);
   CHECK(scene.Get<pk::Name>(editor.context.selection.GetActive()).Value == "Lamp");
   editor.Undo();
   CHECK(scene.GetEntityCount() == 0);
   editor.Undo();
   CHECK_FALSE(editor.history.CanUndo());
   CHECK(scene.GetEntityCount() == 3);
   CHECK(editor.context.selection.GetEntities().size() == 2);
   CHECK(before.size() == editor.GetState().size());
}


TEST_CASE("Pasting into another scene keeps outside references, and says they are missing", "[Editor][Clipboard]") {
   EditorFixture editor;
   OtherDocument other(editor);
   const pk::Entity room = editor.scene.CreateEntity("Room");
   editor.scene.Get<pk::Transform>(room).Translation = rtm::vector_set(0.0f, 5.0f, 0.0f);
   const pk::Entity robot = editor.scene.CreateEntity("Robot", room);
   const pk::Entity hand = editor.scene.CreateEntity("Hand", robot);
   const pk::Entity ball = editor.scene.CreateEntity("Ball");
   const pk::Id ballId = editor.GetId(ball);
   editor.scene.Add<pk::Animator>(robot).Targets["hand"] = editor.GetId(hand);

   const auto copyAndPaste = [&] {
      editor.context.selection.Set(robot);
      Run(editor.context, pk::EntityCommand::Copy);
      return Run(other.context, pk::EntityCommand::Paste);
   };
   SECTION("None outside") {
      CHECK(copyAndPaste().empty());
      const pk::Entity copy = other.context.selection.GetActive();
      REQUIRE_FALSE(copy.IsNull());
      CHECK(other.scene.GetParent(copy).IsNull());
      CheckVector(other.scene.Get<pk::Transform>(copy).Translation, rtm::vector_set(0.0f, 5.0f, 0.0f));
      const pk::Entity handCopy = other.scene.FindEntity(other.scene.Get<pk::Animator>(copy).Targets.at("hand"));
      REQUIRE_FALSE(handCopy.IsNull());
      CHECK(other.scene.GetParent(handCopy) == copy);
      CHECK(other.history.GetUndoDescription() == "Paste Robot");
      CHECK_FALSE(editor.history.CanUndo());
   }
   SECTION("One outside") {
      editor.scene.Get<pk::Animator>(robot).Targets["ball"] = ballId;
      CHECK_FALSE(copyAndPaste().empty());
      CHECK(other.scene.Get<pk::Animator>(other.context.selection.GetActive()).Targets.at("ball") == ballId);
      // Only what was pasted is reported: another paste of something else is quiet.
      editor.context.selection.Set(ball);
      Run(editor.context, pk::EntityCommand::Copy);
      CHECK(Run(other.context, pk::EntityCommand::Paste).empty());
      // Back where it came from, it is good again.
      editor.context.selection.Set(robot);
      Run(editor.context, pk::EntityCommand::Copy);
      CHECK(Run(editor.context, pk::EntityCommand::Paste).empty());
   }
}


TEST_CASE("An entity on a joint is pasted with its place on the joint", "[Editor][Clipboard]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity knight = scene.CreateEntity("Knight");
   const pk::Entity sword = scene.CreateEntity("Sword", knight);
   scene.Add<pk::Socket>(sword).Joint = "Hand";
   scene.Get<pk::Transform>(sword).Translation = rtm::vector_set(0.1f, 0.0f, 0.0f);
   const pk::Entity squire = scene.CreateEntity("Squire");
   scene.Get<pk::Transform>(squire).Translation = rtm::vector_set(4.0f, 0.0f, 0.0f);
   const pk::Entity hat = scene.CreateEntity("Hat", squire);
   editor.context.selection.Set(sword);
   Run(editor.context, pk::EntityCommand::Copy);
   editor.context.selection.Set(hat);
   Run(editor.context, pk::EntityCommand::Paste);
   const pk::Entity copy = editor.context.selection.GetActive();
   CHECK(scene.GetParent(copy) == squire);
   CHECK(AreIdentical(scene.Get<pk::Transform>(copy), scene.Get<pk::Transform>(sword)));
}


TEST_CASE("Pasting into a prefab keeps its one root", "[Editor][Clipboard][Prefab]") {
   EditorFixture editor;
   OtherDocument prefab(editor);
   prefab.context.isPrefab = true;
   const pk::Entity chair = editor.scene.CreateEntity("Chair");
   editor.context.selection.Set(chair);
   Run(editor.context, pk::EntityCommand::Copy);

   // There is nothing to paste under.
   CHECK_FALSE(Run(prefab.context, pk::EntityCommand::Paste).empty());
   CHECK(prefab.scene.GetEntityCount() == 0);

   const pk::Entity root = prefab.scene.CreateEntity("Root");
   const pk::Entity shelf = prefab.scene.CreateEntity("Shelf", root);
   const pk::Entity book = prefab.scene.CreateEntity("Book", shelf);
   pk::Entity expectedParent = root;
   SECTION("Nothing selected") {}
   SECTION("The root selected") {
      prefab.context.selection.Set(root);
   }
   SECTION("Something else selected") {
      prefab.context.selection.Set(book);
      expectedParent = shelf;
   }
   CHECK(Run(prefab.context, pk::EntityCommand::Paste).empty());
   CHECK(prefab.scene.GetParent(prefab.context.selection.GetActive()) == expectedParent);

   // The root can be copied, going under itself, but not cut.
   prefab.context.selection.Set(root);
   CHECK_FALSE(Run(prefab.context, pk::EntityCommand::Cut).empty());
   CHECK(prefab.scene.IsValid(root));
   CHECK(Run(prefab.context, pk::EntityCommand::Copy).empty());
   CHECK(Run(prefab.context, pk::EntityCommand::Paste).empty());
   CHECK(prefab.scene.GetParent(prefab.context.selection.GetActive()) == root);
   CHECK(prefab.scene.GetEntityCount() == 8);
}


TEST_CASE("Prefab instances can be pasted into a scene but not into a prefab", "[Editor][Clipboard][Prefab]") {
   EditorFixture editor;
   editor.prefabs.Set(s_LampPrefab, MakeLampPrefab(100.0f, 10.0f));
   const pk::Entity room = editor.scene.CreateEntity("Room");
   const pk::Entity lamp = pk::InstantiatePrefabAsset(editor.context, s_LampPrefab, room);
   REQUIRE_FALSE(lamp.IsNull());
   const pk::Entity bulb = editor.GetChildren(lamp).at(0);
   OtherDocument prefab(editor);
   prefab.context.isPrefab = true;
   const pk::Entity root = prefab.scene.CreateEntity("Root");

   // The instance is found wherever it is in what was copied.
   editor.context.selection.Set(room);
   Run(editor.context, pk::EntityCommand::Copy);
   CHECK_FALSE(pk::GetEntityCommandRefusal(prefab.context, pk::EntityCommand::Paste).empty());
   CHECK_FALSE(Run(prefab.context, pk::EntityCommand::Paste).empty());
   CHECK(prefab.scene.GetEntityCount() == 1);
   CHECK(pk::GetEntityCommandRefusal(editor.context, pk::EntityCommand::Paste).empty());

   // An entity of the instance, without the instance, is an entity like any other.
   editor.context.selection.Set(bulb);
   Run(editor.context, pk::EntityCommand::Copy);
   CHECK(Run(prefab.context, pk::EntityCommand::Paste).empty());
   const pk::Entity copy = prefab.context.selection.GetActive();
   CHECK(prefab.scene.GetParent(copy) == root);
   CHECK(prefab.scene.Has<pk::Light>(copy));
   CHECK_FALSE(prefab.scene.Has<pk::PrefabSource>(copy));
}


TEST_CASE("A pasted instance follows its prefab as it is now, keeping its own changes", "[Editor][Clipboard][Prefab]") {
   EditorFixture editor;
   editor.prefabs.Set(s_LampPrefab, MakeLampPrefab(100.0f, 10.0f));
   const pk::Entity lamp = pk::InstantiatePrefabAsset(editor.context, s_LampPrefab, {});
   REQUIRE_FALSE(lamp.IsNull());
   // Changed, but not yet recorded as an override, which only saving or updating does.
   editor.scene.Get<pk::Light>(editor.GetChildren(lamp).at(0)).Range = 25.0f;
   editor.context.selection.Set(lamp);
   Run(editor.context, pk::EntityCommand::Copy);

   // The other scene's prefab is a newer version.
   OtherDocument other(editor);
   other.prefabs.Set(s_LampPrefab, MakeLampPrefab(300.0f, 15.0f));
   const std::vector<pk::Entity> pasted = pk::PasteEntities(other.context);
   REQUIRE(pasted.size() == 1);
   REQUIRE(other.scene.Has<pk::PrefabInstance>(pasted[0]));
   pk::Entity bulb;
   other.scene.ForEachChild(pasted[0], [&bulb](const pk::Entity child) {
      bulb = child;
   });
   CHECK(other.scene.GetEntityCount() == 2);
   CHECK(other.scene.Get<pk::Light>(bulb).Intensity == 300.0f);
   CHECK(other.scene.Get<pk::Light>(bulb).Range == 25.0f);
   CHECK(other.scene.Get<pk::PrefabInstance>(pasted[0]).Overrides.size() == 1);
   // The step holds the instance as updated.
   other.history.Undo(other.scene, editor.components);
   CHECK(other.scene.GetEntityCount() == 0);
   const std::vector<pk::Entity> redone = other.history.Redo(other.scene, editor.components);
   REQUIRE(redone.size() == 1);
   CHECK(other.scene.GetEntityCount() == 2);
}
