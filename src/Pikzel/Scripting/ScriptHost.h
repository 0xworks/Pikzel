#pragma once

#include "Pikzel/Scripting/ScriptComponents.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptInterop.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace Pikzel {

struct ScriptHostSettings {
   // The directory holding Pikzel.Managed.dll and its runtimeconfig.json. Empty means the
   // Managed directory next to the executable, where the build puts them.
   std::filesystem::path assemblyDirectory;
   // A private copy of .NET to run on, laid out as an installation is (host/fxr/<version>/ and
   // shared/Microsoft.NETCore.App/<version>/ under it), such as the one a packaged game carries
   // (see "Packaged .NET" in docs/Player.md). Empty means the .NET installed on the machine, found
   // through DOTNET_ROOT or the default install location.
   std::filesystem::path dotnetRoot;
};

// The files of the .NET runtime a ScriptHost with the same settings runs on: what a package copies
// to carry its own (see FindDotnetRuntime).
struct DotnetRuntimeFiles {
   // The installation the runtime is in.
   std::filesystem::path dotnetRoot;
   // The hosting library: host/fxr/<version>/hostfxr.dll (or libhostfxr) under the root.
   std::filesystem::path hostfxr;
   // The shared framework chosen for Pikzel.Managed's runtimeconfig.json:
   // shared/Microsoft.NETCore.App/<version>/ under the root. It holds the runtime itself
   // (CoreCLR), hostpolicy, and the base class library.
   std::filesystem::path framework;
};

// Works out which .NET runtime a ScriptHost made with settings would run on, the way it would:
// hostfxr resolves the framework for the assembly's runtimeconfig.json, with its roll-forward
// rules, without starting it. In a program where .NET is already running, it is that runtime.
// Throws std::runtime_error, with the reason, if no runtime is found that would do.
DotnetRuntimeFiles FindDotnetRuntime(const ScriptHostSettings& settings = {});

// Hosts the .NET runtime and the engine's managed assembly, Pikzel.Managed (see
// docs/Scripting.md).
//
// Creating a ScriptHost finds the .NET runtime (the installed one, or the private copy named in
// its settings) through nethost and hostfxr, starts it
// with the assembly's runtimeconfig.json, loads the assembly, and calls its Initialize entry point
// to exchange tables of function pointers (see ScriptInterop.h). Destroying it calls the managed
// Shutdown. Failures to find or start .NET, or to load the assembly, throw std::runtime_error
// with a readable reason.
//
// The .NET runtime cannot be unloaded: once started, it stays loaded until the process exits.
// A second ScriptHost, after the first is destroyed, reuses it, and the managed side initialises
// again. Only one ScriptHost may exist at a time, because the managed side keeps its table of
// engine functions in static fields.
//
// A ScriptHost is used on the thread that created it, which should be the main thread. Managed
// code is not called from other threads.
class ScriptHost {
public:
   explicit ScriptHost(const ScriptHostSettings& settings = {});
   ~ScriptHost();

   ScriptHost(const ScriptHost&) = delete;
   ScriptHost& operator=(const ScriptHost&) = delete;
   ScriptHost(ScriptHost&&) = delete;
   ScriptHost& operator=(ScriptHost&&) = delete;

   // Boundary checks: small calls of each kind, used by the tests. Each returns nothing (or
   // false) if the managed code threw, in which case the exception has been logged.

   // Calls into managed code for a result: a + b.
   std::optional<int32_t> Add(int32_t a, int32_t b);

   // Calls into managed code, which calls back into the engine for the result: a * b.
   std::optional<int32_t> MultiplyThroughNative(int32_t a, int32_t b);

   // Passes a string to managed code, which logs it through Pikzel.Log, back to the engine's
   // application logger.
   bool Log(ScriptLogLevel level, std::string_view message);

   // Makes managed code throw an exception with the message. Always returns false.
   bool ThrowException(std::string_view message);

   // Game scripts (see "Game scripts" in docs/Scripting.md).

   // Loads a game's script assembly into a collectible AssemblyLoadContext of its own, in place of
   // the one loaded before, and finds its script classes. The assembly is read into memory rather
   // than loaded from the file, so the file is not locked and can be rebuilt while the program
   // runs. No script instances may exist: this is for loading between plays, or in edit mode;
   // during play, ScriptSystem::ReloadScripts reloads, through the overload below. Returns false,
   // with the reason logged, if it cannot be loaded, in which case the assembly loaded before (if
   // any) is still the one in use.
   bool LoadGameAssembly(const std::filesystem::path& path);

   // Hot reload: loads a game's script assembly in place of the one loaded before, and recreates
   // the listed script instances from it, with their fields carried over, through context. Then
   // waits for the old assembly to be freed. Must be called between frames, never from inside a
   // call to the scripts. Returns nothing, with the reason logged, if the new assembly cannot be
   // loaded, in which case the old one and its instances carry on as they were. See "Hot reload"
   // in docs/Scripting.md.
   std::optional<ScriptLoadResult> LoadGameAssembly(const std::filesystem::path& path, ScriptContext* context, std::span<const ScriptCreate> instances);

   // The components Pikzel.Managed's generated wrappers know, with their fields, by name, at the
   // indices the wrappers pass to the engine: what the script system resolves against its
   // ComponentRegistry (see ScriptComponents.h).
   const std::vector<ScriptComponentName>& GetComponentTable() const;

   // The full names of the script classes in the game assembly, sorted: what a Script component
   // can name. Empty until an assembly is loaded.
   const std::vector<std::string>& GetScriptClasses() const;

   // The same classes, in the same order, with the fields each exposes and their defaults (see
   // Scripting/ScriptFields.h), as the managed side reported them when the assembly was loaded.
   const std::vector<ScriptClassDescription>& GetScriptClassDescriptions() const;
   const ScriptClassDescription* FindScriptClass(std::string_view className) const;

   // Runs one frame of scripts (see ScriptSystem). Returns false if the managed side failed as a
   // whole, which is logged; an exception in one script does not fail it.
   bool UpdateScripts(const ScriptUpdate& update);

   // Calls the scripts' handlers for one frame's animation and physics events (see ScriptSystem).
   // Returns false if the managed side failed as a whole; an exception in one handler does not
   // fail it.
   bool DeliverEvents(const ScriptEvents& events);

   // The current values of the exposed fields of the entity's script instance, as a JSON object
   // in the Script component's format, or nothing if it has no instance (see ScriptSystem).
   std::optional<std::string> GetScriptFields(ScriptContext& context, uint64_t entity);

   // Sets one exposed field of the entity's script instance from a value written by
   // WriteScriptFieldValue. Returns whether the instance has that field, of that type.
   bool SetScriptField(ScriptContext& context, uint64_t entity, std::string_view name, std::string_view value);

   // Where scripts' saves go (Pikzel.SaveData; see "Saving data" in docs/Scripting.md): the program
   // running the game chooses, as only it knows whether the game is a project being developed or
   // a packaged game (see GameFiles::saveDirectory). Empty for none, which is how a host starts:
   // saving is then refused, and logged. The directory is made when the first save is written.
   // Returns false if the managed side failed, which is logged.
   bool SetSaveDirectory(const std::filesystem::path& directory);

private:
   void AssertOwnerThread() const;

private:
   std::thread::id m_OwnerThread;
   ManagedApi m_ManagedApi = {};
   std::vector<std::string> m_ScriptClasses;
   std::vector<ScriptClassDescription> m_ScriptClassDescriptions;
   std::vector<ScriptComponentName> m_ComponentTable;
};

}
