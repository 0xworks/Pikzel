#include "Editor/EditorTestUtils.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Prefab.h"
#include "PikzelEd/EntityEdits.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_LampPrefab = pk::DeriveGuid({}, "Prefabs/Lamp");
const pk::AssetId s_Missing = pk::DeriveGuid({}, "Missing");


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
   const float dot = rtm::quat_dot(actual.Rotation, expected.Rotation);
   CHECK_THAT(std::abs(dot), WithinAbs(1.0, 1e-4));
}


// Undoes the last step and redoes it, checking that each gives exactly the state it should, then
// what is selected after each. Leaves the step applied.
void
CheckUndoRedo(EditorFixture& editor, const std::string& before, const pk::Id selectedAfterUndo, const pk::Id selectedAfterRedo) {
   const auto getSelectedId = [&editor] {
      return editor.context.selection.IsNull() ? pk::Id{} : editor.GetId(editor.context.selection);
   };
   const std::string after = editor.GetState();
   REQUIRE(editor.history.CanUndo());
   editor.Undo();
   CHECK(editor.GetState() == before);
   CHECK(getSelectedId() == selectedAfterUndo);
   REQUIRE(editor.history.CanRedo());
   editor.Redo();
   CHECK(editor.GetState() == after);
   CHECK(getSelectedId() == selectedAfterRedo);
}


// A prefab of a lamp with a bulb, given to the editor's library, and an instance of it.
struct LampInstance {
   pk::Entity root;
   pk::Entity bulb;

   explicit LampInstance(EditorFixture& editor) {
      pk::Scene prefab(7);
      const pk::Entity prefabRoot = prefab.CreateEntity("Lamp");
      const pk::Entity prefabBulb = prefab.CreateEntity("Bulb", prefabRoot);
      prefab.Add<pk::Light>(prefabBulb, pk::Light{.Intensity = 100.0f});
      editor.prefabs.Set(s_LampPrefab, std::move(prefab));
      root = pk::InstantiatePrefabAsset(editor.context, s_LampPrefab, {});
      REQUIRE_FALSE(root.IsNull());
      bulb = editor.GetChildren(root).at(0);
   }
};

}


TEST_CASE("Creating an entity selects it and is one step", "[Editor][EntityEdits]") {
   EditorFixture editor;
   const pk::Entity parent = editor.scene.CreateEntity("Parent");
   editor.scene.CreateEntity("First", parent);
   const std::string before = editor.GetState();

   SECTION("Under a parent, as its last child") {
      const pk::Entity entity = pk::CreateEntity(editor.context, parent);
      CHECK(editor.scene.Get<pk::Name>(entity).Value == "Entity");
      CHECK(editor.GetChildren(parent).back() == entity);
      CHECK(editor.context.selection == entity);
      CHECK(editor.history.GetUndoDescription() == "Create Entity");
      CheckUndoRedo(editor, before, {}, editor.GetId(entity));
   }

   SECTION("As a root") {
      const pk::Entity entity = pk::CreateEntity(editor.context, {});
      CHECK(editor.scene.GetParent(entity).IsNull());
      CheckUndoRedo(editor, before, {}, editor.GetId(entity));
   }
}


TEST_CASE("Creating a primitive selects it and is one step", "[Editor][EntityEdits]") {
   EditorFixture editor;
   const pk::Entity parent = editor.scene.CreateEntity("Parent");
   const std::string before = editor.GetState();
   const pk::Entity sphere = pk::CreatePrimitive(editor.context, pk::PrimitiveShape::Sphere, parent);
   CHECK(editor.scene.GetParent(sphere) == parent);
   CHECK(editor.scene.Has<pk::MeshInstance>(sphere));
   CHECK(editor.context.selection == sphere);
   CheckUndoRedo(editor, before, {}, editor.GetId(sphere));
}


TEST_CASE("Adding a model is one step holding all its entities", "[Editor][EntityEdits]") {
   EditorFixture editor;
   const pk::Entity parent = editor.scene.CreateEntity("Parent");
   const std::string before = editor.GetState();
   const pk::AssetId id = pk::DeriveGuid({}, "Robot");
   const rtm::vqvf identity = rtm::vqv_identity();
   pk::ModelAsset model{.name = "Robot", .rootNodes = {0}};
   model.nodes.push_back({.name = "Body", .localTransform = identity, .children = {1}});
   model.nodes.push_back({.name = "Arm", .localTransform = identity, .parent = 0});
   editor.assets.Add(id, std::move(model));

   const pk::Entity root = pk::InstantiateModelAsset(editor.context, id, parent);
   REQUIRE_FALSE(root.IsNull());
   CHECK(editor.scene.GetParent(root) == parent);
   CHECK(editor.scene.GetEntityCount() == 4);
   CHECK(editor.context.selection == root);

   // Redoing needs neither the model nor its file.
   editor.assets.Invalidate(id);
   CheckUndoRedo(editor, before, {}, editor.GetId(root));
}


