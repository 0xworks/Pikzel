#include "Pikzel/Core/Guid.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/vector4f.h>

#include <stdexcept>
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


const pk::AssetId s_PrefabId = pk::DeriveGuid({}, "Prefabs/Lamp");


// A prefab of a lamp: a root, a bulb with a light, and a shade, with the root's Animator
// following the bulb, for references between prefab entities.
struct LampPrefab {
   pk::Scene scene{7};
   pk::Entity root;
   pk::Entity bulb;
   pk::Entity shade;

   LampPrefab() {
      root = scene.CreateEntity("Lamp");
      bulb = scene.CreateEntity("Bulb", root);
      shade = scene.CreateEntity("Shade", root);
      scene.Get<pk::Transform>(bulb).Translation = rtm::vector_set(0.0f, 1.0f, 0.0f);
      scene.Add<pk::Light>(bulb, pk::Light{.Type = pk::LightType::Point, .Intensity = 100.0f});
      scene.Add<pk::Animator>(root).Targets["bulb"] = scene.Get<const pk::Id>(bulb);
   }

   pk::Id GetId(const pk::Entity entity) const {
      return scene.Get<const pk::Id>(entity);
   }
};


pk::Entity
FindChild(const pk::Scene& scene, const pk::Entity parent, const std::string& name) {
   pk::Entity found;
   scene.ForEachChild(parent, [&](const pk::Entity child) {
      if (const pk::Name* childName = scene.TryGet<pk::Name>(child); childName != nullptr && childName->Value == name) {
         found = child;
      }
   });
   return found;
}

}


TEST_CASE("Derived Ids are stable and depend on both Ids", "[Scene][Prefab]") {
   // Changing the derivation would change the Ids of entities in saved instances.
   STATIC_CHECK(pk::DeriveId({1}, {2}) == pk::DeriveId({1}, {2}));
   CHECK(pk::DeriveId({1}, {2}) != pk::DeriveId({2}, {1}));
   CHECK(pk::DeriveId({1}, {2}) != pk::DeriveId({1}, {3}));
   CHECK(pk::DeriveId({0}, {0}).Value != 0);
}


TEST_CASE("A prefab must have exactly one root", "[Scene][Prefab]") {
   pk::Scene prefab(1);
   CHECK_THROWS_AS(pk::GetPrefabRoot(prefab), std::runtime_error);
   const pk::Entity root = prefab.CreateEntity();
   CHECK(pk::GetPrefabRoot(prefab) == root);
   prefab.CreateEntity();
   CHECK_THROWS_AS(pk::GetPrefabRoot(prefab), std::runtime_error);
}


TEST_CASE("Instantiating a prefab copies its hierarchy with derived Ids", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   const LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity parent = scene.CreateEntity("Room");

   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, parent);
   CHECK(scene.GetParent(root) == parent);
   CHECK(scene.Get<pk::Name>(root).Value == "Lamp");
   REQUIRE(scene.Has<pk::PrefabInstance>(root));
   CHECK(scene.Get<pk::PrefabInstance>(root).Prefab == s_PrefabId);
   CHECK(scene.Get<pk::PrefabSource>(root).Entity == prefab.GetId(prefab.root));

   const pk::Entity bulb = FindChild(scene, root, "Bulb");
   const pk::Entity shade = FindChild(scene, root, "Shade");
   REQUIRE_FALSE(bulb.IsNull());
   REQUIRE_FALSE(shade.IsNull());
   CHECK(scene.Get<pk::PrefabSource>(bulb).Entity == prefab.GetId(prefab.bulb));
   CHECK(scene.Get<const pk::Id>(bulb) == pk::DeriveId(scene.Get<const pk::Id>(root), prefab.GetId(prefab.bulb)));
   CHECK(scene.Get<pk::Light>(bulb).Intensity == 100.0f);
   CHECK(rtm::vector_get_y(scene.Get<pk::Transform>(bulb).Translation) == 1.0f);

   // The Animator follows the instance's bulb, not the prefab's.
   CHECK(scene.Get<pk::Animator>(root).Targets.at("bulb") == scene.Get<const pk::Id>(bulb));

   CHECK(pk::FindPrefabInstanceRoot(scene, shade) == root);
   CHECK(pk::FindPrefabInstanceRoot(scene, parent).IsNull());
   CHECK(pk::FindPrefabInstances(scene) == std::vector{root});
   CHECK(pk::FindPrefabInstances(scene, pk::DeriveGuid({}, "other")).empty());

   // A second instance gets entities of its own.
   const pk::Entity second = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   CHECK(FindChild(scene, second, "Bulb") != bulb);
   CHECK(scene.GetEntityCount() == 7);
}


