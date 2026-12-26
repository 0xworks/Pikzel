#include "Editor/EditorTestUtils.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Prefab.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/PrefabEdits.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace pk = Pikzel;

namespace {

// A scene with a lamp made into a prefab, as the user makes one, and a second instance of it.
struct LampScene {
   EditorFixture editor;
   pk::Entity first;
   pk::Entity second;
   pk::AssetId prefab;
   std::filesystem::path file;

   LampScene() {
      first = editor.scene.CreateEntity("Lamp");
      const pk::Entity bulb = editor.scene.CreateEntity("Bulb", first);
      editor.scene.Add<pk::Light>(bulb, pk::Light{.Intensity = 100.0f, .Range = 10.0f});
      prefab = pk::CreatePrefabFromEntity(editor.context, first).id;
      second = pk::InstantiatePrefabAsset(editor.context, prefab, {});
      REQUIRE_FALSE(second.IsNull());
      // Finds the prefab's source.
      editor.database.Refresh();
      file = editor.database.GetAssetsDirectory() / "Prefabs" / "Lamp.pkprefab";
   }

   pk::Light& GetLight(const pk::Entity lamp) {
      return editor.scene.Get<pk::Light>(editor.GetChildren(lamp).at(0));
   }

   // The prefab's file with another range, as another program would leave it.
   pk::Scene MakeEditedPrefab(const float range) const {
      pk::Scene edited = pk::LoadScene(file, editor.components);
      edited.Each<pk::Light>([&](pk::Entity, pk::Light& light) {
         light.Range = range;
      });
      return edited;
   }

   // Puts prefab where the asset manager finds it, as compiling its file does.
   void Compile(const pk::Scene& edited) {
      pk::WriteAssetFile(editor.database.GetCompiledDirectory(), prefab, pk::PrefabAsset{.name = "Lamp", .text = pk::SerializeScene(edited, editor.components, {})});
      editor.assets.Invalidate(prefab);
   }
};

}


TEST_CASE("Creating a prefab writes its file and makes the entity an instance, as one step", "[Editor][PrefabEdits][Prefab]") {
   EditorFixture editor;
   const pk::Entity lamp = editor.scene.CreateEntity("Lamp: Desk");
   editor.scene.CreateEntity("Bulb", lamp);
   const std::string before = editor.GetState();

   const pk::CreatedPrefab created = pk::CreatePrefabFromEntity(editor.context, lamp);
   // The name is one that every platform's file system can hold.
   CHECK(created.name == "Lamp_ Desk");
   CHECK(created.unpackedInstanceCount == 0);
   CHECK(editor.scene.Get<pk::PrefabInstance>(lamp).Prefab == created.id);
   const std::filesystem::path directory = editor.database.GetAssetsDirectory() / "Prefabs";
   CHECK(editor.database.ReadOrCreateSourceId(directory / "Lamp_ Desk.pkprefab") == created.id);
   CHECK(pk::LoadScene(directory / "Lamp_ Desk.pkprefab", editor.components).GetEntityCount() == 2);
   // Held already, so that nothing has to be compiled before the instance can be compared with it.
   CHECK(editor.prefabs.Contains(created.id));

   const std::string after = editor.GetState();
   editor.Undo();
   CHECK(editor.GetState() == before);
   CHECK_FALSE(editor.history.CanUndo());
   editor.Redo();
   CHECK(editor.GetState() == after);
}


TEST_CASE("Creating a prefab never replaces another, and says which instances it unpacked", "[Editor][PrefabEdits][Prefab]") {
   LampScene lamps;
   EditorFixture& editor = lamps.editor;
   const std::string original = pk::SerializeScene(pk::LoadScene(lamps.file, editor.components), editor.components, {});
   const pk::Entity outer = editor.scene.CreateEntity("Lamp");
   pk::InstantiatePrefabAsset(editor.context, lamps.prefab, outer);

   const pk::CreatedPrefab created = pk::CreatePrefabFromEntity(editor.context, outer);
   CHECK(created.id != lamps.prefab);
   CHECK(created.unpackedInstanceCount == 1);
   CHECK(std::filesystem::exists(editor.database.GetAssetsDirectory() / "Prefabs" / "Lamp 2.pkprefab"));
   CHECK(pk::SerializeScene(pk::LoadScene(lamps.file, editor.components), editor.components, {}) == original);
}


TEST_CASE("Instances follow a prefab compiled again, keeping what they changed, as one step", "[Editor][PrefabEdits][Prefab]") {
   LampScene lamps;
   EditorFixture& editor = lamps.editor;
   // Changed as a widget changes it, with nothing noting that it is an override.
   lamps.GetLight(lamps.second).Intensity = 50.0f;
   const std::string before = editor.GetState();

   lamps.Compile(lamps.MakeEditedPrefab(20.0f));
   const pk::PrefabUpdateCounts counts = pk::UpdateChangedPrefabInstances(editor.context, std::array{lamps.prefab});
   CHECK(counts.updatedCount == 2);
   CHECK(counts.failedCount == 0);
   CHECK(lamps.GetLight(lamps.first).Range == 20.0f);
   CHECK(lamps.GetLight(lamps.first).Intensity == 100.0f);
   CHECK(lamps.GetLight(lamps.second).Range == 20.0f);
   CHECK(lamps.GetLight(lamps.second).Intensity == 50.0f);

   const std::string after = editor.GetState();
   editor.Undo();
   CHECK(editor.GetState() == before);
   editor.Redo();
   CHECK(editor.GetState() == after);
}


