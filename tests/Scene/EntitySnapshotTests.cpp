#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/vector4f.h>

#include <any>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

pk::ComponentRegistry
CreateRegistry() {
   pk::ComponentRegistry registry;
   pk::RegisterSceneComponents(registry);
   return registry;
}


std::vector<std::string>
GetChildNames(const pk::Scene& scene, const pk::Entity parent) {
   std::vector<std::string> names;
   scene.ForEachChild(parent, [&](const pk::Entity child) {
      names.push_back(scene.Get<pk::Name>(child).Value);
   });
   return names;
}

}


TEST_CASE("The registry copies and assigns whole components", "[Reflection][Scene]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   const pk::ComponentDescription* light = registry.Find<pk::Light>();
   REQUIRE(light != nullptr);

   pk::Scene scene(1);
   const pk::Entity entity = scene.CreateEntity();
   CHECK_FALSE(light->copy(scene, entity).has_value());

   // Assigning adds a component the entity does not have, and replaces one it does.
   light->assign(scene, entity, pk::Light{.Intensity = 5.0f});
   REQUIRE(scene.Has<pk::Light>(entity));
   CHECK(scene.Get<pk::Light>(entity).Intensity == 5.0f);

   const std::any copy = light->copy(scene, entity);
   scene.Get<pk::Light>(entity).Intensity = 9.0f;
   light->assign(scene, entity, copy);
   CHECK(scene.Get<pk::Light>(entity).Intensity == 5.0f);
}


TEST_CASE("Restoring a snapshot undoes changes to an entity's components", "[Scene]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(1);
   const pk::Entity lamp = scene.CreateEntity("Lamp");
   scene.Get<pk::Transform>(lamp).Translation = rtm::vector_set(1.0f, 2.0f, 3.0f);
   scene.Add<pk::Light>(lamp, pk::Light{.Intensity = 800.0f});

   const pk::EntitySnapshot snapshot = pk::CaptureEntity(scene, registry, lamp);
   CHECK(snapshot.id == scene.Get<const pk::Id>(lamp));
   CHECK(snapshot.parent.Value == 0);

   // Change a value, rename it, remove a component and add another.
   scene.Get<pk::Transform>(lamp).Translation = rtm::vector_set(-5.0f, 0.0f, 0.0f);
   scene.Get<pk::Name>(lamp).Value = "Torch";
   scene.Remove<pk::Light>(lamp);
   scene.Add<pk::MeshInstance>(lamp);

   pk::RestoreEntities(scene, registry, {&snapshot, 1});
   CHECK(scene.FindEntity(snapshot.id) == lamp);
   CHECK(rtm::vector_get_x(scene.Get<pk::Transform>(lamp).Translation) == 1.0f);
   CHECK(scene.Get<pk::Name>(lamp).Value == "Lamp");
   REQUIRE(scene.Has<pk::Light>(lamp));
   CHECK(scene.Get<pk::Light>(lamp).Intensity == 800.0f);
   CHECK_FALSE(scene.Has<pk::MeshInstance>(lamp));
}


TEST_CASE("Restoring snapshots recreates destroyed entities with their Ids", "[Scene]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(1);
   const pk::Entity root = scene.CreateEntity("Root");
   const pk::Entity first = scene.CreateEntity("First", root);
   scene.CreateEntity("Second", root);
   scene.CreateEntity("Grandchild", first);
   const pk::Id rootId = scene.Get<const pk::Id>(root);

   // Parents come before their children, and siblings in order.
   const std::vector<pk::EntitySnapshot> snapshots = pk::CaptureSubtree(scene, registry, root);
   std::vector<std::string> names;
   for (const pk::EntitySnapshot& snapshot : snapshots) {
      for (const pk::ComponentSnapshot& component : snapshot.components) {
         if (component.description == registry.Find<pk::Name>()) {
            names.push_back(std::any_cast<const pk::Name&>(component.value).Value);
         }
      }
   }
   CHECK(names == std::vector<std::string>{"Root", "First", "Grandchild", "Second"});

   scene.DestroyEntity(root);
   CHECK(scene.GetEntityCount() == 0);

   pk::RestoreEntities(scene, registry, snapshots);
   CHECK(scene.GetEntityCount() == 4);
   const pk::Entity newRoot = scene.FindEntity(rootId);
   REQUIRE_FALSE(newRoot.IsNull());
   CHECK(GetChildNames(scene, newRoot) == std::vector<std::string>{"First", "Second"});
   const pk::Entity newFirst = scene.FindEntity(snapshots[1].id);
   CHECK(scene.GetParent(newFirst) == newRoot);
   CHECK(GetChildNames(scene, newFirst) == std::vector<std::string>{"Grandchild"});
}


TEST_CASE("Restoring a snapshot moves an entity back to its parent", "[Scene]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(1);
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity child = scene.CreateEntity("Child", parent);
   const pk::EntitySnapshot snapshot = pk::CaptureEntity(scene, registry, child);

   scene.SetParent(child, {});
   pk::RestoreEntities(scene, registry, {&snapshot, 1});
   CHECK(scene.GetParent(child) == parent);
}


