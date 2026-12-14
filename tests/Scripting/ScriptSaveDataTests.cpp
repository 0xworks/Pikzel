#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Pikzel.SaveData: scripts' saves, as JSON files in the directory the host is given (see "Saving
// data" in docs/Scripting.md). The scripts are in TestScripts/SaveTestScripts.cs.

using namespace Pikzel;
using Catch::Matchers::Equals;

namespace {

std::filesystem::path
GetTestScriptsPath() {
   return Filesystem::GetExecutableDirectory() / "TestScripts" / "TestScripts.dll";
}


// A world playing the test scripts, saving to saveDirectory (none if empty).
struct SaveFixture {
   ScriptHost host;
   TemporaryDirectory assetDirectory{"ScriptSaveDataTestAssets"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = assetDirectory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, {}};

   explicit SaveFixture(const std::filesystem::path& saveDirectory) {
      REQUIRE(host.LoadGameAssembly(GetTestScriptsPath()));
      REQUIRE(host.SetSaveDirectory(saveDirectory));
      world.AddGameplaySystem(std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets));
   }

   void Run(const std::string& className) {
      const Entity entity = world.GetScene().CreateEntity(className);
      world.GetScene().Add<Script>(entity, Script{.ClassName = className});
      world.Update({}, 1.0f / 60.0f);
   }
};


std::string
ReadText(const std::filesystem::path& path) {
   std::ifstream file(path, std::ios::binary);
   return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

}


TEST_CASE("Scripts save values as JSON files, and read them back", "[Scripting][SaveData]") {
   const TemporaryDirectory directory("ScriptSaveDataTests");
   // Not made yet: the first save makes it.
   const std::filesystem::path saves = directory.GetPath() / "Saves";
   {
      SaveFixture fixture(saves);
      const LogCapture capture;
      fixture.Run("Tests.SaveRoundTripScript");
      CHECK_THAT(capture.GetMessages("Save "), Equals(std::vector<std::string>{
                                                  "Save written=True exists=True",
                                                  "Save loaded level=3 best=41.5 unlocked=Route1,Route2 route1=41.5",
                                                  "Save settings written=True",
                                                  "Save settings volume=0.25 fullscreen=True",
                                                  "Save deleted=True exists=False missing=False",
                                               }));
      CHECK_FALSE(capture.Contains("error"));
   }

   // One file a save, named after it, with nothing left over from writing it.
   CHECK(std::filesystem::is_regular_file(saves / "Progress.json"));
   CHECK_FALSE(std::filesystem::exists(saves / "Settings.json"));
   CHECK_FALSE(std::filesystem::exists(saves / "Progress.json.tmp"));
   const std::string text = ReadText(saves / "Progress.json");
   CHECK(text.find("\"Level\": 3") != std::string::npos);

   // A later run of the game, with a new host, finds it.
   {
      SaveFixture fixture(saves);
      const LogCapture capture;
      fixture.Run("Tests.SaveLoadScript");
      CHECK_THAT(capture.GetMessages("Save "), Equals(std::vector<std::string>{"Save found level=3"}));
   }
}


TEST_CASE("A save that cannot be read is ignored and kept", "[Scripting][SaveData]") {
   const TemporaryDirectory directory("ScriptSaveDataTests");
   const std::string corrupt = "{ \"Level\": ";
   {
      std::ofstream file(directory.GetPath() / "Progress.json", std::ios::binary);
      file << corrupt;
   }
   SaveFixture fixture(directory.GetPath());
   const LogCapture capture;
   fixture.Run("Tests.SaveLoadScript");
   CHECK_THAT(capture.GetMessages("Save not"), Equals(std::vector<std::string>{"Save not found"}));
   CHECK(capture.Contains("could not be read as a SaveProgress"));
   CHECK(ReadText(directory.GetPath() / "Progress.json") == corrupt);
}


TEST_CASE("Save names that could reach outside the save directory are refused", "[Scripting][SaveData]") {
   const TemporaryDirectory directory("ScriptSaveDataTests");
   SaveFixture fixture(directory.GetPath() / "Saves");
   const LogCapture capture;
   fixture.Run("Tests.SaveBadNameScript");
   CHECK_THAT(capture.GetMessages("Save bad name"), Equals(std::vector<std::string>(6, "Save bad name refused")));
   CHECK_FALSE(std::filesystem::exists(directory.GetPath() / "Saves"));
   CHECK_FALSE(std::filesystem::exists(directory.GetPath() / "Escape.json"));
}


TEST_CASE("Saving is refused, and logged, when the host has no save directory", "[Scripting][SaveData]") {
   SaveFixture fixture({});
   const LogCapture capture;
   fixture.Run("Tests.SaveNoDirectoryScript");
   CHECK_THAT(capture.GetMessages("Save directory"), Equals(std::vector<std::string>{"Save directory=none written=False"}));
   CHECK(capture.Contains("there is no save directory"));
}