TEST_CASE("Changes to a prefab reach its instances, keeping their overrides", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   const pk::Entity bulb = FindChild(scene, root, "Bulb");
   const pk::Entity shade = FindChild(scene, root, "Shade");

   // Override the bulb's intensity, move the instance, add a camera to the shade, and an entity.
   scene.Get<pk::Light>(bulb).Intensity = 5.0f;
   scene.Get<pk::Transform>(root).Translation = rtm::vector_set(10.0f, 0.0f, 0.0f);
   scene.Add<pk::Camera>(shade);
   const pk::Entity added = scene.CreateEntity("Moth", bulb);
   pk::RecordPrefabOverrides(scene, registry, root, prefab.scene);

   const pk::PrefabInstance& record = scene.Get<pk::PrefabInstance>(root);
   REQUIRE(record.Overrides.size() == 2);
   CHECK(record.Overrides[0].Entity == prefab.GetId(prefab.bulb));
   CHECK(record.Overrides[0].Component == "Light");
   CHECK(record.Overrides[0].Field == "intensity");
   CHECK(record.Overrides[1].Component == "Camera");
   CHECK(record.Overrides[1].Field.empty());
   CHECK(record.RemovedComponents.empty());
   CHECK(record.RemovedEntities.empty());

   // Change the prefab: the bulb's color and intensity, and the shade's name.
   prefab.scene.Get<pk::Light>(prefab.bulb).Color = {1.0f, 0.0f, 0.0f};
   prefab.scene.Get<pk::Light>(prefab.bulb).Intensity = 300.0f;
   prefab.scene.Get<pk::Name>(prefab.shade).Value = "Lampshade";
   pk::UpdatePrefabInstance(scene, registry, root, prefab.scene);

   CHECK(scene.Get<pk::Light>(bulb).Color[0] == 1.0f);
   CHECK(scene.Get<pk::Light>(bulb).Color[1] == 0.0f);
   CHECK(scene.Get<pk::Light>(bulb).Intensity == 5.0f);
   CHECK(scene.Get<pk::Name>(shade).Value == "Lampshade");
   CHECK(scene.Has<pk::Camera>(shade));
   CHECK(rtm::vector_get_x(scene.Get<pk::Transform>(root).Translation) == 10.0f);
   REQUIRE(scene.IsValid(added));
   CHECK(scene.GetParent(added) == bulb);
}


TEST_CASE("Removed components and entities stay removed", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   const pk::Entity bulb = FindChild(scene, root, "Bulb");
   scene.Remove<pk::Light>(bulb);
   scene.DestroyEntity(FindChild(scene, root, "Shade"));
   pk::RecordPrefabOverrides(scene, registry, root, prefab.scene);

   const pk::PrefabInstance& record = scene.Get<pk::PrefabInstance>(root);
   REQUIRE(record.RemovedComponents.size() == 1);
   CHECK(record.RemovedComponents[0].Component == "Light");
   REQUIRE(record.RemovedEntities.size() == 1);
   CHECK(record.RemovedEntities[0].Entity == prefab.GetId(prefab.shade));

   prefab.scene.Get<pk::Light>(prefab.bulb).Intensity = 1.0f;
   pk::UpdatePrefabInstance(scene, registry, root, prefab.scene);
   CHECK_FALSE(scene.Has<pk::Light>(bulb));
   CHECK(FindChild(scene, root, "Shade").IsNull());

   // Reverting brings both back.
   pk::RevertPrefabInstance(scene, registry, root, prefab.scene);
   CHECK(scene.Get<pk::Light>(bulb).Intensity == 1.0f);
   CHECK_FALSE(FindChild(scene, root, "Shade").IsNull());
}


