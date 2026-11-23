#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/EntityReferences.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace pk = Pikzel;

namespace {

struct Waypoint {
   pk::Id Target;
   float Wait = 0.0f;
};

// A component with an entity reference of every kind reflection describes: a single Id, an
// IdMap, and Ids inside the elements of a List.
struct Follower {
   pk::Id Target;
   std::map<std::string, pk::Id> Watched;
   std::vector<Waypoint> Waypoints;
};


pk::ComponentRegistry
CreateRegistry() {
   pk::ComponentRegistry registry;
   pk::RegisterSceneComponents(registry);
   pk::RegisterScriptComponents(registry);
   registry.Register<Follower>("Follower")
      .Field<&Follower::Target>("target", {.hint = pk::FieldHint::Entity})
      .Field<&Follower::Watched>("watched", {.hint = pk::FieldHint::Entity})
      .ListField<&Follower::Waypoints>("waypoints", {pk::MakeField<&Waypoint::Target>("target", {.hint = pk::FieldHint::Entity}), pk::MakeField<&Waypoint::Wait>("wait")});
   return registry;
}


// A Script whose one field, "Target", holds an entity.
pk::Script
MakeScript(const pk::Id target) {
   return pk::Script{.ClassName = "Test.Seeker", .Fields = pk::SetScriptField("", "Target", {.type = pk::ScriptFieldType::Entity, .value = target})};
}


pk::Id
GetScriptTarget(const pk::Script& script) {
   const std::optional<std::vector<pk::ScriptFieldEntry>> entries = pk::ReadScriptFields(script.Fields);
   REQUIRE(entries.has_value());
   REQUIRE(entries->size() == 1);
   REQUIRE(entries->front().value.has_value());
   return std::get<pk::Id>(entries->front().value->value);
}


Follower
MakeFollower(const pk::Id target) {
   return Follower{.Target = target, .Watched = {{"head", target}}, .Waypoints = {{.Target = target, .Wait = 1.0f}}};
}


void
CheckFollower(const Follower& follower, const pk::Id target) {
   CHECK(follower.Target == target);
   CHECK(follower.Watched.at("head") == target);
   REQUIRE(follower.Waypoints.size() == 1);
   CHECK(follower.Waypoints.front().Target == target);
   CHECK(follower.Waypoints.front().Wait == 1.0f);
}

}


TEST_CASE("Every kind of entity reference is visited, and null ones are not", "[Scene][EntityReferences]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   Follower follower = MakeFollower(pk::Id{7});
   follower.Watched["tail"] = {};

   std::vector<pk::Id> visited;
   pk::ForEachEntityReference(*registry.Find<Follower>(), &follower, [&](pk::Id& target) {
      visited.push_back(target);
   });
   CHECK(visited == std::vector<pk::Id>{pk::Id{7}, pk::Id{7}, pk::Id{7}});

   pk::Script script = MakeScript(pk::Id{9});
   const std::string before = script.Fields;
   visited.clear();
   pk::ForEachEntityReference(*registry.Find<pk::Script>(), &script, [&](pk::Id& target) {
      visited.push_back(target);
   });
   CHECK(visited == std::vector<pk::Id>{pk::Id{9}});
   // Visiting without changing anything leaves the text exactly as it was.
   CHECK(script.Fields == before);
}


TEST_CASE("Entity references survive saving and loading", "[Scene][EntityReferences][Serialization]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(1);
   const pk::Entity target = scene.CreateEntity("Target");
   const pk::Entity follower = scene.CreateEntity("Follower");
   const pk::Id targetId = scene.Get<const pk::Id>(target);
   scene.Add<Follower>(follower, MakeFollower(targetId));
   scene.Add<pk::Script>(follower, MakeScript(targetId));

   const std::string text = pk::SerializeScene(scene, registry, {});
   const pk::Scene loaded = pk::DeserializeScene(text, registry, {});

   const pk::Entity loadedFollower = loaded.FindEntity(scene.Get<const pk::Id>(follower));
   REQUIRE(loaded.IsValid(loadedFollower));
   CheckFollower(loaded.Get<Follower>(loadedFollower), targetId);
   CHECK(GetScriptTarget(loaded.Get<pk::Script>(loadedFollower)) == targetId);
   CHECK(loaded.Get<pk::Name>(loaded.FindEntity(targetId)).Value == "Target");
   CHECK(pk::FindUnresolvedEntityReferences(loaded, registry).empty());
   CHECK(pk::SerializeScene(loaded, registry, {}) == text);
}