TEST_CASE("A prefab that nothing in the scene follows is forgotten when it is compiled again", "[Editor][PrefabEdits][Prefab]") {
   LampScene lamps;
   EditorFixture& editor = lamps.editor;
   pk::DeleteEntities(editor.context, std::array{lamps.first, lamps.second});
   const std::string before = editor.GetState();
   REQUIRE(editor.prefabs.Contains(lamps.prefab));

   const pk::PrefabUpdateCounts counts = pk::UpdateChangedPrefabInstances(editor.context, std::array{lamps.prefab});
   CHECK(counts.updatedCount == 0);
   CHECK(editor.GetState() == before);
   // The version held is out of date, so the next instance made must not come from it.
   CHECK_FALSE(editor.prefabs.Contains(lamps.prefab));
   // No step was recorded: the last is still the one that deleted them.
   editor.Undo();
   CHECK(pk::FindPrefabInstances(editor.scene).size() == 2);
}


TEST_CASE("A scene saved before its prefab changed is brought up to date as it is loaded", "[Editor][PrefabEdits][Prefab]") {
   LampScene lamps;
   EditorFixture& editor = lamps.editor;
   lamps.GetLight(lamps.second).Intensity = 50.0f;
   // As saving does. Without it, the scene's file would not say what the second lamp changed.
   CHECK(pk::RecordAllPrefabOverrides(editor.context) == 0);
   const std::string saved = editor.GetState();
   CHECK(editor.scene.Get<pk::PrefabInstance>(lamps.first).Overrides.empty());
   CHECK(editor.scene.Get<pk::PrefabInstance>(lamps.second).Overrides.size() == 1);

   lamps.Compile(lamps.MakeEditedPrefab(20.0f));
   editor.prefabs.Clear();
   pk::Scene loaded = pk::DeserializeScene(saved, editor.components, {});
   pk::UpdateLoadedPrefabInstances(editor.context, loaded);

   float intensities = 0.0f;
   loaded.Each<pk::Light>([&](pk::Entity, const pk::Light& light) {
      CHECK(light.Range == 20.0f);
      intensities += light.Intensity;
   });
   CHECK(intensities == 150.0f);
   // The open scene is not the one that was loaded.
   CHECK(editor.GetState() == saved);
}


TEST_CASE("Applying an instance changes the prefab's file and the other instances, as one step", "[Editor][PrefabEdits][Prefab]") {
   LampScene lamps;
   EditorFixture& editor = lamps.editor;
   lamps.GetLight(lamps.first).Range = 30.0f;
   lamps.GetLight(lamps.second).Intensity = 50.0f;
   const std::string before = editor.GetState();

   const pk::PrefabApplyResult result = pk::ApplyInstanceToPrefab(editor.context, lamps.first);
   CHECK(result.isApplied);
   CHECK(result.failedCount == 0);
   CHECK(lamps.GetLight(lamps.second).Range == 30.0f);
   // The second lamp keeps its own change, which does not reach the prefab.
   CHECK(lamps.GetLight(lamps.second).Intensity == 50.0f);
   const auto checkFile = [&] {
      pk::Scene prefab = pk::LoadScene(lamps.file, editor.components);
      prefab.Each<pk::Light>([](pk::Entity, const pk::Light& light) {
         CHECK(light.Range == 30.0f);
         CHECK(light.Intensity == 100.0f);
      });
   };
   checkFile();

   const std::string after = editor.GetState();
   editor.Undo();
   CHECK(editor.GetState() == before);
   // Only the scene is put back.
   checkFile();
   editor.Redo();
   CHECK(editor.GetState() == after);
}


TEST_CASE("Applying an instance never replaces a prefab's file that something else changed", "[Editor][PrefabEdits][Prefab]") {
   LampScene lamps;
   EditorFixture& editor = lamps.editor;
   lamps.GetLight(lamps.first).Intensity = 75.0f;
   const std::string before = editor.GetState();
   const pk::Scene edited = lamps.MakeEditedPrefab(20.0f);
   pk::SaveScene(edited, editor.components, lamps.file);

   CHECK_FALSE(pk::ApplyInstanceToPrefab(editor.context, lamps.first).isApplied);
   CHECK(editor.GetState() == before);
   CHECK(pk::SerializeScene(pk::LoadScene(lamps.file, editor.components), editor.components, {}) == pk::SerializeScene(edited, editor.components, {}));

   // Once the instance follows the new version, it can be applied, and both changes are kept.
   lamps.Compile(edited);
   pk::UpdateChangedPrefabInstances(editor.context, std::array{lamps.prefab});
   CHECK(pk::ApplyInstanceToPrefab(editor.context, lamps.first).isApplied);
   CHECK(lamps.GetLight(lamps.second).Range == 20.0f);
   CHECK(lamps.GetLight(lamps.second).Intensity == 75.0f);
}


TEST_CASE("An instance whose prefab has gone, or cannot be read, is not applied", "[Editor][PrefabEdits][Prefab]") {
   LampScene lamps;
   EditorFixture& editor = lamps.editor;
   lamps.GetLight(lamps.first).Range = 30.0f;
   const std::string before = editor.GetState();

   SECTION("gone") {
      std::filesystem::remove(lamps.file);
      editor.database.Refresh();
   }
   SECTION("unreadable") {
      std::filesystem::resize_file(lamps.file, 10);
   }
   CHECK_THROWS_AS(pk::ApplyInstanceToPrefab(editor.context, lamps.first), std::runtime_error);
   CHECK(editor.GetState() == before);
}
