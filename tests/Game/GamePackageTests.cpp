#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/PackFile.h"
#include "Pikzel/Game/GameFiles.h"
#include "PikzelAssetPipeline/GamePackage.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#if defined(_WIN32)
   #include <windows.h>
#endif

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace pk = Pikzel;

namespace {

void
WriteText(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   pk::Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
}


// The text of the entry named name in pack, or nothing if it has none.
std::optional<std::string_view>
FindText(const pk::PackFile& pack, const std::string_view name) {
   const std::optional<std::span<const std::byte>> data = pack.Find(name);
   if (!data) {
      return std::nullopt;
   }
   return std::string_view(reinterpret_cast<const char*>(data->data()), data->size());
}


// A built player with its engine files and the list of them, beside the editor's own files in the
// same folders, a project with two compiled assets (and a stale one from a deleted source), and
// built scripts, as the packager finds them.
struct PackageFixture {
   explicit PackageFixture(const std::string_view name)
   : directory(name) {
      const std::filesystem::path root = directory.GetPath();
      WriteText(root / "Build" / "PikzelPlayer.exe", "player");
      WriteText(root / "Build" / "Shaders" / "Model.spv", "shader");
      WriteText(root / "Build" / "Fonts" / "Default.ttf", "font");
      WriteText(root / "Build" / "Managed" / "Pikzel.Managed.dll", "engine");
      WriteText(root / "Build" / "ThirdPartyNotices.txt", "licences");
      // Written by Windows tools with CRLF, and ending without one.
      WriteText(root / "Build" / pk::PlayerFileListName, "Shaders/Model.spv\r\nFonts/Default.ttf\r\nThirdPartyNotices.txt\r\n\r\nManaged/Pikzel.Managed.dll");
      // Not the player's: the editor's, a debug file, and documentation.
      WriteText(root / "Build" / "Shaders" / "SelectionOutline.spv", "editor shader");
      WriteText(root / "Build" / "Fonts" / "Icons.ttf", "editor font");
      WriteText(root / "Build" / "Fonts" / "README.md", "readme");
      WriteText(root / "Build" / "Managed" / "Pikzel.Managed.pdb", "debug");

      const std::filesystem::path project = root / "Project";
      WriteText(project / "Project.json", "{}");
      const std::filesystem::path compiled = project / "Library" / "Assets";
      for (const pk::AssetId id : {scene, model, deleted}) {
         WriteText(pk::GetCompiledAssetPath(compiled, id), "asset");
      }
      WriteText(project / "Library" / "Scripts" / "bin" / "Release" / "GameScripts.dll", "scripts");
      WriteText(project / "Library" / "Scripts" / "bin" / "Release" / "GameScripts.deps.json", "{}");

      contents = {
         .name = "My Game",
         .projectDirectory = project,
         .compiledAssetsDirectory = compiled,
         .assets = {scene, model},
         .scriptAssembly = project / "Library" / "Scripts" / "bin" / "Release" / "GameScripts.dll",
         .playerExecutable = root / "Build" / "PikzelPlayer.exe",
      };
      output = root / "Output";
   }

   TemporaryDirectory directory;
   pk::AssetId scene = pk::GenerateGuid();
   pk::AssetId model = pk::GenerateGuid();
   pk::AssetId deleted = pk::GenerateGuid();
   pk::GamePackageContents contents;
   std::filesystem::path output;
};

}


TEST_CASE("A game's executable is named after it, as any platform allows", "[game][package]") {
   CHECK(pk::MakeGameExecutableName("My Game", "Build/PikzelPlayer.exe") == "My Game.exe");
   CHECK(pk::MakeGameExecutableName("My Game", "Build/PikzelPlayer") == "My Game");
   CHECK(pk::MakeGameExecutableName("Cats: Part 2?", "PikzelPlayer.exe") == "Cats_ Part 2_.exe");
   CHECK(pk::MakeGameExecutableName("The End...", "PikzelPlayer.exe") == "The End.exe");
   CHECK(pk::MakeGameExecutableName("", "PikzelPlayer.exe") == "Game.exe");
   CHECK(pk::MakeGameExecutableName("???", "PikzelPlayer.exe") == "Game.exe");
}


