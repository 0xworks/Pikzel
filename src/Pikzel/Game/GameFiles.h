#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Pikzel {

// Where a game's files are, wherever the game is: a project being developed, or a packaged game.
//
// A game is three things: its project settings (Project.json: the startup scene, input actions,
// collision layers; see Asset/ProjectSettings.h), its compiled assets, and the built assembly of
// its scripts. A program that plays a game needs to know where each is, and nothing else about
// the layout around them, so that it plays a project and a package alike.
//
// A project keeps them where the editor and tools put them:
//
//    MyGame/
//       Project.json
//       Library/Assets/                      compiled assets
//       Library/Scripts/bin/Debug/<Name>.dll the scripts, as last built (see ScriptBuilder)
//
// A packaged game keeps them in a folder of its own, beside the player that runs it:
//
//    PikzelPlayer.exe, Shaders.pak, Fonts/, Managed/
//    dotnet/                              the .NET runtime the game runs on (see below)
//    Game/
//       Game.json                            the manifest: the game's name, where its scripts are
//       Project.json
//       Assets.pak                           the compiled assets, in one pack (Core/PackFile.h)
//       Scripts/<Name>.dll                   the scripts' build output, deps.json included
//
// The manifest is what makes a folder a packaged game rather than a project, and it names the
// scripts' assembly because its file name is the script project's, which only the packager knows.
// The assembly keeps that name, and its deps.json beside it, because .NET finds the assemblies it
// depends on through that file, by name (see Interop/GameLoadContext.cs in Pikzel.Managed).
//
// Game.json is versioned like the engine's other files:
//
//    {
//       "format": "Pikzel Game",
//       "version": 2,
//       "name": "My Game",
//       "scriptAssembly": "Scripts/MyGame.dll"
//    }
//
// "scriptAssembly" is relative to the Game folder, and left out for a game without scripts.
//
// Version 1 packages kept the compiled assets loose, in an Assets folder. They are not read:
// package the game again.
//
// A package carries the .NET runtime its scripts run on, in the dotnet folder beside the player,
// laid out as a .NET installation is, so that the game runs on a machine without .NET installed
// (see "Packaged .NET" in docs/Player.md). The runtime belongs to the player, as the engine's other
// files beside it do, not to the game, so it is not part of GameFiles: the player looks for it
// beside itself.
//
// Saves
// -----
// A game's saves (Pikzel.SaveData in scripts; see "Saving data" in docs/Scripting.md) are not in
// any of these folders. A packaged game may be installed where it cannot write, such as Program
// Files, and its folder is replaced whole when the game is updated. So a packaged game saves to
// the player's own data folder, in a folder named after the game (MakeGameFileName), beside the
// player's log:
//
//    %LOCALAPPDATA%/My Game/Saves/         ($XDG_DATA_HOME, or ~/.local/share, elsewhere)
//
// A project being developed saves to its own Library/Saves instead (GetProjectSaveDirectory), so
// that playing it in the editor, or with PikzelRun, neither reads nor spoils the saves of a
// packaged copy of the same game, and deleting Library starts it afresh. Library is ignored by
// version control, so saves made while testing are never committed.

inline constexpr std::string_view GameManifestFileName = "Game.json";
// The folder a packaged game is in, beside the player.
inline constexpr std::string_view PackagedGameDirectoryName = "Game";
// The .NET runtime a package carries, beside the player.
inline constexpr std::string_view PackagedDotnetDirectoryName = "dotnet";
// The pack of compiled assets in a packaged game's folder.
inline constexpr std::string_view AssetPackFileName = "Assets.pak";

struct GameFiles {
   // What to call the game, such as in its window's title.
   std::string name;
   // The directory holding Project.json (see LoadProjectSettings).
   std::filesystem::path settingsDirectory;
   // The compiled assets, for the asset manager (see AssetManagerSettings): a project's are a
   // directory of files, and a packaged game's a pack. Exactly one of the two is set.
   std::filesystem::path assetsDirectory;
   std::filesystem::path assetPack;
   // The scripts' built assembly. Empty for a game without scripts.
   std::filesystem::path scriptAssembly;
   // Where the game's saves go (see "Saves" above), for ScriptHost::SetSaveDirectory. It need not
   // exist yet. Empty if the player's data folder cannot be found, in which case the game plays
   // without saving.
   std::filesystem::path saveDirectory;
};

// A packaged game's manifest (see above).
struct GameManifest {
   std::string name;
   // Relative to the Game folder. Empty for none.
   std::filesystem::path scriptAssembly;
};

// The game's name as a file or folder name: without the characters a file name cannot hold on any
// of the platforms the engine runs on, and without trailing dots or spaces. "Game" for a name with
// nothing left. A package's executable, and the folder its log and saves are in, are named this.
std::filesystem::path MakeGameFileName(std::string_view name);

// Where the project in projectDirectory keeps the saves made while it is developed: its
// Library/Saves (see "Saves" above).
std::filesystem::path GetProjectSaveDirectory(const std::filesystem::path& projectDirectory);

// The files of the project in projectDirectory. Throws std::runtime_error if the directory holds
// no project (no Project.json), or if the project has scripts that have not been built: a game
// that plays without the code its scenes expect would only fail in stranger ways later.
GameFiles FindProjectGameFiles(const std::filesystem::path& projectDirectory);

// The files of the packaged game in gameDirectory, from its manifest. Throws std::runtime_error if
// the manifest cannot be read, or names files that are not there.
GameFiles FindPackagedGameFiles(const std::filesystem::path& gameDirectory);

// The files of the game in directory: a packaged game if it has a manifest, otherwise a project.
// Throws std::runtime_error, saying which, if the directory does not exist or holds neither.
GameFiles FindGameFiles(const std::filesystem::path& directory);

// Reads and writes a packaged game's manifest, in gameDirectory. Reading throws
// std::runtime_error, with the reason, if the file is missing or not a manifest this engine reads.
GameManifest LoadGameManifest(const std::filesystem::path& gameDirectory);
void SaveGameManifest(const std::filesystem::path& gameDirectory, const GameManifest& manifest);

}
