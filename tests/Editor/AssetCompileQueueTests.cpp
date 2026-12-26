#include "Pikzel/Core/JobPool.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/AssetCompileQueue.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

// A project with two sources, already compiled, and a queue for it. The pool has no workers, so a
// compile's imports run as it starts, and it only waits to be finished.
struct QueueFixture {
   TemporaryDirectory directory{"AssetCompileQueue"};
   pk::JobPool jobs;
   pk::AssetDatabase database{MakeProject(directory)};
   pk::AssetCompileQueue queue{database, jobs};

   QueueFixture() {
      database.Refresh();
      REQUIRE(database.GetSources().size() == 2);
      REQUIRE(database.CompileStale(jobs).compiledCount == 2);
   }

   std::filesystem::path GetPath(const std::string_view name) const {
      return database.GetAssetsDirectory() / name;
   }

   pk::AssetId GetId(const std::string_view name) const {
      const pk::AssetSource* source = database.FindSource(std::filesystem::path(name));
      REQUIRE(source != nullptr);
      return source->id;
   }

   // Changes a source, as another program would.
   void Touch(const std::string_view name) const {
      std::filesystem::last_write_time(GetPath(name), std::filesystem::last_write_time(GetPath(name)) + std::chrono::seconds(5));
   }

   // A 2x1 Radiance HDR panorama, uncompressed.
   static void WritePanorama(const std::filesystem::path& path) {
      std::string file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
      for (const int value : {128, 64, 32, 129, 192, 128, 64, 131}) {
         file.push_back(static_cast<char>(value));
      }
      std::ofstream(path, std::ios::binary) << file;
   }

private:
   static std::filesystem::path MakeProject(const TemporaryDirectory& directory) {
      const std::filesystem::path assets = directory.GetPath() / "Assets";
      std::filesystem::create_directories(assets);
      WritePanorama(assets / "Day.hdr");
      WritePanorama(assets / "Night.hdr");
      return directory.GetPath();
   }
};

}


TEST_CASE("Compiles asked for while one runs are merged into the next", "[Editor][AssetCompileQueue]") {
   QueueFixture fixture;
   pk::AssetCompileQueue& queue = fixture.queue;
   const pk::AssetId day = fixture.GetId("Day.hdr");
   CHECK(queue.IsIdle());
   CHECK_FALSE(queue.Finish().result);

   // By id, a source is compiled whether or not it changed.
   queue.RequestCompile(std::array{day});
   CHECK_FALSE(queue.IsIdle());
   CHECK(queue.StartNext().empty());
   CHECK(fixture.database.IsCompiling(day));

   fixture.Touch("Night.hdr");
   queue.RequestRefresh();
   queue.RequestCompile(std::array{day});
   queue.RequestCompile(std::array{day});
   // Nothing starts, and nothing asked for is forgotten, until the running compile is finished.
   CHECK(queue.StartNext().empty());
   CHECK(queue.IsRefreshQueued());

   const pk::FinishedAssetCompile first = queue.Finish();
   REQUIRE(first.result);
   CHECK(first.result->compiledCount == 1);
   CHECK(queue.StartNext().empty());
   CHECK_FALSE(queue.IsRefreshQueued());
   CHECK_FALSE(queue.IsIdle());
   const pk::FinishedAssetCompile second = queue.Finish();
   REQUIRE(second.result);
   CHECK(second.result->compiledCount == 2);
   CHECK(queue.IsIdle());
}


TEST_CASE("A refresh that finds nothing changed starts no compile", "[Editor][AssetCompileQueue]") {
   QueueFixture fixture;
   fixture.queue.RequestRefresh();
   CHECK(fixture.queue.StartNext().empty());
   CHECK(fixture.queue.IsIdle());
   CHECK_FALSE(fixture.queue.Finish().result);
}


TEST_CASE("A compile is known to be of changes made outside the editor", "[Editor][AssetCompileQueue]") {
   QueueFixture fixture;
   pk::AssetCompileQueue& queue = fixture.queue;

   fixture.Touch("Day.hdr");
   queue.RequestOutsideRefresh();
   queue.StartNext();
   // Asked for from the editor while that one runs, so only the next is the editor's own.
   queue.RequestCompile(std::array{fixture.GetId("Night.hdr")});
   const pk::FinishedAssetCompile outside = queue.Finish();
   REQUIRE(outside.result);
   CHECK(outside.isOutsideChange);

   queue.StartNext();
   const pk::FinishedAssetCompile own = queue.Finish();
   REQUIRE(own.result);
   CHECK_FALSE(own.isOutsideChange);
}


TEST_CASE("A refresh that fails still compiles what was asked for, and is not tried again by itself", "[Editor][AssetCompileQueue]") {
   QueueFixture fixture;
   pk::AssetCompileQueue& queue = fixture.queue;
   const pk::AssetId day = fixture.GetId("Day.hdr");

   // With no Assets folder there is nothing to scan.
   const std::filesystem::path hidden = fixture.directory.GetPath() / "Hidden";
   std::filesystem::rename(fixture.database.GetAssetsDirectory(), hidden);
   queue.RequestRefresh();
   queue.RequestCompile(std::array{day});
   const std::vector<pk::AssetProblem> problems = queue.StartNext();
   std::filesystem::rename(hidden, fixture.database.GetAssetsDirectory());

   REQUIRE(problems.size() == 1);
   CHECK(problems.front().isWorthShowing);
   CHECK(fixture.database.IsCompiling(day));
   CHECK_FALSE(queue.IsRefreshQueued());
   queue.Finish();
   CHECK(queue.StartNext().empty());
   CHECK(queue.IsIdle());
}


TEST_CASE("While a problem lasts, regaining the focus does not show it again", "[Editor][AssetCompileQueue]") {
   QueueFixture fixture;
   pk::AssetCompileQueue& queue = fixture.queue;
   // A folder in the way of the temporary file a .meta is written through.
   const std::filesystem::path blocker = fixture.GetPath("New.hdr.meta.tmp");
   fixture.WritePanorama(fixture.GetPath("New.hdr"));
   std::filesystem::create_directories(blocker);

   // As the project opens.
   const std::optional<pk::AssetProblem> opening = queue.RefreshNow();
   REQUIRE(opening);
   CHECK(opening->isWorthShowing);

   // Returned all the same, as a game packaged now would be out of date.
   queue.RequestOutsideRefresh();
   const std::vector<pk::AssetProblem> repeated = queue.StartNext();
   REQUIRE(repeated.size() == 1);
   CHECK(repeated.front().message == opening->message);
   CHECK_FALSE(repeated.front().isWorthShowing);

   // Something the user did is told why it had no effect, however often.
   queue.RequestRefresh();
   const std::vector<pk::AssetProblem> asked = queue.StartNext();
   REQUIRE(asked.size() == 1);
   CHECK(asked.front().isWorthShowing);

   // Solved, and then back again, it is news.
   std::filesystem::remove(blocker);
   queue.RequestOutsideRefresh();
   CHECK(queue.StartNext().empty());
   const pk::FinishedAssetCompile finished = queue.Finish();
   REQUIRE(finished.result);
   CHECK(finished.result->compiledCount == 1);
   std::filesystem::remove(fixture.GetPath("New.hdr.meta"));
   std::filesystem::create_directories(blocker);
   queue.RequestOutsideRefresh();
   const std::vector<pk::AssetProblem> again = queue.StartNext();
   REQUIRE(again.size() == 1);
   CHECK(again.front().isWorthShowing);
}