TEST_CASE("A package goes into a folder of its own, or replaces an earlier one", "[game][package]") {
   const TemporaryDirectory directory("PackageChoice");
   const std::filesystem::path builds = directory.GetPath() / "Builds";
   std::filesystem::create_directories(builds);
   CHECK(pk::ChoosePackageDirectory(builds, "My Game") == builds / "My Game");
   CHECK(pk::ChoosePackageDirectory(builds, "Cats: Part 2?") == builds / "Cats_ Part 2_");
   // Not there yet, such as a folder on a drive since unplugged.
   CHECK(pk::ChoosePackageDirectory(directory.GetPath() / "Missing", "My Game") == directory.GetPath() / "Missing" / "My Game");

   // An earlier package, known by its manifest, whatever its folder is called.
   const std::filesystem::path game = builds / "Release Candidate" / pk::PackagedGameDirectoryName;
   std::filesystem::create_directories(game);
   CHECK(pk::ChoosePackageDirectory(builds / "Release Candidate", "My Game") == builds / "Release Candidate" / "My Game");
   std::ofstream(game / pk::GameManifestFileName) << "{}";
   CHECK(pk::ChoosePackageDirectory(builds / "Release Candidate", "My Game") == builds / "Release Candidate");
}


TEST_CASE("A package holds the player, its engine files and the game, as the player reads them", "[game][package]") {
   const PackageFixture fixture("GamePackageLayout");
   const pk::GamePackageResult result = pk::WriteGamePackage(fixture.contents, fixture.output);

   const std::filesystem::path& output = fixture.output;
   CHECK(result.executable == output / "My Game.exe");
   CHECK(std::filesystem::exists(output / "My Game.exe"));
   CHECK(std::filesystem::exists(output / "Fonts" / "Default.ttf"));
   CHECK(std::filesystem::exists(output / "Managed" / "Pikzel.Managed.dll"));
   // A file at the root, where anyone looking for the licences finds it.
   CHECK(std::filesystem::exists(output / "ThirdPartyNotices.txt"));
   // The shaders are packed, under their file names, and only the player's.
   CHECK_FALSE(std::filesystem::exists(output / "Shaders"));
   {
      const pk::PackFile shaders(output / "Shaders.pak");
      CHECK(shaders.GetEntryCount() == 1);
      CHECK(FindText(shaders, "Model.spv") == "shader");
   }
   // Only the player's files, not everything else in the folders it shares.
   CHECK_FALSE(std::filesystem::exists(output / "Fonts" / "Icons.ttf"));
   CHECK_FALSE(std::filesystem::exists(output / "Fonts" / "README.md"));
   CHECK_FALSE(std::filesystem::exists(output / "Managed" / "Pikzel.Managed.pdb"));
   CHECK_FALSE(std::filesystem::exists(output / pk::PlayerFileListName));
   CHECK(std::filesystem::exists(output / "Game" / "Project.json"));
   CHECK(std::filesystem::exists(output / "Game" / "Scripts" / "GameScripts.deps.json"));
   // The assets are packed, by id. Only the assets named: not one left in the project's cache by a
   // deleted source.
   CHECK_FALSE(std::filesystem::exists(output / "Game" / "Assets"));
   {
      const pk::PackFile assets(output / "Game" / "Assets.pak");
      CHECK(assets.GetEntryCount() == 2);
      CHECK(FindText(assets, pk::GetPackedAssetName(fixture.scene)) == "asset");
      CHECK(FindText(assets, pk::GetPackedAssetName(fixture.model)) == "asset");
      CHECK_FALSE(assets.Find(pk::GetPackedAssetName(fixture.deleted)));
   }
   // The player, the shader pack, three other engine files, Project.json, the asset pack, two script
   // files and the manifest.
   CHECK(result.fileCount == 10);

   // The player finds the game in it.
   const pk::GameFiles files = pk::FindGameFiles(output / "Game");
   CHECK(files.name == "My Game");
   CHECK(files.assetsDirectory.empty());
   CHECK(files.assetPack == output / "Game" / "Assets.pak");
   CHECK(files.scriptAssembly == output / "Game" / "Scripts" / "GameScripts.dll");
}


