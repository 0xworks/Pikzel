#include "PikzelAssetPipeline/AssetDatabase.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/AssetReferences.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelAssetPipeline/SceneDependencies.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr pk::AssetId s_Mesh = {.High = 1, .Low = 1};
constexpr pk::AssetId s_Material = {.High = 2, .Low = 2};
constexpr pk::AssetId s_Graph = {.High = 3, .Low = 3};
constexpr pk::AssetId s_Clip = {.High = 4, .Low = 4};


pk::ComponentRegistry
CreateRegistry() {
   pk::ComponentRegistry registry;
   pk::RegisterSceneComponents(registry);
   return registry;
}


// Two mesh instances of one mesh, one with a material override in its list of them, and an
// Animator naming a graph, a clip, and the same clip again for one of the graph's clip inputs.
pk::Scene
CreateScene() {
   pk::Scene scene;
   scene.Add<pk::MeshInstance>(scene.CreateEntity("Crate"), pk::MeshInstance{.Mesh = s_Mesh, .Materials = {{}, {.Material = s_Material}}});
   scene.Add<pk::MeshInstance>(scene.CreateEntity("Crate (1)"), pk::MeshInstance{.Mesh = s_Mesh});
   pk::Animator animator;
   animator.Graph = s_Graph;
   animator.Clip = s_Clip;
   animator.ClipInputs["Walk"] = s_Clip;
   scene.Add<pk::Animator>(scene.CreateEntity("Robot"), animator);
   scene.CreateEntity("Empty");
   return scene;
}


void
WriteText(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   std::ofstream(path, std::ios::binary) << text;
}


const pk::AssetSource*
FindScene(const pk::AssetDatabase& database) {
   const auto source = std::ranges::find(database.GetSources(), pk::AssetImporter::Scene, &pk::AssetSource::importer);
   return source != database.GetSources().end() ? &*source : nullptr;
}

}


TEST_CASE("A scene's asset references are its asset fields, sorted and without duplicates", "[scene][asset]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   const pk::Scene scene = CreateScene();
   // Null ids (the first submesh's override, and the empty entity's lack of anything) are not
   // references; repeated ones are listed once.
   CHECK(pk::ListAssetReferences(scene, registry) == std::vector<pk::AssetId>{s_Mesh, s_Material, s_Graph, s_Clip});
   CHECK(pk::ListAssetReferences(pk::Scene(), registry).empty());
}


TEST_CASE("The scene dependency reader reads a scene file's text, and rejects one it cannot read", "[scene][asset]") {
   const pk::ComponentRegistry registry = CreateRegistry();
   const pk::SceneDependencyReader read = pk::MakeSceneDependencyReader(registry);
   CHECK(read(pk::SerializeScene(CreateScene(), registry, {})) == std::vector<pk::AssetId>{s_Mesh, s_Material, s_Graph, s_Clip});
   CHECK_THROWS_AS(read("{ not a scene"), std::runtime_error);
}


TEST_CASE("Scene files compile into scene assets that list their dependencies", "[scene][asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TemporaryDirectory directory("DatabaseScene");
   const std::filesystem::path project = directory.GetPath();
   const pk::ComponentRegistry registry = CreateRegistry();
   const std::string text = pk::SerializeScene(CreateScene(), registry, {});
   WriteText(project / "Assets" / "Scenes" / "Level.pkscene", text);
   const std::filesystem::path scenePath = std::filesystem::path("Scenes") / "Level.pkscene";

   pk::AssetId sceneId;
   {
      pk::AssetDatabase database(project, pk::MakeSceneDependencyReader(registry));
      database.Refresh();
      REQUIRE(FindScene(database) != nullptr);
      CHECK(std::filesystem::exists(project / "Assets" / "Scenes" / "Level.pkscene.meta"));
      CHECK(database.FindSource(scenePath) == FindScene(database));
      sceneId = FindScene(database)->id;
      CHECK(database.ReadOrCreateSourceId(scenePath) == sceneId);

      database.CompileStale(jobs);
      const pk::AssetSource& source = *FindScene(database);
      CHECK(source.state == pk::AssetSourceState::Compiled);
      REQUIRE(source.assets.size() == 1);
      CHECK(source.assets[0].id == sceneId);
      CHECK(source.assets[0].type == pk::AssetType::Scene);
      CHECK(source.dependencies == std::vector<pk::AssetId>{s_Mesh, s_Material, s_Graph, s_Clip});

      // What uses an asset is any source listing it, whether or not the asset exists.
      REQUIRE(database.FindDependents(s_Clip).size() == 1);
      CHECK(database.FindDependents(s_Clip).front() == &source);
      CHECK(database.FindDependents({.High = 9, .Low = 9}).empty());

      pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
      pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
      const pk::AssetHandle<pk::SceneAsset> handle = manager.Load<pk::SceneAsset>(sceneId);
      const pk::SceneAsset& asset = handle.Wait();
      CHECK(asset.name == "Level");
      CHECK(asset.text == text);
      CHECK(asset.dependencies == source.dependencies);
      CHECK(pk::DeserializeScene(asset.text, registry, {}).GetEntityCount() == 4);
   }

   // The dependencies are kept in the import record, so a database opened later knows them
   // without compiling the scene again; one with no reader cannot compile scenes, but can still
   // read what was compiled.
   {
      pk::AssetDatabase database(project);
      database.Refresh();
      const pk::AssetSource* source = FindScene(database);
      REQUIRE(source != nullptr);
      CHECK(source->state == pk::AssetSourceState::Compiled);
      CHECK(source->id == sceneId);
      CHECK(source->dependencies == std::vector<pk::AssetId>{s_Mesh, s_Material, s_Graph, s_Clip});

      database.CompileAll(jobs);
      CHECK(FindScene(database)->state == pk::AssetSourceState::Failed);
      CHECK(FindScene(database)->error.contains("components"));
      // The last good compile is kept, dependencies and all.
      CHECK(FindScene(database)->dependencies.size() == 4);
   }

   // A scene that cannot be read fails to compile, with the reader's error.
   {
      WriteText(project / "Assets" / "Scenes" / "Level.pkscene", R"({"format": "Pikzel Scene", "version": 1, "entities": [{"id": "nonsense"}]})");
      pk::AssetDatabase database(project, pk::MakeSceneDependencyReader(registry));
      database.Refresh();
      database.CompileStale(jobs);
      CHECK(FindScene(database)->state == pk::AssetSourceState::Failed);
      CHECK_FALSE(FindScene(database)->error.empty());
   }
}


