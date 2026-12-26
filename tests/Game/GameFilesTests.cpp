#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Game/GameFiles.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

void
WriteText(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   pk::Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
}

}


TEST_CASE("A project's game files are where the editor and tools put them", "[game][files]") {
   const TemporaryDirectory directory("GameFilesProject");
   const std::filesystem::path project = directory.GetPath() / "My Game";
   WriteText(project / "Project.json", "{}");

   // Named with a trailing separator, as a shell's completion leaves it.
   const pk::GameFiles files = pk::FindGameFiles(project / "");
   CHECK(files.name == "My Game");
   CHECK(files.settingsDirectory == project);
   CHECK(files.assetsDirectory == project / "Library" / "Assets");
   CHECK(files.assetPack.empty());
   CHECK(files.scriptAssembly.empty());
   // A project's saves stay with it, apart from a packaged copy's.
   CHECK(files.saveDirectory == project / "Library" / "Saves");
}


TEST_CASE("A project whose scripts have not been built has no game files", "[game][files]") {
   const TemporaryDirectory directory("GameFilesUnbuilt");
   const std::filesystem::path project = directory.GetPath() / "Unbuilt";
   WriteText(project / "Project.json", "{}");
   WriteText(project / "Scripts" / "Unbuilt.csproj", "<Project />");

   CHECK_THROWS_AS(pk::FindGameFiles(project), std::runtime_error);

   WriteText(project / "Library" / "Scripts" / "bin" / "Debug" / "Unbuilt.dll", "built");
   CHECK(pk::FindGameFiles(project).scriptAssembly == project / "Library" / "Scripts" / "bin" / "Debug" / "Unbuilt.dll");
}


TEST_CASE("A folder that is missing, or holds no game, says so", "[game][files]") {
   const TemporaryDirectory directory("GameFilesMissing");
   const std::filesystem::path root = directory.GetPath();
   CHECK_THROWS_WITH(pk::FindGameFiles(root / "Nowhere"), Catch::Matchers::ContainsSubstring("does not exist"));
   WriteText(root / "File.txt", "text");
   CHECK_THROWS_WITH(pk::FindGameFiles(root / "File.txt"), Catch::Matchers::ContainsSubstring("is a file"));
   std::filesystem::create_directories(root / "Empty");
   CHECK_THROWS_WITH(pk::FindGameFiles(root / "Empty"), Catch::Matchers::ContainsSubstring("not a project or a packaged game"));
}


TEST_CASE("A packaged game's files are found through its manifest", "[game][files]") {
   const TemporaryDirectory directory("GameFilesPackaged");
   const std::filesystem::path game = directory.GetPath() / "Game";
   WriteText(game / pk::AssetPackFileName, "pack");
   WriteText(game / "Scripts" / "GameScripts.dll", "built");
   pk::SaveGameManifest(game, {.name = "Courier", .scriptAssembly = "Scripts/GameScripts.dll"});

   const pk::GameManifest manifest = pk::LoadGameManifest(game);
   CHECK(manifest.name == "Courier");
   CHECK(manifest.scriptAssembly == std::filesystem::path("Scripts/GameScripts.dll"));

   const pk::GameFiles files = pk::FindGameFiles(game);
   CHECK(files.name == "Courier");
   CHECK(files.settingsDirectory == game);
   CHECK(files.assetsDirectory.empty());
   CHECK(files.assetPack == game / "Assets.pak");
   CHECK(files.scriptAssembly == game / "Scripts" / "GameScripts.dll");
   // In the player's own data folder, beside its log, under the game's name: not in the package,
   // which may not be writable, and is replaced when the game is updated.
   CHECK(files.saveDirectory == pk::Filesystem::GetUserDataDirectory() / "Courier" / "Saves");

   SECTION("without scripts") {
      pk::SaveGameManifest(game, {.name = "Courier"});
      CHECK(pk::LoadGameManifest(game).scriptAssembly.empty());
      CHECK(pk::FindGameFiles(game).scriptAssembly.empty());
   }

   SECTION("missing its scripts") {
      std::filesystem::remove(game / "Scripts" / "GameScripts.dll");
      CHECK_THROWS_AS(pk::FindGameFiles(game), std::runtime_error);
   }

   SECTION("missing its assets") {
      std::filesystem::remove(game / pk::AssetPackFileName);
      CHECK_THROWS_AS(pk::FindGameFiles(game), std::runtime_error);
   }
}


TEST_CASE("A game manifest is refused if it is not one, or points outside its game", "[game][files]") {
   const TemporaryDirectory directory("GameFilesBadManifest");
   const std::filesystem::path game = directory.GetPath();

   WriteText(game / pk::GameManifestFileName, R"({"format": "Pikzel Project", "version": 1, "name": "Wrong"})");
   CHECK_THROWS_AS(pk::LoadGameManifest(game), std::runtime_error);

   WriteText(game / pk::GameManifestFileName, R"({"format": "Pikzel Game", "version": 99, "name": "Future"})");
   CHECK_THROWS_AS(pk::LoadGameManifest(game), std::runtime_error);

   // Packaged with loose assets, which the player no longer reads.
   WriteText(game / pk::GameManifestFileName, R"({"format": "Pikzel Game", "version": 1, "name": "Old"})");
   CHECK_THROWS_AS(pk::LoadGameManifest(game), std::runtime_error);

   std::vector<std::string_view> escapingPaths = {"../Elsewhere.dll", "Scripts/../../Elsewhere.dll", "/Elsewhere.dll"};
#if defined(_WIN32)
   // Elsewhere, "C:" is an ordinary folder name, so this stays inside the game.
   escapingPaths.push_back("C:/Windows/Elsewhere.dll");
#endif
   for (const std::string_view escaping : escapingPaths) {
      WriteText(game / pk::GameManifestFileName, std::format(R"({{"format": "Pikzel Game", "version": 2, "name": "Escaping", "scriptAssembly": "{}"}})", escaping));
      CAPTURE(escaping);
      CHECK_THROWS_AS(pk::LoadGameManifest(game), std::runtime_error);
   }
}