TEST_CASE("Entities added to and removed from a prefab are added to and removed from instances", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   const pk::Entity added = scene.CreateEntity("Moth", FindChild(scene, root, "Shade"));

   const pk::Entity switchEntity = prefab.scene.CreateEntity("Switch", prefab.bulb);
   prefab.scene.DestroyEntity(prefab.shade);
   pk::UpdatePrefabInstance(scene, registry, root, prefab.scene);

   const pk::Entity bulb = FindChild(scene, root, "Bulb");
   const pk::Entity newSwitch = FindChild(scene, bulb, "Switch");
   REQUIRE_FALSE(newSwitch.IsNull());
   CHECK(scene.Get<const pk::Id>(newSwitch) == pk::DeriveId(scene.Get<const pk::Id>(root), prefab.GetId(switchEntity)));
   // The shade went, and the entity added below it with it.
   CHECK(FindChild(scene, root, "Shade").IsNull());
   CHECK_FALSE(scene.IsValid(added));
   CHECK(scene.GetEntityCount() == 3);
}


TEST_CASE("An instance's entities follow the prefab's order, and what was added keeps its place among them", "[Scene][Prefab][Order]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   using Names = std::vector<std::string>;
   const auto getNames = [&](const pk::Scene& from, const pk::Entity parent) {
      Names names;
      from.ForEachChild(parent, [&](const pk::Entity child) {
         names.push_back(from.Get<const pk::Name>(child).Value);
      });
      return names;
   };
   CHECK(getNames(scene, root) == Names{"Bulb", "Shade"});

   scene.PlaceChild(scene.CreateEntity("Tag"), root, {});
   scene.PlaceChild(scene.CreateEntity("Moth"), root, FindChild(scene, root, "Bulb"));
   const pk::Entity nested = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   scene.Get<pk::Name>(nested).Value = "Nested";
   scene.PlaceChild(nested, root, FindChild(scene, root, "Moth"));
   scene.CreateEntity("Dust", root);
   const Names placed = {"Tag", "Bulb", "Moth", "Nested", "Shade", "Dust"};
   REQUIRE(getNames(scene, root) == placed);

   SECTION("Updating with nothing changed leaves the order alone, and it is no override") {
      pk::RecordPrefabOverrides(scene, registry, root, prefab.scene);
      CHECK(scene.Get<pk::PrefabInstance>(root).Overrides.empty());
      pk::UpdatePrefabInstance(scene, registry, root, prefab.scene);
      CHECK(getNames(scene, root) == placed);
   }

   SECTION("Reordering the prefab, and adding to the middle of it") {
      prefab.scene.PlaceChild(prefab.shade, prefab.root, {});
      prefab.scene.PlaceChild(prefab.scene.CreateEntity("Switch"), prefab.root, prefab.shade);
      pk::UpdatePrefabInstance(scene, registry, root, prefab.scene);
      CHECK(getNames(scene, root) == Names{"Tag", "Shade", "Dust", "Switch", "Bulb", "Moth", "Nested"});
   }

   SECTION("Removing what an added entity followed") {
      prefab.scene.DestroyEntity(prefab.bulb);
      pk::UpdatePrefabInstance(scene, registry, root, prefab.scene);
      CHECK(getNames(scene, root) == Names{"Tag", "Moth", "Nested", "Shade", "Dust"});
   }

   SECTION("Applying the instance gives the prefab its order") {
      const pk::Scene applied = pk::ApplyPrefabInstance(scene, registry, root, prefab.scene);
      CHECK(getNames(applied, pk::GetPrefabRoot(applied)) == Names{"Tag", "Bulb", "Moth", "Shade", "Dust"});
      pk::UpdatePrefabInstance(scene, registry, root, applied);
      CHECK(getNames(scene, root) == placed);
   }
}