TEST_CASE("A model or prefab that cannot be loaded changes nothing", "[Editor][EntityEdits]") {
   EditorFixture editor;
   const pk::Entity selected = editor.scene.CreateEntity("Selected");
   editor.context.selection = selected;
   const std::string before = editor.GetState();

   CHECK(pk::InstantiateModelAsset(editor.context, s_Missing, {}).IsNull());
   CHECK(pk::InstantiatePrefabAsset(editor.context, s_Missing, {}).IsNull());
   CHECK(editor.GetState() == before);
   CHECK(editor.context.selection == selected);
   CHECK_FALSE(editor.history.CanUndo());
}


TEST_CASE("Duplicating copies the subtree, with references inside it pointing at the copies", "[Editor][EntityEdits]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity room = scene.CreateEntity("Room");
   const pk::Entity player = scene.CreateEntity("Player", room);
   const pk::Entity robot = scene.CreateEntity("Robot", room);
   const pk::Entity hand = scene.CreateEntity("Hand", robot);
   auto& targets = scene.Add<pk::Animator>(robot).Targets;
   targets["inside"] = editor.GetId(hand);
   targets["outside"] = editor.GetId(player);
   targets["self"] = editor.GetId(robot);
   scene.Add<pk::Animator>(player).Targets["robot"] = editor.GetId(robot);
   const std::string before = editor.GetState();

   const pk::Entity copy = pk::DuplicateEntity(editor.context, robot);
   CHECK(editor.GetChildren(room) == std::vector{player, robot, copy});
   CHECK(editor.context.selection == copy);
   REQUIRE(editor.GetChildren(copy).size() == 1);
   const pk::Entity handCopy = editor.GetChildren(copy).front();
   CHECK(scene.Get<pk::Name>(handCopy).Value == "Hand");
   CHECK(handCopy != hand);

   const auto& copyTargets = scene.Get<pk::Animator>(copy).Targets;
   CHECK(copyTargets.at("inside") == editor.GetId(handCopy));
   CHECK(copyTargets.at("outside") == editor.GetId(player));
   CHECK(copyTargets.at("self") == editor.GetId(copy));
   // The originals, and references to them from elsewhere, are as they were.
   CHECK(scene.Get<pk::Animator>(robot).Targets.at("inside") == editor.GetId(hand));
   CHECK(scene.Get<pk::Animator>(player).Targets.at("robot") == editor.GetId(robot));

   CheckUndoRedo(editor, before, {}, editor.GetId(copy));
}


TEST_CASE("Deleting an entity deletes its descendants, and undoing brings them back", "[Editor][EntityEdits]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity room = scene.CreateEntity("Room");
   const pk::Entity lamp = scene.CreateEntity("Lamp", room);
   const pk::Entity bulb = scene.CreateEntity("Bulb", lamp);
   scene.CreateEntity("Shade", lamp);
   scene.CreateEntity("Filament", bulb);
   scene.Add<pk::Light>(bulb, pk::Light{.Intensity = 40.0f});
   // Refers to an entity that is deleted, and again once it is back.
   scene.Add<pk::Animator>(room).Targets["bulb"] = editor.GetId(bulb);
   const pk::Id lampId = editor.GetId(lamp);
   const std::string before = editor.GetState();

   SECTION("The selection is cleared if it was the entity") {
      editor.context.selection = lamp;
      pk::DeleteEntity(editor.context, lamp);
      CHECK(editor.context.selection.IsNull());
   }

   SECTION("Or a descendant of it") {
      editor.context.selection = editor.GetChildren(bulb).front();
      pk::DeleteEntity(editor.context, lamp);
      CHECK(editor.context.selection.IsNull());
   }

   SECTION("And kept if it was anything else") {
      editor.context.selection = room;
      pk::DeleteEntity(editor.context, lamp);
      CHECK(editor.context.selection == room);
   }

   CHECK(scene.GetEntityCount() == 1);
   CHECK(editor.history.GetUndoDescription() == "Delete Lamp");
   CheckUndoRedo(editor, before, lampId, {});
}


