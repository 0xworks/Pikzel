#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Scripting/ScriptHost.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

class AssetDatabase;

// Writes a packaged game: one folder holding everything a game needs to run on another machine,
// laid out as the player reads it (see Game/GameFiles.h and docs/Player.md):
//
//    MyGame.exe                    the player, named after the game, with its icon
//    Shaders.pak  Fonts/  Managed/ the engine's files the player needs, from beside it
//    ThirdPartyNotices.txt         the licences of the libraries in the player
//    msvcp140.dll, ...             the Visual C++ runtime the player needs (Windows, release builds)
//    README.txt, ...               whatever is in the project's Package folder
//    dotnet/                       the .NET runtime the scripts run on
//    Game/
//       Game.json                  the manifest
//       Project.json
//       Assets.pak                 the game's compiled assets
//       Scripts/<Name>.dll         the scripts' build output, deps.json included
//
// Packaging a project takes four steps, which PikzelPackager and the editor's File > Package Game
// both take:
//
//  1. Compile the project's assets, as each does already: the tool with an AssetDatabase of its
//     own, the editor with the one it compiles in the background.
//  2. CollectPackageAssets: check that everything compiled, and list what to copy.
//  3. Build the scripts in Release (ScriptBuilder::BuildRelease).
//  4. WriteGamePackage: copy it all, packing the compiled assets and the shaders.
//
// Only the copying needs no .NET SDK or project to compile, so it can be tested on its own.
//
// Only the assets named are copied, not the whole of the project's Library/Assets: that folder
// is a cache, and may still hold the compiled files of sources since deleted, which the game
// never loads.
//
// Likewise only the engine files the player needs are copied, not the whole of the Shaders, Fonts
// and Managed folders beside it, which every program in the build shares: the editor's shaders
// and fonts are there too. The build lists the player's files, beside it, in PikzelPlayerFiles.txt
// (see cmake/PlayerFiles.cmake), and the list is what is copied.
//
// Icon
// ----
// A project's icon is Icon.ico, beside its Project.json. The package's copy of the player is given
// it (see ExecutableIcon.h). A project without one gets a game with the system's default icon.
//
// Extra files
// -----------
// Everything in a project's Package folder is copied to the package's root as it is, for files that
// are for whoever plays the game, such as a readme and a licence. They may not replace a file of the
// package's own.
//
// Packs
// -----
// The compiled assets are packed into Game/Assets.pak, and the player's shaders, the files the
// list names under Shaders/, into Shaders.pak beside the executable (see Core/PackFile.h for the
// format and why). Each file goes into its pack unchanged, named as it was: an asset by its id,
// and a shader by its file name, which is what the asset manager and Shader look for. The fonts
// and the managed files stay loose: licences (the font's, and ThirdPartyNotices.txt) must go
// with a game as files anyone can read, and .NET loads assemblies by path.
//
// .NET
// ----
// The scripts need .NET, which a player's machine may not have. A package carries a private copy,
// in a dotnet folder beside the player that is laid out as an installation is, so that hostfxr
// finds it there as it would an installed one (see ScriptHostSettings::dotnetRoot):
//
//    dotnet/
//       LICENSE.txt  ThirdPartyNotices.txt
//       host/fxr/<version>/hostfxr.dll
//       shared/Microsoft.NETCore.App/<version>/   the runtime and the base class library
//
// The copy is of the runtime the packaging program resolves for the player's Pikzel.Managed (see
// FindDotnetRuntime), so the game runs on the runtime it was built and tested against, not on
// whichever a player has. It is the whole framework, about 70 MB: trimming it to what the scripts
// use would need the reflection the script fields rely on to be described to the trimmer.

// What goes into a package.
struct GamePackageContents {
   // The game's name: the manifest's, for the window's title, and the executable's file name.
   std::string name;
   // The directory holding the project's Project.json.
   std::filesystem::path projectDirectory;
   // Where the compiled assets are (a project's Library/Assets), and which of them to copy.
   std::filesystem::path compiledAssetsDirectory;
   std::vector<AssetId> assets;
   // The scripts' built assembly, if the game has scripts. Everything beside it is copied with
   // it, as .NET finds the assemblies it depends on there.
   std::filesystem::path scriptAssembly;
   // The player executable. The engine's files it needs are beside it, and listed in the
   // PlayerFileListName file beside it.
   std::filesystem::path playerExecutable;
   // The .NET runtime to carry (see ".NET" above), from FindDotnetRuntime. Without one, the game
   // runs on the .NET installed where it plays.
   std::optional<DotnetRuntimeFiles> dotnetRuntime;
};

// What writing a package did.
struct GamePackageResult {
   // The executable that starts the game.
   std::filesystem::path executable;
   uint64_t fileCount = 0;
   uint64_t byteCount = 0;
};

// The file beside a project's Project.json that is its packaged game's icon, if it has one.
inline constexpr std::string_view GameIconFileName = "Icon.ico";

// The folder beside a project's Project.json whose contents go into its packaged game's root, if it
// has one.
inline constexpr std::string_view GameExtraFilesDirectoryName = "Package";

// The compiled assets of the project in database, to package: those of every source it found in
// its last Refresh. Logs each source that is not compiled, and throws std::runtime_error if there
// is any, or if startupScene, which the player starts with, is not one of the assets.
std::vector<AssetId> CollectPackageAssets(const AssetDatabase& database, AssetId startupScene);

// The file beside the player that lists the engine files it needs, written by the build: one
// path a line, relative to the player's directory, with forward slashes.
inline constexpr std::string_view PlayerFileListName = "PikzelPlayerFiles.txt";

// The file name of a game's executable: the game's name, without the characters a file name
// cannot hold on any of the platforms the engine runs on, and with the player's extension
// (".exe" on Windows). "Game" for a name with nothing left.
std::filesystem::path MakeGameExecutableName(std::string_view name, const std::filesystem::path& playerExecutable);

// Where to write the package of the game called name when the user chose the folder picked: a folder
// of the game's own inside it, so that choosing the desktop or a builds folder works, or picked
// itself if it is an earlier package, so that choosing that replaces it.
std::filesystem::path ChoosePackageDirectory(const std::filesystem::path& picked, std::string_view name);

// Writes the package into outputDirectory, which is created if it does not exist. A directory
// that holds an earlier package (with a Game/Game.json) is emptied first; any other directory
// must be empty, so that nothing but a package is ever deleted. Throws std::runtime_error, with
// the reason, if a file is missing or cannot be copied (the player's file list included), the
// project's icon cannot be read, one of its extra files would replace one of the package's, or the
// directory cannot be used.
GamePackageResult WriteGamePackage(const GamePackageContents& contents, const std::filesystem::path& outputDirectory);

}
