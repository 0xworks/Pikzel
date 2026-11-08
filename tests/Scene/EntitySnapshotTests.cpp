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

pk::ComponentRegistry CreateRegistry() {
   pk::ComponentRegistry registry;
   pk::RegisterSceneComponents(registry);
   return registry;
}


std::vector<std::string> GetChildNames(const pk::Scene& scene, const pk::Entity parent) {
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

   const pk::Entity restored = pk::RestoreEntity(scene, registry, snapshot);
   CHECK(restored == lamp);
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

   for (const pk::EntitySnapshot& snapshot : snapshots) {
      pk::RestoreEntity(scene, registry, snapshot);
   }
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
   pk::RestoreEntity(scene, registry, snapshot);
   CHECK(scene.GetParent(child) == parent);
}