TEST_CASE("A package carries the .NET runtime it is given, laid out as an installation", "[game][package]") {
   PackageFixture fixture("GamePackageDotnet");
   const std::filesystem::path dotnet = fixture.directory.GetPath() / "dotnet";
   WriteText(dotnet / "LICENSE.txt", "MIT");
   WriteText(dotnet / "ThirdPartyNotices.txt", "notices");
   WriteText(dotnet / "host" / "fxr" / "10.0.1" / "hostfxr.dll", "hostfxr");
   WriteText(dotnet / "host" / "fxr" / "9.0.0" / "hostfxr.dll", "older hostfxr");
   WriteText(dotnet / "shared" / "Microsoft.NETCore.App" / "10.0.1" / "coreclr.dll", "runtime");
   WriteText(dotnet / "shared" / "Microsoft.NETCore.App" / "10.0.1" / "System.Private.CoreLib.dll", "corelib");
   WriteText(dotnet / "shared" / "Microsoft.NETCore.App" / "9.0.0" / "coreclr.dll", "older runtime");
   WriteText(dotnet / "shared" / "Microsoft.AspNetCore.App" / "10.0.1" / "Web.dll", "other framework");
   fixture.contents.dotnetRuntime = pk::DotnetRuntimeFiles{
      .dotnetRoot = dotnet,
      .hostfxr = dotnet / "host" / "fxr" / "10.0.1" / "hostfxr.dll",
      .framework = dotnet / "shared" / "Microsoft.NETCore.App" / "10.0.1",
   };
   const pk::GamePackageResult result = pk::WriteGamePackage(fixture.contents, fixture.output);

   // Only the runtime resolved, with its licence: not other versions or other frameworks.
   const std::filesystem::path packaged = fixture.output / pk::PackagedDotnetDirectoryName;
   CHECK(std::filesystem::exists(packaged / "LICENSE.txt"));
   CHECK(std::filesystem::exists(packaged / "ThirdPartyNotices.txt"));
   CHECK(std::filesystem::exists(packaged / "host" / "fxr" / "10.0.1" / "hostfxr.dll"));
   CHECK(std::filesystem::exists(packaged / "shared" / "Microsoft.NETCore.App" / "10.0.1" / "coreclr.dll"));
   CHECK(std::filesystem::exists(packaged / "shared" / "Microsoft.NETCore.App" / "10.0.1" / "System.Private.CoreLib.dll"));
   CHECK_FALSE(std::filesystem::exists(packaged / "host" / "fxr" / "9.0.0"));
   CHECK_FALSE(std::filesystem::exists(packaged / "shared" / "Microsoft.NETCore.App" / "9.0.0"));
   CHECK_FALSE(std::filesystem::exists(packaged / "shared" / "Microsoft.AspNetCore.App"));
   // Ten files as without it (see above), and the five of the runtime.
   CHECK(result.fileCount == 10 + 5);
}


TEST_CASE("A package's .NET runtime must be inside its root", "[game][package]") {
   PackageFixture fixture("GamePackageDotnetOutside");
   const std::filesystem::path root = fixture.directory.GetPath();
   WriteText(root / "dotnet" / "host" / "fxr" / "10.0.1" / "hostfxr.dll", "hostfxr");
   WriteText(root / "Elsewhere" / "coreclr.dll", "runtime");
   fixture.contents.dotnetRuntime = pk::DotnetRuntimeFiles{
      .dotnetRoot = root / "dotnet",
      .hostfxr = root / "dotnet" / "host" / "fxr" / "10.0.1" / "hostfxr.dll",
      .framework = root / "Elsewhere",
   };
   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, fixture.output), std::runtime_error);
}


TEST_CASE("A game without scripts is packaged without them", "[game][package]") {
   PackageFixture fixture("GamePackageNoScripts");
   fixture.contents.scriptAssembly.clear();
   pk::WriteGamePackage(fixture.contents, fixture.output);

   CHECK_FALSE(std::filesystem::exists(fixture.output / "Game" / "Scripts"));
   CHECK(pk::LoadGameManifest(fixture.output / "Game").scriptAssembly.empty());
}


TEST_CASE("A game without assets still has an asset pack, which the player requires", "[game][package]") {
   PackageFixture fixture("GamePackageNoAssets");
   fixture.contents.assets.clear();
   pk::WriteGamePackage(fixture.contents, fixture.output);

   CHECK(pk::PackFile(fixture.output / "Game" / "Assets.pak").GetEntryCount() == 0);
   CHECK_NOTHROW(pk::FindGameFiles(fixture.output / "Game"));
}


TEST_CASE("A package replaces an earlier one, but nothing else", "[game][package]") {
   PackageFixture fixture("GamePackageReplace");
   pk::WriteGamePackage(fixture.contents, fixture.output);

   // Renamed: the earlier executable goes with the rest of the earlier package.
   fixture.contents.name = "Renamed";
   pk::WriteGamePackage(fixture.contents, fixture.output);
   CHECK(std::filesystem::exists(fixture.output / "Renamed.exe"));
   CHECK_FALSE(std::filesystem::exists(fixture.output / "My Game.exe"));

   const std::filesystem::path other = fixture.directory.GetPath() / "Other";
   WriteText(other / "Notes.txt", "mine");
   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, other), std::runtime_error);
   CHECK(std::filesystem::exists(other / "Notes.txt"));

   // Not over the project or the player.
   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, fixture.directory.GetPath()), std::runtime_error);
   CHECK(std::filesystem::exists(fixture.contents.playerExecutable));
}