TEST_CASE("Overrides are saved, and still kept after loading", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   scene.Get<pk::Light>(FindChild(scene, root, "Bulb")).Intensity = 5.0f;
   scene.DestroyEntity(FindChild(scene, root, "Shade"));
   pk::RecordPrefabOverrides(scene, registry, root, prefab.scene);

   const std::string text = pk::SerializeScene(scene, registry, {});
   pk::Scene loaded = pk::DeserializeScene(text, registry, {});
   CHECK(pk::SerializeScene(loaded, registry, {}) == text);

   prefab.scene.Get<pk::Light>(prefab.bulb).Intensity = 300.0f;
   prefab.scene.Get<pk::Light>(prefab.bulb).Type = pk::LightType::Spot;
   const std::size_t updated = pk::UpdatePrefabInstances(loaded, registry, [&](const pk::AssetId id) {
      return id == s_PrefabId ? &prefab.scene : nullptr;
   });
   CHECK(updated == 1);
   const pk::Entity loadedRoot = loaded.FindEntity(scene.Get<const pk::Id>(root));
   const pk::Entity bulb = FindChild(loaded, loadedRoot, "Bulb");
   CHECK(loaded.Get<pk::Light>(bulb).Intensity == 5.0f);
   CHECK(loaded.Get<pk::Light>(bulb).Type == pk::LightType::Spot);
   CHECK(FindChild(loaded, loadedRoot, "Shade").IsNull());

   // An instance whose prefab is missing is left as it is.
   CHECK(pk::UpdatePrefabInstances(loaded, registry, [](pk::AssetId) {
            return nullptr;
         }) == 0);
   CHECK(loaded.GetEntityCount() == 2);
}


TEST_CASE("A duplicated instance updates as the original does", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   scene.Get<pk::Light>(FindChild(scene, root, "Bulb")).Intensity = 5.0f;
   pk::RecordPrefabOverrides(scene, registry, root, prefab.scene);

   const std::vector<pk::EntitySnapshot> snapshots = pk::CaptureSubtree(scene, registry, root);
   const pk::Entity copy = pk::InstantiateCopies(scene, registry, snapshots, {}).front();
   prefab.scene.Get<pk::Name>(prefab.shade).Value = "Lampshade";
   prefab.scene.Get<pk::Light>(prefab.bulb).Intensity = 300.0f;
   CHECK(pk::UpdatePrefabInstances(scene, registry, [&](pk::AssetId) {
            return &prefab.scene;
         }) == 2);

   CHECK(scene.GetEntityCount() == 6);
   CHECK_FALSE(FindChild(scene, copy, "Lampshade").IsNull());
   CHECK(scene.Get<pk::Light>(FindChild(scene, copy, "Bulb")).Intensity == 5.0f);
   // The copy's Animator follows the copy's bulb.
   CHECK(scene.Get<pk::Animator>(copy).Targets.at("bulb") == scene.Get<const pk::Id>(FindChild(scene, copy, "Bulb")));
}


TEST_CASE("A hierarchy made into a prefab becomes an instance of it", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   pk::Scene scene(2);
   const pk::Entity crate = scene.CreateEntity("Crate");
   scene.Get<pk::Transform>(crate).Translation = rtm::vector_set(4.0f, 0.0f, 0.0f);
   const pk::Entity lid = scene.CreateEntity("Lid", crate);
   scene.Add<pk::Animator>(crate).Targets["lid"] = scene.Get<const pk::Id>(lid);

   pk::MadePrefab made = pk::MakePrefab(scene, registry, crate);
   const pk::Entity prefabRoot = pk::GetPrefabRoot(made.prefab);
   CHECK(made.prefab.GetEntityCount() == 2);
   CHECK(rtm::vector_get_x(made.prefab.Get<pk::Transform>(prefabRoot).Translation) == 0.0f);
   const pk::Entity prefabLid = FindChild(made.prefab, prefabRoot, "Lid");
   CHECK(made.prefab.Get<pk::Animator>(prefabRoot).Targets.at("lid") == made.prefab.Get<const pk::Id>(prefabLid));
   CHECK(made.prefabIds.at(scene.Get<const pk::Id>(lid)) == made.prefab.Get<const pk::Id>(prefabLid));

   pk::ConvertToPrefabInstance(scene, crate, made, s_PrefabId);
   CHECK(scene.Get<pk::PrefabSource>(lid).Entity == made.prefab.Get<const pk::Id>(prefabLid));
   pk::RecordPrefabOverrides(scene, registry, crate, made.prefab);
   CHECK(scene.Get<pk::PrefabInstance>(crate).Overrides.empty());

   // Updating changes nothing: the instance keeps its entities and its place.
   pk::UpdatePrefabInstance(scene, registry, crate, made.prefab);
   CHECK(scene.IsValid(lid));
   CHECK(scene.GetEntityCount() == 2);
   CHECK(rtm::vector_get_x(scene.Get<pk::Transform>(crate).Translation) == 4.0f);
}