TEST_CASE("Restoring snapshots puts entities back in their places among their siblings", "[Scene][Order]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(1);
   const pk::Entity root = scene.CreateEntity("Root");
   std::vector<pk::Entity> children;
   for (const char* name : {"A", "B", "C", "D", "E"}) {
      children.push_back(scene.CreateEntity(name, root));
   }
   const auto capture = [&](const std::vector<int>& indices) {
      std::vector<pk::EntitySnapshot> snapshots;
      for (const int index : indices) {
         snapshots.push_back(pk::CaptureEntity(scene, registry, children[index]));
      }
      return snapshots;
   };
   const std::vector<std::string> before = GetChildNames(scene, root);

   SECTION("Neighbours that were destroyed, captured in any order") {
      const std::vector<pk::EntitySnapshot> snapshots = capture({2, 0, 1});
      for (const int index : {0, 1, 2}) {
         scene.DestroyEntity(children[index]);
      }
      pk::RestoreEntities(scene, registry, snapshots);
      CHECK(GetChildNames(scene, root) == before);
   }

   SECTION("Entities that swapped places, around others that stayed") {
      const std::vector<pk::EntitySnapshot> snapshots = capture({0, 3, 4});
      scene.PlaceChild(children[4], root, {});
      scene.PlaceChild(children[0], root, children[2]);
      scene.PlaceChild(children[3], root, children[4]);
      REQUIRE(GetChildNames(scene, root) == std::vector<std::string>{"E", "D", "B", "C", "A"});
      pk::RestoreEntities(scene, registry, snapshots);
      CHECK(GetChildNames(scene, root) == before);
   }

   SECTION("One whose neighbour is gone stays where it is") {
      const std::vector<pk::EntitySnapshot> snapshots = capture({2});
      scene.DestroyEntity(children[1]);
      pk::RestoreEntities(scene, registry, snapshots);
      CHECK(GetChildNames(scene, root) == std::vector<std::string>{"A", "C", "D", "E"});
   }

   SECTION("The whole scene, roots included") {
      const pk::Entity other = scene.CreateEntity("Other");
      const std::vector<pk::EntitySnapshot> snapshots = pk::CaptureScene(scene, registry);
      scene.PlaceChild(other, {}, {});
      scene.PlaceChild(children[3], {}, other);
      scene.PlaceChild(children[4], root, {});
      scene.CreateEntity("Extra", root);
      scene.DestroyEntity(children[1]);
      pk::RestoreScene(scene, registry, snapshots);
      CHECK(GetChildNames(scene, root) == before);
      std::vector<pk::Entity> roots;
      scene.ForEachRoot([&](const pk::Entity entity) {
         roots.push_back(entity);
      });
      CHECK(roots == std::vector{root, other});
   }
}


TEST_CASE("Restoring a captured scene undoes everything done to it since", "[Scene]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(1);
   const pk::Entity root = scene.CreateEntity("Root");
   const pk::Entity first = scene.CreateEntity("First", root);
   const pk::Entity second = scene.CreateEntity("Second", root);
   const pk::Entity other = scene.CreateEntity("Other");
   scene.Add<pk::Light>(other, pk::Light{.Intensity = 5.0f});
   const pk::Id secondId = scene.Get<const pk::Id>(second);

   const std::vector<pk::EntitySnapshot> snapshots = pk::CaptureScene(scene, registry);
   CHECK(snapshots.size() == 4);

   // What playing a scene might do: move things, change and remove components, create
   // entities, put existing ones under them, and destroy others.
   scene.Get<pk::Transform>(first).Translation = rtm::vector_set(1.0f, 2.0f, 3.0f);
   scene.Get<pk::Light>(other).Intensity = 50.0f;
   scene.Add<pk::Light>(first);
   const pk::Entity spawned = scene.CreateEntity("Spawned");
   scene.CreateEntity("Spawned Child", spawned);
   scene.SetParent(other, spawned);
   scene.DestroyEntity(second);

   pk::RestoreScene(scene, registry, snapshots);

   CHECK(scene.GetEntityCount() == 4);
   // Entities that were never destroyed keep their handles.
   REQUIRE(scene.IsValid(root));
   REQUIRE(scene.IsValid(first));
   REQUIRE(scene.IsValid(other));
   CHECK(rtm::vector_all_equal3(scene.Get<pk::Transform>(first).Translation, rtm::vector_zero()));
   CHECK_FALSE(scene.Has<pk::Light>(first));
   CHECK(scene.Get<pk::Light>(other).Intensity == 5.0f);
   CHECK(scene.GetParent(other).IsNull());
   CHECK_FALSE(scene.IsValid(spawned));
   // A destroyed entity comes back with its Id, though perhaps not its handle.
   const pk::Entity newSecond = scene.FindEntity(secondId);
   REQUIRE_FALSE(newSecond.IsNull());
   CHECK(scene.GetParent(newSecond) == root);
   CHECK(GetChildNames(scene, root) == std::vector<std::string>{"First", "Second"});
}


TEST_CASE("Restoring a captured scene undoes a reversed hierarchy", "[Scene]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(1);
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity child = scene.CreateEntity("Child", parent);
   const std::vector<pk::EntitySnapshot> snapshots = pk::CaptureScene(scene, registry);

   // The child becomes the parent's parent: restoring must not make a cycle on the way back.
   scene.SetParent(child, {});
   scene.SetParent(parent, child);

   pk::RestoreScene(scene, registry, snapshots);
   CHECK(scene.GetParent(parent).IsNull());
   CHECK(scene.GetParent(child) == parent);
}