TEST_CASE("A player without its file list is not packaged, and an earlier package stays", "[game][package]") {
   PackageFixture fixture("GamePackageNoList");
   pk::WriteGamePackage(fixture.contents, fixture.output);
   const std::filesystem::path list = fixture.contents.playerExecutable.parent_path() / pk::PlayerFileListName;

   std::filesystem::remove(list);
   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, fixture.output), std::runtime_error);
   CHECK(std::filesystem::exists(fixture.output / "Game" / "Game.json"));

   // Nor one whose list leads out of the player's folder.
   WriteText(list, "Shaders/Model.spv\n../Project/Project.json\n");
   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, fixture.output), std::runtime_error);
   CHECK(std::filesystem::exists(fixture.output / "Game" / "Game.json"));
}


TEST_CASE("A project whose icon cannot be read is not packaged, and an earlier package stays", "[game][package]") {
   PackageFixture fixture("GamePackageBadIcon");
   pk::WriteGamePackage(fixture.contents, fixture.output);

   WriteText(fixture.contents.projectDirectory / pk::GameIconFileName, "a picture, renamed");
   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, fixture.output), std::runtime_error);
   CHECK(std::filesystem::exists(fixture.output / "Game" / "Game.json"));
}


#if defined(_WIN32)

TEST_CASE("A package's executable has the project's icon", "[game][package]") {
   PackageFixture fixture("GamePackageIcon");
   // The player must be a real executable to hold an icon. This program is one.
   std::filesystem::copy_file(pk::Filesystem::GetExecutablePath(), fixture.contents.playerExecutable, std::filesystem::copy_options::overwrite_existing);
   // The smallest .ico file: one 16 pixel image, of four bytes that nothing here decodes.
   constexpr std::array<unsigned char, 26> icon = {0, 0, 1, 0, 1, 0, 16, 16, 0, 0, 1, 0, 32, 0, 4, 0, 0, 0, 22, 0, 0, 0, 1, 2, 3, 4};
   pk::Filesystem::WriteFile(fixture.contents.projectDirectory / pk::GameIconFileName, std::as_bytes(std::span(icon)));
   const pk::GamePackageResult result = pk::WriteGamePackage(fixture.contents, fixture.output);

   const HMODULE module = LoadLibraryExW(result.executable.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
   REQUIRE(module != nullptr);
   CHECK(FindResourceW(module, L"GLFW_ICON", reinterpret_cast<LPCWSTR>(RT_GROUP_ICON)) != nullptr);
   FreeLibrary(module);
   // The icon is in the executable, not beside it.
   CHECK(result.fileCount == 10);
   CHECK_FALSE(std::filesystem::exists(fixture.output / pk::GameIconFileName));
}

#endif


TEST_CASE("A project's extra files go into the package's root", "[game][package]") {
   PackageFixture fixture("GamePackageExtraFiles");
   const std::filesystem::path extra = fixture.contents.projectDirectory / pk::GameExtraFilesDirectoryName;
   WriteText(extra / "README.txt", "how to play");
   WriteText(extra / "Manual" / "Page1.txt", "a page");
   const pk::GamePackageResult result = pk::WriteGamePackage(fixture.contents, fixture.output);

   CHECK(std::filesystem::exists(fixture.output / "README.txt"));
   CHECK(std::filesystem::exists(fixture.output / "Manual" / "Page1.txt"));
   CHECK_FALSE(std::filesystem::exists(fixture.output / pk::GameExtraFilesDirectoryName));
   CHECK(result.fileCount == 10 + 2);
}


TEST_CASE("A project's extra files cannot replace the package's own", "[game][package]") {
   PackageFixture fixture("GamePackageExtraFilesClash");
   WriteText(fixture.contents.projectDirectory / pk::GameExtraFilesDirectoryName / "ThirdPartyNotices.txt", "mine");

   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, fixture.output), std::runtime_error);
   CHECK_FALSE(std::filesystem::exists(fixture.output / "Game" / "Game.json"));
}


TEST_CASE("A package with a missing file is not written as a whole one", "[game][package]") {
   PackageFixture fixture("GamePackageMissing");
   fixture.contents.assets.push_back(pk::GenerateGuid());

   CHECK_THROWS_AS(pk::WriteGamePackage(fixture.contents, fixture.output), std::runtime_error);
   CHECK_FALSE(std::filesystem::exists(fixture.output / "Game" / "Game.json"));
}
