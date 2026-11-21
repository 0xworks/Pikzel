#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <future>
#include <stdexcept>
#include <thread>
#include <vector>

namespace pk = Pikzel;

namespace {

pk::MaterialAsset
MakeMaterial(const std::string& name) {
   return {.name = name, .specularRoughness = 0.25f};
}

}


TEST_CASE("Assets load from compiled files in the background", "[asset][manager][jobs]") {
   const TemporaryDirectory directory("AssetManagerLoad");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = directory.GetPath()}, backgroundJobs);
   const pk::AssetHandle<pk::MaterialAsset> handle = manager.Load<pk::MaterialAsset>(id);
   CHECK(handle.GetId() == id);

   const pk::MaterialAsset& material = handle.Wait();
   CHECK(material.name == "Steel");
   CHECK(handle.IsReady());
   CHECK(handle.Get() == &material);
}


TEST_CASE("Requests for the same asset share one copy, which goes with the last handle", "[asset][manager][jobs]") {
   const TemporaryDirectory directory("AssetManagerShare");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 4});
   pk::AssetManager manager({.directory = directory.GetPath()}, backgroundJobs);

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


TEST_CASE("Invalidating an asset makes the next load read it again", "[asset][manager][jobs]") {
   const TemporaryDirectory directory("AssetManagerInvalidate");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = directory.GetPath()}, backgroundJobs);
   const auto old = manager.Load<pk::MaterialAsset>(id);
   old.Wait();

   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Copper"));
   manager.Invalidate(id);
   const auto reloaded = manager.Load<pk::MaterialAsset>(id);
   CHECK(reloaded.Wait().name == "Copper");
   CHECK(old.Get()->name == "Steel");
}


TEST_CASE("Failed loads report why", "[asset][manager][jobs]") {
   const TemporaryDirectory directory("AssetManagerFail");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = directory.GetPath()}, backgroundJobs);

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
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({}, backgroundJobs);
   const pk::AssetId id = pk::GenerateGuid();
   manager.Add(id, MakeMaterial("Imported"));

   const auto handle = manager.Load<pk::MaterialAsset>(id);
   CHECK(handle.IsReady());
   CHECK(handle.Get()->name == "Imported");

   // No directory, so anything not added fails.
   const auto missing = manager.Load<pk::MaterialAsset>(pk::GenerateGuid());
   CHECK_THROWS_AS(missing.Wait(), std::runtime_error);
}


TEST_CASE("A manager destroyed with loads queued fails them rather than leaving them loading", "[asset][manager][jobs]") {
   const TemporaryDirectory directory("AssetManagerShutdown");
   std::vector<pk::AssetId> ids;
   for (int i = 0; i < 16; ++i) {
      ids.push_back(pk::GenerateGuid());
      pk::WriteAssetFile(directory.GetPath(), ids.back(), MakeMaterial("Steel"));
   }

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   // Keeps the pool's one worker busy, so that every load stays queued.
   std::atomic<bool> isBlocking = false;
   std::atomic<bool> isReleased = false;
   std::future<void> blocker = backgroundJobs.Async([&] {
      isBlocking = true;
      isBlocking.notify_one();
      isReleased.wait(false);
   });
   isBlocking.wait(false);

   std::vector<pk::AssetHandle<pk::MaterialAsset>> handles;
   {
      pk::AssetManager manager({.directory = directory.GetPath()}, backgroundJobs);
      for (const pk::AssetId id : ids) {
         handles.push_back(manager.Load<pk::MaterialAsset>(id));
      }
      // A load nobody wants any more is skipped, whatever happens to the manager.
      manager.Load<pk::MaterialAsset>(pk::GenerateGuid());
      CHECK(handles.front().GetStatus() == pk::AssetStatus::Loading);
   }

   // The handles outlive the manager, and none is left loading, so Wait cannot block.
   for (const auto& handle : handles) {
      CHECK(handle.IsFailed());
      CHECK(handle.GetError().contains("destroyed"));
      CHECK_THROWS_AS(handle.Wait(), std::runtime_error);
   }
   isReleased = true;
   isReleased.notify_one();
   blocker.get();
}


TEST_CASE("With a pool of no workers, assets load before Load returns", "[asset][manager]") {
   const TemporaryDirectory directory("AssetManagerInline");
   const pk::AssetId id = pk::GenerateGuid();
   pk::WriteAssetFile(directory.GetPath(), id, MakeMaterial("Steel"));

   pk::JobPool noWorkers;
   pk::AssetManager manager({.directory = directory.GetPath()}, noWorkers);
   const auto handle = manager.Load<pk::MaterialAsset>(id);
   CHECK(handle.IsReady());
   CHECK(handle.Get()->name == "Steel");
   CHECK(manager.Load<pk::MaterialAsset>(pk::GenerateGuid()).IsFailed());
}