TEST_CASE("Applying an instance makes it the prefab", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   const LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   const pk::Entity other = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   const pk::Entity bulb = FindChild(scene, root, "Bulb");
   scene.Get<pk::Light>(bulb).Intensity = 5.0f;
   scene.Get<pk::Transform>(root).Translation = rtm::vector_set(3.0f, 0.0f, 0.0f);
   const pk::Entity added = scene.CreateEntity("Moth", bulb);
   pk::RecordPrefabOverrides(scene, registry, root, prefab.scene);

   const pk::Scene applied = pk::ApplyPrefabInstance(scene, registry, root, prefab.scene);
   const pk::Entity appliedRoot = pk::GetPrefabRoot(applied);
   CHECK(applied.Get<const pk::Id>(appliedRoot) == prefab.GetId(prefab.root));
   CHECK(rtm::vector_get_x(applied.Get<pk::Transform>(appliedRoot).Translation) == 0.0f);
   const pk::Entity appliedBulb = applied.FindEntity(prefab.GetId(prefab.bulb));
   REQUIRE_FALSE(appliedBulb.IsNull());
   CHECK(applied.Get<pk::Light>(appliedBulb).Intensity == 5.0f);
   const pk::Entity appliedMoth = FindChild(applied, appliedBulb, "Moth");
   REQUIRE_FALSE(appliedMoth.IsNull());
   CHECK_FALSE(applied.Has<pk::PrefabSource>(appliedMoth));

   // The instance now matches the prefab, and the other instance follows it.
   CHECK(scene.Get<pk::PrefabSource>(added).Entity == applied.Get<const pk::Id>(appliedMoth));
   pk::RecordPrefabOverrides(scene, registry, root, applied);
   CHECK(scene.Get<pk::PrefabInstance>(root).Overrides.empty());
   pk::UpdatePrefabInstance(scene, registry, other, applied);
   CHECK(scene.Get<pk::Light>(FindChild(scene, other, "Bulb")).Intensity == 5.0f);
   CHECK_FALSE(FindChild(scene, FindChild(scene, other, "Bulb"), "Moth").IsNull());
}


TEST_CASE("Reverting an override takes the prefab's value", "[Scene][Prefab]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   const LampPrefab prefab;
   pk::Scene scene(2);
   const pk::Entity root = pk::InstantiatePrefab(scene, registry, prefab.scene, s_PrefabId, {});
   const pk::Entity bulb = FindChild(scene, root, "Bulb");
   scene.Get<pk::Light>(bulb).Intensity = 5.0f;
   scene.Get<pk::Light>(bulb).Color = {0.0f, 1.0f, 0.0f};
   scene.Get<pk::Name>(bulb).Value = "Globe";

   pk::RevertPrefabOverride(scene, registry, root, prefab.scene, bulb, "Light", "intensity");
   CHECK(scene.Get<pk::Light>(bulb).Intensity == 100.0f);
   CHECK(scene.Get<pk::Light>(bulb).Color[0] == 0.0f);
   CHECK(scene.Get<pk::Name>(bulb).Value == "Globe");

   pk::RevertPrefabOverride(scene, registry, root, prefab.scene, bulb, "Light", "");
   CHECK(scene.Get<pk::Light>(bulb).Color == prefab.scene.Get<pk::Light>(prefab.bulb).Color);
   CHECK(scene.Get<pk::PrefabInstance>(root).Overrides.size() == 1);
}