TEST_CASE("References to entities not in the scene are reported and kept", "[Scene][EntityReferences][Serialization]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(2);
   const pk::Entity follower = scene.CreateEntity("Follower");
   const pk::Id missing{0x1234};
   scene.Add<Follower>(follower, Follower{.Target = missing});
   scene.Add<pk::Script>(follower, MakeScript(missing));

   // Saving writes the reference as it is, though its target is not in the scene.
   const std::string text = pk::SerializeScene(scene, registry, {});
   const pk::Scene loaded = pk::DeserializeScene(text, registry, {});

   std::vector<pk::UnresolvedEntityReference> unresolved = pk::FindUnresolvedEntityReferences(loaded, registry);
   REQUIRE(unresolved.size() == 2);
   std::ranges::sort(unresolved, {}, &pk::UnresolvedEntityReference::component);
   const pk::Entity loadedFollower = loaded.FindEntity(scene.Get<const pk::Id>(follower));
   CHECK(unresolved[0].entity == loadedFollower);
   CHECK(unresolved[0].component == "Follower");
   CHECK(unresolved[0].target == missing);
   CHECK(unresolved[1].component == "Script");
   CHECK(unresolved[1].target == missing);

   // Loading kept the reference, so saving again gives the same file.
   CHECK(loaded.Get<Follower>(loadedFollower).Target == missing);
   CHECK(pk::SerializeScene(loaded, registry, {}) == text);
}


TEST_CASE("Copies refer to copies within the copied set, and to originals outside it", "[Scene][EntityReferences][EntitySnapshot]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(3);
   const pk::Entity outside = scene.CreateEntity("Outside");
   const pk::Entity root = scene.CreateEntity("Root");
   const pk::Entity child = scene.CreateEntity("Child", root);
   const pk::Id outsideId = scene.Get<const pk::Id>(outside);
   const pk::Id rootId = scene.Get<const pk::Id>(root);
   const pk::Id childId = scene.Get<const pk::Id>(child);

   // The root refers down to its child, the child up to the root (a reference to an entity
   // earlier in the set) and out of the set.
   scene.Add<Follower>(root, MakeFollower(childId));
   scene.Add<pk::Script>(root, MakeScript(childId));
   scene.Add<Follower>(child, Follower{.Target = rootId, .Watched = {{"other", outsideId}}});
   scene.Add<pk::Script>(child, MakeScript(outsideId));

   const std::vector<pk::EntitySnapshot> snapshots = pk::CaptureSubtree(scene, registry, root);
   const std::vector<pk::Entity> copies = pk::InstantiateCopies(scene, registry, snapshots, {});
   REQUIRE(copies.size() == 2);
   const pk::Entity rootCopy = copies[0];
   const pk::Entity childCopy = copies[1];

   // New entities, with new Ids, in the same shape.
   CHECK(scene.GetEntityCount() == 5);
   CHECK(scene.Get<const pk::Id>(rootCopy) != rootId);
   CHECK(scene.Get<const pk::Id>(childCopy) != childId);
   CHECK(scene.GetParent(rootCopy).IsNull());
   CHECK(scene.GetParent(childCopy) == rootCopy);
   CHECK(scene.Get<pk::Name>(childCopy).Value == "Child");

   const pk::Id rootCopyId = scene.Get<const pk::Id>(rootCopy);
   const pk::Id childCopyId = scene.Get<const pk::Id>(childCopy);
   CheckFollower(scene.Get<Follower>(rootCopy), childCopyId);
   CHECK(GetScriptTarget(scene.Get<pk::Script>(rootCopy)) == childCopyId);
   CHECK(scene.Get<Follower>(childCopy).Target == rootCopyId);
   CHECK(scene.Get<Follower>(childCopy).Watched.at("other") == outsideId);
   CHECK(GetScriptTarget(scene.Get<pk::Script>(childCopy)) == outsideId);

   // The originals are untouched.
   CheckFollower(scene.Get<Follower>(root), childId);
   CHECK(scene.Get<Follower>(child).Target == rootId);
   CHECK(GetScriptTarget(scene.Get<pk::Script>(root)) == childId);
}