TEST_CASE("Undoing a deletion puts the entity back as its parent's last child", "[Editor][EntityEdits]") {
   EditorFixture editor;
   const pk::Entity parent = editor.scene.CreateEntity("Parent");
   const pk::Entity first = editor.scene.CreateEntity("First", parent);
   const pk::Entity second = editor.scene.CreateEntity("Second", parent);
   const pk::Id firstId = editor.GetId(first);
   pk::DeleteEntity(editor.context, first);
   editor.Undo();
   CHECK(editor.GetChildren(parent) == std::vector{second, editor.scene.FindEntity(firstId)});
}


TEST_CASE("Reparenting keeps an entity's place in the world", "[Editor][EntityEdits]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity table = scene.CreateEntity("Table");
   scene.Get<pk::Transform>(table) = {.Translation = rtm::vector_set(1.0f, 2.0f, 3.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.7f), .Scale = rtm::vector_set(2.0f, 2.0f, 2.0f)};
   const pk::Entity shelf = scene.CreateEntity("Shelf");
   scene.Get<pk::Transform>(shelf) = {.Translation = rtm::vector_set(-4.0f, 0.5f, 1.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -0.4f), .Scale = rtm::vector_set(1.0f, 3.0f, 0.5f)};
   scene.CreateEntity("Book", shelf);
   const pk::Entity cup = scene.CreateEntity("Cup", table);
   scene.Get<pk::Transform>(cup).Translation = rtm::vector_set(0.5f, 1.0f, 0.0f);
   const pk::Entity spoon = scene.CreateEntity("Spoon", cup);
   scene.Get<pk::Transform>(spoon).Translation = rtm::vector_set(0.0f, 0.1f, 0.0f);
   const pk::Transform cupWorld = scene.ComputeWorldTransform(cup);
   const pk::Transform spoonWorld = scene.ComputeWorldTransform(spoon);
   const std::string before = editor.GetState();

   SECTION("Under another parent, as its last child") {
      pk::ReparentEntity(editor.context, cup, shelf);
      CHECK(editor.GetChildren(shelf).back() == cup);
   }

   SECTION("As a root") {
      pk::ReparentEntity(editor.context, cup, {});
      CHECK(scene.GetParent(cup).IsNull());
   }

   CHECK(scene.GetParent(spoon) == cup);
   CheckTransform(scene.ComputeWorldTransform(cup), cupWorld);
   CheckTransform(scene.ComputeWorldTransform(spoon), spoonWorld);
   CHECK(editor.history.GetUndoDescription() == "Reparent Cup");
   CheckUndoRedo(editor, before, editor.GetId(cup), editor.GetId(cup));
}