TEST_CASE("A scene saved since the last refresh is given its id at once, and keeps it", "[scene][asset][database]") {
   pk::JobPool jobs;
   const TemporaryDirectory directory("DatabaseSceneId");
   const std::filesystem::path project = directory.GetPath();
   const pk::ComponentRegistry registry = CreateRegistry();
   std::filesystem::create_directories(project / "Assets");
   pk::AssetDatabase database(project, pk::MakeSceneDependencyReader(registry));
   database.Refresh();

   const std::filesystem::path scenePath = project / "Assets" / "Main.pkscene";
   pk::SaveScene(CreateScene(), registry, scenePath);
   CHECK(database.FindSource(std::filesystem::path("Main.pkscene")) == nullptr);
   const pk::AssetId id = database.ReadOrCreateSourceId(scenePath);
   CHECK_FALSE(id.IsNull());
   CHECK(database.ReadOrCreateSourceId("Main.pkscene") == id);

   database.Refresh();
   REQUIRE(FindScene(database) != nullptr);
   CHECK(FindScene(database)->id == id);

   // Only sources in the Assets folder have ids.
   CHECK_THROWS_AS(database.ReadOrCreateSourceId(project / "Elsewhere.pkscene"), std::runtime_error);
   CHECK_THROWS_AS(database.ReadOrCreateSourceId(project / "Assets" / "Notes.txt"), std::runtime_error);
}


TEST_CASE("Prefab files compile into prefab assets, and must have one root", "[scene][asset][database][prefab]") {
   pk::JobPool jobs;
   const TemporaryDirectory directory("DatabasePrefab");
   const std::filesystem::path project = directory.GetPath();
   const pk::ComponentRegistry registry = CreateRegistry();

   pk::Scene crate;
   const pk::Entity root = crate.CreateEntity("Crate");
   crate.Add<pk::MeshInstance>(crate.CreateEntity("Body", root), pk::MeshInstance{.Mesh = s_Mesh});
   const std::string text = pk::SerializeScene(crate, registry, {});
   WriteText(project / "Assets" / "Crate.pkprefab", text);
   // A scene file of several roots is not a prefab.
   WriteText(project / "Assets" / "Broken.pkprefab", pk::SerializeScene(CreateScene(), registry, {}));

   pk::AssetDatabase database(project, pk::MakeSceneDependencyReader(registry));
   database.Refresh();
   database.CompileStale(jobs);
   const pk::AssetSource* source = database.FindSource(std::filesystem::path("Crate.pkprefab"));
   REQUIRE(source != nullptr);
   CHECK(source->importer == pk::AssetImporter::Prefab);
   CHECK(source->state == pk::AssetSourceState::Compiled);
   REQUIRE(source->assets.size() == 1);
   CHECK(source->assets[0].type == pk::AssetType::Prefab);
   CHECK(source->dependencies == std::vector<pk::AssetId>{s_Mesh});

   const pk::AssetSource* broken = database.FindSource(std::filesystem::path("Broken.pkprefab"));
   REQUIRE(broken != nullptr);
   CHECK(broken->state == pk::AssetSourceState::Failed);
   CHECK(broken->error.find("exactly one root") != std::string::npos);

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const pk::AssetHandle<pk::PrefabAsset> handle = manager.Load<pk::PrefabAsset>(source->id);
   CHECK(handle.Wait().text == text);
   CHECK(handle.Wait().name == "Crate");
}
