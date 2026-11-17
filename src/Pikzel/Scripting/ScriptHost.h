#pragma once

#include "Pikzel/Scripting/ScriptInterop.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <thread>

namespace Pikzel {

struct ScriptHostSettings {
   // The directory holding Pikzel.Managed.dll and its runtimeconfig.json. Empty means the
   // Managed directory next to the executable, where the build puts them.
   std::filesystem::path assemblyDirectory;
};

// Hosts the .NET runtime and the engine's managed assembly, Pikzel.Managed (see
// docs/Scripting.md).
//
// Creating a ScriptHost finds the installed .NET runtime through nethost and hostfxr, starts it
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

private:
   void AssertOwnerThread() const;

private:
   std::thread::id m_OwnerThread;
   ManagedApi m_ManagedApi = {};
};

}