TEST_CASE("An entity on a joint moves to the matching joint of another skeleton", "[Editor][EntityEdits]") {
   const auto makeSkeleton = [](const std::string& prefix, const float size) {
      const auto at = [size](const float x, const float y, const float z) {
         return rtm::vqv_set(rtm::quat_identity(), rtm::vector_mul(rtm::vector_set(x, y, z), size), rtm::vector_set(1.0f));
      };
      return pk::Skeleton({prefix + "Hips", prefix + "Spine", prefix + "Head", prefix + "LeftArm", prefix + "LeftHand", prefix + "LeftLeg", prefix + "LeftFoot"}, {pk::NoParent, 0, 1, 1, 3, 0, 5}, {at(0.0f, 1.0f, 0.0f), at(0.0f, 0.5f, 0.0f), at(0.0f, 0.3f, 0.0f), at(0.3f, 0.0f, 0.0f), at(0.4f, 0.0f, 0.0f), at(0.1f, -0.5f, 0.0f), at(0.0f, -0.4f, 0.1f)});
   };
   EditorFixture editor;
   const pk::AssetId smallSkeleton = pk::DeriveGuid({}, "Small");
   const pk::AssetId largeSkeleton = pk::DeriveGuid({}, "Large");
   editor.assets.Add(smallSkeleton, pk::SkeletonAsset{.name = "Small", .skeleton = makeSkeleton("", 1.0f)});
   editor.assets.Add(largeSkeleton, pk::SkeletonAsset{.name = "Large", .skeleton = makeSkeleton("mixamorig:", 2.0f)});

   pk::Scene& scene = editor.scene;
   const pk::Entity small = scene.CreateEntity("Small");
   scene.Add<pk::SkeletonPose>(small).Skeleton = smallSkeleton;
   const pk::Entity large = scene.CreateEntity("Large");
   scene.Add<pk::SkeletonPose>(large).Skeleton = largeSkeleton;
   const pk::Entity twin = scene.CreateEntity("Twin");
   scene.Add<pk::SkeletonPose>(twin).Skeleton = smallSkeleton;
   const pk::Entity sword = scene.CreateEntity("Sword", small);
   scene.Add<pk::Socket>(sword).Joint = "LeftHand";
   scene.Get<pk::Transform>(sword).Translation = rtm::vector_set(0.0f, 0.1f, 0.2f);
   const std::string before = editor.GetState();

   SECTION("Of another rig, mapped and rescaled") {
      pk::ReparentEntity(editor.context, sword, large);
      CHECK(scene.Get<pk::Socket>(sword).Joint == "mixamorig:LeftHand");
      CheckVector(scene.Get<pk::Transform>(sword).Translation, rtm::vector_set(0.0f, 0.2f, 0.4f));
   }

   SECTION("Of the same skeleton, unchanged") {
      pk::ReparentEntity(editor.context, sword, twin);
      CHECK(scene.Get<pk::Socket>(sword).Joint == "LeftHand");
      CheckVector(scene.Get<pk::Transform>(sword).Translation, rtm::vector_set(0.0f, 0.1f, 0.2f));
   }

   CheckUndoRedo(editor, before, editor.GetId(sword), editor.GetId(sword));
}


TEST_CASE("Moves that would make a cycle, or change nothing, are refused", "[Editor][EntityEdits]") {
   EditorFixture editor;
   const pk::Entity root = editor.scene.CreateEntity("Root");
   const pk::Entity child = editor.scene.CreateEntity("Child", root);
   const pk::Entity grandchild = editor.scene.CreateEntity("Grandchild", child);
   const pk::Entity other = editor.scene.CreateEntity("Other");

   CHECK_FALSE(pk::CanReparent(editor.context, root, root));
   CHECK_FALSE(pk::CanReparent(editor.context, root, child));
   CHECK_FALSE(pk::CanReparent(editor.context, root, grandchild));
   CHECK_FALSE(pk::CanReparent(editor.context, child, root));
   CHECK_FALSE(pk::CanReparent(editor.context, root, {}));

   CHECK(pk::CanReparent(editor.context, root, other));
   CHECK(pk::CanReparent(editor.context, child, {}));
   CHECK(pk::CanReparent(editor.context, grandchild, root));
}


TEST_CASE("A prefab being edited keeps its one root", "[Editor][EntityEdits][Prefab]") {
   EditorFixture editor;
   const pk::Entity root = editor.scene.CreateEntity("Root");
   const pk::Entity child = editor.scene.CreateEntity("Child", root);
   const pk::Entity grandchild = editor.scene.CreateEntity("Grandchild", child);

   SECTION("In a scene, no root is special") {
      CHECK_FALSE(pk::IsPrefabRoot(editor.context, root));
      CHECK(pk::GetTopLevelParent(editor.context).IsNull());
      CHECK(pk::CanReparent(editor.context, child, {}));
   }

   SECTION("In a prefab, nothing else can become a root") {
      editor.context.isPrefab = true;
      CHECK(pk::IsPrefabRoot(editor.context, root));
      CHECK_FALSE(pk::IsPrefabRoot(editor.context, child));
      CHECK(pk::GetTopLevelParent(editor.context) == root);
      CHECK_FALSE(pk::CanReparent(editor.context, child, {}));
      CHECK(pk::CanReparent(editor.context, grandchild, root));

      // Without exactly one root, there is nowhere to add to.
      editor.scene.CreateEntity("Second root");
      CHECK(pk::GetTopLevelParent(editor.context).IsNull());
   }

   SECTION("In a prefab, other prefabs cannot be added") {
      const LampInstance lamp(editor);
      const std::string before = editor.GetState();
      const std::string description(editor.history.GetUndoDescription());
      editor.context.isPrefab = true;
      CHECK(pk::InstantiatePrefabAsset(editor.context, s_LampPrefab, root).IsNull());
      CHECK(editor.GetState() == before);
      CHECK(editor.context.selection == lamp.root);
      editor.Undo();
      CHECK_FALSE(editor.history.CanUndo());
   }
}