TEST_CASE("Copies of a subtree go under the parent given", "[Scene][EntityReferences][EntitySnapshot]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(4);
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity entity = scene.CreateEntity("Entity", parent);

   const std::vector<pk::EntitySnapshot> snapshots = pk::CaptureSubtree(scene, registry, entity);
   const pk::Entity copy = pk::InstantiateCopies(scene, registry, snapshots, scene.GetParent(entity)).front();
   CHECK(scene.GetParent(copy) == parent);
   CHECK(scene.Get<pk::Name>(copy).Value == "Entity");
}


TEST_CASE("References survive their target being deleted and restored, as undo does", "[Scene][EntityReferences][EntitySnapshot]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(5);
   const pk::Entity target = scene.CreateEntity("Target");
   const pk::Entity follower = scene.CreateEntity("Follower");
   const pk::Id targetId = scene.Get<const pk::Id>(target);
   scene.Add<Follower>(follower, MakeFollower(targetId));

   // Deleting the target, as the editor's Delete does, leaves the reference unresolved...
   const std::vector<pk::EntitySnapshot> deleted = pk::CaptureSubtree(scene, registry, target);
   scene.DestroyEntity(target);
   REQUIRE(pk::FindUnresolvedEntityReferences(scene, registry).size() == 3);

   // ...and undoing it recreates the target with its Id, which the reference finds again,
   // with nothing done to the reference itself.
   for (const pk::EntitySnapshot& snapshot : deleted) {
      pk::RestoreEntity(scene, registry, snapshot);
   }
   CHECK(pk::FindUnresolvedEntityReferences(scene, registry).empty());
   CHECK(scene.Get<pk::Name>(scene.FindEntity(scene.Get<Follower>(follower).Target)).Value == "Target");
}


TEST_CASE("Undoing and redoing a duplication keeps references between the copies", "[Scene][EntityReferences][EntitySnapshot]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(6);
   const pk::Entity root = scene.CreateEntity("Root");
   const pk::Entity child = scene.CreateEntity("Child", root);
   scene.Add<Follower>(root, Follower{.Target = scene.Get<const pk::Id>(child)});

   // As the editor records a duplication: snapshots of the copies, taken after.
   const pk::Entity rootCopy = pk::InstantiateCopies(scene, registry, pk::CaptureSubtree(scene, registry, root), {}).front();
   const std::vector<pk::EntitySnapshot> after = pk::CaptureSubtree(scene, registry, rootCopy);
   const pk::Id rootCopyId = scene.Get<const pk::Id>(rootCopy);

   // Undo destroys the copies; redo restores them, with the same Ids.
   scene.DestroyEntity(rootCopy);
   CHECK(scene.GetEntityCount() == 2);
   for (const pk::EntitySnapshot& snapshot : after) {
      pk::RestoreEntity(scene, registry, snapshot);
   }
   const pk::Entity redone = scene.FindEntity(rootCopyId);
   REQUIRE(scene.IsValid(redone));
   const pk::Entity redoneChild = scene.FindEntity(scene.Get<Follower>(redone).Target);
   REQUIRE(scene.IsValid(redoneChild));
   CHECK(scene.GetParent(redoneChild) == redone);
   CHECK(redoneChild != child);
   CHECK(pk::FindUnresolvedEntityReferences(scene, registry).empty());
}
