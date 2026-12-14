#pragma once

#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptHost.h"

#include <filesystem>

namespace Pikzel {

class AssetManager;
class JobPool;
class ScriptSystem;
struct ProjectSettings;

// Everything a program needs to play a project's scenes as a game: the components a scene may
// hold, the .NET runtime and the game's scripts, and a world that simulates, with the engine's
// gameplay systems and then the scripts' (see Scene/World.h).
//
// Every program that runs a game starts it the same way, so that a scene plays the same in each:
// PikzelRun, headlessly, and a game's player, in a window. The editor does not use it. It plays
// a scene in place, in the world it edits it in, captured and restored around play, with its
// scripts rebuilt and hot reloaded as they change (see PikzelEd/Editor.h), and it tolerates .NET
// being unavailable so that a project can still be edited.
//
// What a session does not own is what a program shares with other things it runs, and so makes
// itself: the job pools and the asset manager, which a renderer, say, loads through too. Nor does
// it find the project's files. It is given the project's settings and where its scripts' assembly
// is, so that it works the same on a project being developed, where the assembly is in Library,
// and on a packaged game, where it is wherever the package put it. Building scripts (ScriptBuilder)
// is a development tool's business, not a game's.
//
// A session is used on the thread that made it, which should be the main thread, as its
// ScriptHost must be.
class GameSession {
public:
   // Registers the engine's components, starts .NET, and makes a world for the project's input
   // actions, collision layers and fixed update rate, running the engine's gameplay systems and
   // then the scripts. Adds the engine's built-in assets (primitive meshes, the default font) to
   // assets. Loads the game's scripts from scriptAssembly, the assembly a project's Scripts build
   // into; empty for a game without scripts. scriptHost says where .NET and Pikzel.Managed are:
   // by default, the installed .NET, and the Managed folder beside the program.
   //
   // assets and frameJobs must outlive the session. Throws std::runtime_error if .NET cannot be
   // started or the scripts cannot be loaded. A missing default font is only logged: the game
   // runs without it, though text with no font of its own is not shown.
   GameSession(AssetManager& assets, JobPool& frameJobs, const ProjectSettings& settings, const std::filesystem::path& scriptAssembly, const ScriptHostSettings& scriptHost = {});

   GameSession(const GameSession&) = delete;
   GameSession& operator=(const GameSession&) = delete;
   GameSession(GameSession&&) = delete;
   GameSession& operator=(GameSession&&) = delete;

   // Makes the compiled scene with the given id the one that plays, in place of the last, as a game
   // loads a scene: by id, through the asset manager, not from its source file. Its prefab
   // instances are brought up to date with their compiled prefabs first. Waits until the scene and
   // its animation assets have loaded. Throws if the scene cannot be loaded or read.
   void LoadScene(AssetId scene);

   // Where the game's scripts keep their saves (see ScriptHost::SetSaveDirectory): a GameFiles'
   // saveDirectory, which depends on whether the game is a project or a package. A session starts
   // with none.
   void SetSaveDirectory(const std::filesystem::path& directory);

   World& GetWorld();
   const World& GetWorld() const;
   const ComponentRegistry& GetComponents() const;
   // For reloading the scripts (ScriptSystem::ReloadScripts), as PikzelRun --watch does.
   ScriptSystem& GetScriptSystem();

private:
   AssetManager& m_Assets;
   // In this order: the registry outlives the world's script system, which resolves components
   // against it, and the host outlives the world, whose script system ends the scripts.
   ComponentRegistry m_Components;
   ScriptHost m_ScriptHost;
   World m_World;
   // Owned by the world.
   ScriptSystem* m_ScriptSystem = nullptr;
};

}