TEST_CASE("Adding a prefab instance is one step holding all its entities", "[Editor][EntityEdits][Prefab]") {
   EditorFixture editor;
   const std::string before = editor.GetState();
   const LampInstance lamp(editor);
   CHECK(editor.scene.Get<pk::PrefabInstance>(lamp.root).Prefab == s_LampPrefab);
   CHECK(editor.context.selection == lamp.root);

   // Redoing needs neither the prefab nor its file.
   editor.prefabs.Clear();
   CheckUndoRedo(editor, before, {}, editor.GetId(lamp.root));
}


TEST_CASE("Only a prefab instance's root, and entities added to it, can be moved", "[Editor][EntityEdits][Prefab]") {
   EditorFixture editor;
   const LampInstance lamp(editor);
   const pk::Entity room = editor.scene.CreateEntity("Room");
   const pk::Entity moth = editor.scene.CreateEntity("Moth", lamp.bulb);
   CHECK(pk::CanReparent(editor.context, lamp.root, room));
   CHECK_FALSE(pk::CanReparent(editor.context, lamp.bulb, room));
   CHECK_FALSE(pk::CanReparent(editor.context, lamp.bulb, {}));
   CHECK(pk::CanReparent(editor.context, moth, room));
   CHECK(pk::CanReparent(editor.context, room, lamp.bulb));
}


TEST_CASE("Duplicating within a prefab instance adds an entity; duplicating its root makes another instance", "[Editor][EntityEdits][Prefab]") {
   EditorFixture editor;
   const LampInstance lamp(editor);
   const std::string before = editor.GetState();

   SECTION("Within") {
      const pk::Entity copy = pk::DuplicateEntity(editor.context, lamp.bulb);
      CHECK(editor.scene.GetParent(copy) == lamp.root);
      CHECK_FALSE(editor.scene.Has<pk::PrefabSource>(copy));
      CHECK(editor.scene.Has<pk::PrefabSource>(lamp.bulb));
      CheckUndoRedo(editor, before, {}, editor.GetId(copy));
   }

   SECTION("The root") {
      const pk::Entity copy = pk::DuplicateEntity(editor.context, lamp.root);
      CHECK(editor.scene.Has<pk::PrefabInstance>(copy));
      CHECK(editor.scene.Has<pk::PrefabSource>(editor.GetChildren(copy).at(0)));
      CHECK(pk::FindPrefabInstances(editor.scene).size() == 2);
      CheckUndoRedo(editor, before, {}, editor.GetId(copy));
   }
}


TEST_CASE("Reverting a prefab instance's changes is one step", "[Editor][EntityEdits][Prefab]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const LampInstance lamp(editor);
   pk::Light& light = scene.Get<pk::Light>(lamp.bulb);
   light.Intensity = 5.0f;
   light.Range = 3.0f;
   const auto prefabRange = pk::Light{}.Range;
   const pk::Entity moth = scene.CreateEntity("Moth", lamp.bulb);
   const pk::Id rootId = editor.GetId(lamp.root);
   const std::string before = editor.GetState();

   SECTION("One field") {
      editor.context.selection = lamp.bulb;
      pk::RevertPrefabChange(editor.context, lamp.bulb, "Light", "intensity");
      CHECK(scene.Get<pk::Light>(lamp.bulb).Intensity == 100.0f);
      CHECK(scene.Get<pk::Light>(lamp.bulb).Range == 3.0f);
      CHECK(scene.IsValid(moth));
      CHECK(editor.context.selection == lamp.bulb);
      CHECK(editor.history.GetUndoDescription() == "Revert Bulb Light.intensity");
   }

   SECTION("One component") {
      pk::RevertPrefabChange(editor.context, lamp.bulb, "Light", {});
      CHECK(scene.Get<pk::Light>(lamp.bulb).Intensity == 100.0f);
      CHECK(scene.Get<pk::Light>(lamp.bulb).Range == prefabRange);
      CHECK(scene.IsValid(moth));
   }

   SECTION("Everything, added entities included") {
      editor.context.selection = moth;
      pk::RevertPrefabChanges(editor.context, lamp.root);
      CHECK(scene.Get<pk::Light>(lamp.bulb).Intensity == 100.0f);
      CHECK_FALSE(scene.IsValid(moth));
      // The selected entity went, so the instance is selected in its place.
      CHECK(editor.context.selection == lamp.root);
   }

   CheckUndoRedo(editor, before, rootId, rootId);
}


