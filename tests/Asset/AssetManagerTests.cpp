#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetManager.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <thread>
#include <vector>

namespace pk = Pikzel;

namespace {

pk::MaterialAsset MakeMaterial(const std::string& name) {
   return {.name = name, .specularRoughness = 0.25f};
}

}


TEST_CASE("Assets load from compiled files in the background", "[asset][manager]") {
   const TemporaryDirectory directory("AssetManagerLoad");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));

   pk::AssetManager manager({.directory = directory.GetPath()});
   const pk::AssetHandle<pk::MaterialAsset> handle = manager.Load<pk::MaterialAsset>(id);
   CHECK(handle.GetId() == id);

   const pk::MaterialAsset& material = handle.Wait();
   CHECK(material.name == "Steel");
   CHECK(handle.IsReady());
   CHECK(handle.Get() == &material);
}


TEST_CASE("Requests for the same asset share one copy, which goes with the last handle", "[asset][manager]") {
   const TemporaryDirectory directory("AssetManagerShare");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));

   pk::AssetManager manager({.directory = directory.GetPath(), .loaderThreadCount = 4});

   // From several threads at once, to exercise the cache's locking.
   std::vector<pk::AssetHandle<pk::MaterialAsset>> handles(8);
   {
      std::vector<std::jthread> threads;
      for (auto& handle : handles) {
         threads.emplace_back([&] {
            handle = manager.Load<pk::MaterialAsset>(id);
         });
      }
   }
   const pk::MaterialAsset* first = &handles[0].Wait();
   for (const auto& handle : handles) {
      CHECK(&handle.Wait() == first);
   }

   // While any handle remains, the same copy is returned; a rewritten file is not reread.
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Copper"));
   {
      const auto again = manager.Load<pk::MaterialAsset>(id);
      CHECK(again.Wait().name == "Steel");
   }

   // Once every handle has gone, the asset is freed, and loading it again reads the file.
   handles.clear();
   const auto reloaded = manager.Load<pk::MaterialAsset>(id);
   CHECK(reloaded.Wait().name == "Copper");
}


TEST_CASE("Invalidating an asset makes the next load read it again", "[asset][manager]") {
   const TemporaryDirectory directory("AssetManagerInvalidate");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));

   pk::AssetManager manager({.directory = directory.GetPath()});
   const auto old = manager.Load<pk::MaterialAsset>(id);
   old.Wait();

   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Copper"));
   manager.Invalidate(id);
   const auto reloaded = manager.Load<pk::MaterialAsset>(id);
   CHECK(reloaded.Wait().name == "Copper");
   CHECK(old.Get()->name == "Steel");
}


TEST_CASE("Failed loads report why", "[asset][manager]") {
   const TemporaryDirectory directory("AssetManagerFail");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));
   pk::AssetManager manager({.directory = directory.GetPath()});

   SECTION("missing file") {
      const auto handle = manager.Load<pk::MaterialAsset>(pk::GenerateGuid());
      CHECK_THROWS_AS(handle.Wait(), std::runtime_error);
      CHECK(handle.IsFailed());
      CHECK(handle.Get() == nullptr);
      CHECK_FALSE(handle.GetError().empty());
   }
   SECTION("wrong type in the file") {
      const auto handle = manager.Load<pk::MeshAsset>(id);
      CHECK_THROWS_AS(handle.Wait(), std::runtime_error);
   }
   SECTION("wrong type while cached") {
      const auto material = manager.Load<pk::MaterialAsset>(id);
      material.Wait();
      const auto mesh = manager.Load<pk::MeshAsset>(id);
      CHECK(mesh.IsFailed());
      // The cached material is unaffected.
      CHECK(manager.Load<pk::MaterialAsset>(id).Get() == material.Get());
   }
}


TEST_CASE("Added assets need no files and stay until invalidated", "[asset][manager]") {
   pk::AssetManager manager({});
   const pk::AssetId id = pk::GenerateGuid();
   manager.Add(id, MakeMaterial("Imported"));

   const auto handle = manager.Load<pk::MaterialAsset>(id);
   CHECK(handle.IsReady());
   CHECK(handle.Get()->name == "Imported");

   // No directory, so anything not added fails.
   const auto missing = manager.Load<pk::MaterialAsset>(pk::GenerateGuid());
   CHECK_THROWS_AS(missing.Wait(), std::runtime_error);
}