TEST_CASE("Reverting does nothing without the prefab, or outside an instance", "[Editor][EntityEdits][Prefab]") {
   EditorFixture editor;
   const LampInstance lamp(editor);
   const pk::Entity room = editor.scene.CreateEntity("Room");
   editor.scene.Get<pk::Light>(lamp.bulb).Intensity = 5.0f;
   editor.history.Clear();
   const std::string before = editor.GetState();

   pk::RevertPrefabChange(editor.context, room, "Name", "value");
   editor.prefabs.Clear();
   pk::RevertPrefabChange(editor.context, lamp.bulb, "Light", {});
   pk::RevertPrefabChanges(editor.context, lamp.root);
   CHECK(editor.GetState() == before);
   CHECK_FALSE(editor.history.CanUndo());
}


TEST_CASE("A step for many entities restores parents before children both ways", "[Editor][EntityEdits][Undo]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity oldParent = scene.CreateEntity("Old parent");
   const pk::Entity moved = scene.CreateEntity("Moved", oldParent);
   scene.CreateEntity("Child", moved);
   scene.CreateEntity("Deleted", oldParent);
   const pk::Entity bystander = scene.CreateEntity("Bystander");
   std::vector<pk::EntitySnapshot> before = pk::CaptureSubtree(scene, editor.components, oldParent);

   // The moved entity's old parent exists only before, and its new one, itself under a new
   // entity, only after, so it has to come after both.
   const pk::Entity grandparent = scene.CreateEntity("New grandparent", bystander);
   const pk::Entity newParent = scene.CreateEntity("New parent", grandparent);
   scene.SetParent(moved, newParent);
   scene.DestroyEntity(oldParent);
   std::vector<pk::EntitySnapshot> after = pk::CaptureSubtree(scene, editor.components, grandparent);

   // Given in the worst order, children first, and with one entity captured twice.
   std::ranges::reverse(before);
   std::ranges::reverse(after);
   before.push_back(before.front());
   after.push_back(after.front());
   pk::RecordEntitiesEdit(editor.context, "Rearrange", std::move(before), std::move(after));

   const std::string stateAfter = editor.GetState();
   editor.Undo();
   CHECK(scene.GetEntityCount() == 5);
   // Siblings come back in the order they were given, reversed here, so what is compared is which
   // entity is under which.
   const pk::Entity restoredParent = scene.GetParent(moved);
   REQUIRE_FALSE(restoredParent.IsNull());
   CHECK(scene.Get<pk::Name>(restoredParent).Value == "Old parent");
   // The first entity in the step, so a parent whatever order the snapshots were given in.
   CHECK(editor.context.selection == restoredParent);
   CHECK(editor.GetChildren(restoredParent).size() == 2);
   CHECK(editor.GetChildren(moved).size() == 1);
   CHECK(editor.GetChildren(bystander).empty());
   editor.Redo();
   CHECK(editor.GetState() == stateAfter);
   CHECK(editor.GetChildren(bystander) == std::vector{editor.context.selection});
}


TEST_CASE("Recovering or reverting a whole scene can be undone when a parent and child swapped places", "[Editor][EntityEdits][Undo]") {
   EditorFixture editor;
   pk::Scene& scene = editor.scene;
   const pk::Entity a = scene.CreateEntity("A");
   const pk::Entity b = scene.CreateEntity("B", a);
   scene.CreateEntity("Under B", b);
   const std::string stateBefore = editor.GetState();
   std::vector<pk::EntitySnapshot> before = pk::CaptureScene(scene, editor.components);

   // Two edits by hand, but one step when the scene is recovered from its auto-saved copy, or
   // reverted to its file (see EditorDocument::ReplaceContents). New entities come between the
   // two that swapped, so they have to be made in the middle.
   const pk::Entity between = scene.CreateEntity("Between", b);
   scene.SetParent(b, {});
   scene.SetParent(a, between);
   scene.CreateEntity("Under A", a);
   const std::string stateAfter = editor.GetState();
   pk::RecordEntitiesEdit(editor.context, "Recover Unsaved Changes", std::move(before), pk::CaptureScene(scene, editor.components));

   editor.Undo();
   CHECK(editor.GetState() == stateBefore);
   editor.Redo();
   CHECK(editor.GetState() == stateAfter);
   editor.Undo();
   CHECK(editor.GetState() == stateBefore);
}
