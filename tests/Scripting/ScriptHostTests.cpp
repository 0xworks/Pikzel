#include "Pikzel/Core/Log.h"
#include "Pikzel/Scripting/ScriptHost.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#if defined(_M_X64) || defined(__x86_64__)
   #include <xmmintrin.h>
#endif

#include <filesystem>
#include <string>

// These tests start the real .NET runtime, so they need .NET 10 (or later) installed. If it is
// missing they fail, with ScriptHost's message saying so, rather than being skipped: building the
// engine needs the .NET SDK, which includes the runtime, so a missing runtime means a broken
// setup, and a skipped test would hide that.
//
// The runtime cannot be unloaded, so it is started by the first test and shared by the rest. Each
// test creates and destroys its own ScriptHost, which initialises the managed side again.
//
// Starting the runtime installs its own unhandled exception filter on Windows, so Catch2 prints
// "Unexpected SEH unhandled exception filter on disengage" when it removes its own afterwards.
// That is expected, and harmless.

using namespace Pikzel;


TEST_CASE("ScriptHost starts and stops", "[Scripting]") {
   {
      ScriptHost host;
      CHECK(host.Add(1, 2) == 3);
   }

   // The runtime stays loaded; a second host joins it and initialises the managed side again.
   ScriptHost host;
   CHECK(host.Add(3, 4) == 7);
}


TEST_CASE("ScriptHost calls managed code for a result", "[Scripting]") {
   ScriptHost host;
   CHECK(host.Add(2, 3) == 5);
   CHECK(host.Add(-10, 4) == -6);
}


TEST_CASE("Managed code calls back into the engine", "[Scripting]") {
   ScriptHost host;
   CHECK(host.MultiplyThroughNative(6, 7) == 42);
   CHECK(host.MultiplyThroughNative(-3, 5) == -15);
}


TEST_CASE("Managed logging reaches the engine's logger", "[Scripting]") {
   ScriptHost host;
   const LogCapture capture;

   CHECK(host.Log(ScriptLogLevel::Info, "Hello from C#"));
   CHECK(host.Log(ScriptLogLevel::Warning, "Gr\xC3\xBC\xC3\x9F"
                                           "e \xE2\x9C\x93")); // "Grüße ✓", to check UTF-8 survives both ways
   CHECK(host.Log(ScriptLogLevel::Error, ""));

   const auto messages = capture.GetMessages();
   REQUIRE(messages.size() == 3);
   CHECK(messages[0].starts_with("info: Hello from C#"));
   CHECK(messages[1].starts_with("warning: Gr\xC3\xBC\xC3\x9F"
                                 "e \xE2\x9C\x93"));
   CHECK(messages[2].starts_with("error: "));
}


TEST_CASE("Managed exceptions are reported, not propagated", "[Scripting]") {
   ScriptHost host;
   const LogCapture capture;

   CHECK_FALSE(host.ThrowException("Something went wrong in C#"));
   CHECK(capture.Contains("Unhandled exception in ThrowException"));
   CHECK(capture.Contains("System.InvalidOperationException: Something went wrong in C#"));

   // The host is still usable afterwards.
   CHECK(host.Add(1, 1) == 2);
}


TEST_CASE("The .NET runtime a ScriptHost runs on is found without starting it", "[Scripting]") {
   const DotnetRuntimeFiles runtime = FindDotnetRuntime();
   CHECK(std::filesystem::is_directory(runtime.dotnetRoot));
   CHECK(std::filesystem::is_regular_file(runtime.hostfxr));
   CHECK(runtime.hostfxr.parent_path().parent_path().parent_path() == runtime.dotnetRoot / "host");
   // The framework, chosen for Pikzel.Managed: a version of Microsoft.NETCore.App in the same
   // installation, holding the runtime itself.
   CHECK(runtime.framework.parent_path() == runtime.dotnetRoot / "shared" / "Microsoft.NETCore.App");
   CHECK(std::filesystem::exists(runtime.framework / "System.Private.CoreLib.dll"));
   CHECK(std::stoi(runtime.framework.filename().string()) >= 10);

   // Given that installation as a private copy, it finds the same.
   const DotnetRuntimeFiles again = FindDotnetRuntime({.dotnetRoot = runtime.dotnetRoot});
   CHECK(again.hostfxr == runtime.hostfxr);
   CHECK(again.framework == runtime.framework);
}


TEST_CASE("A private .NET that is not there is reported", "[Scripting]") {
   const TemporaryDirectory directory("EmptyDotnetRoot");
   // Named in the message, whichever step finds nothing there: no hostfxr, or, in a process where
   // one is already loaded, no framework.
   CHECK_THROWS_WITH(FindDotnetRuntime({.dotnetRoot = directory.GetPath()}), Catch::Matchers::ContainsSubstring("EmptyDotnetRoot"));
}


TEST_CASE("ScriptHost fails cleanly when the managed assembly is missing", "[Scripting]") {
   const TemporaryDirectory directory("ScriptHostMissingAssembly");
   CHECK_THROWS_WITH(ScriptHost(ScriptHostSettings{.assemblyDirectory = directory.GetPath()}), Catch::Matchers::ContainsSubstring("Pikzel.Managed.dll was not found"));
}


#if defined(_M_X64) || defined(__x86_64__)
// Starting the .NET runtime resets the thread's rounding mode, so ScriptHost restores the
// floating-point environment around startup; calls once it is running leave it alone, so they
// are not guarded (see FloatingPointEnvironmentScope in ScriptHost.cpp). This checks both, with
// non-default settings in place: flush denormals to zero, treat denormal inputs as zero, and round
// towards zero, which is what a runtime resetting to its defaults would change.
//
// The runtime is only started once per process, so the startup half of this is only checked
// when this test runs first. ctest runs each test in a process of its own, so there it always is.
TEST_CASE("Managed code leaves the floating-point control state unchanged", "[Scripting]") {
   const unsigned int original = _mm_getcsr();

   const unsigned int custom = (original & ~_MM_ROUND_MASK) | _MM_ROUND_TOWARD_ZERO | _MM_FLUSH_ZERO_ON | 0x0040u; // 0x0040: denormals-are-zero
   _mm_setcsr(custom);

   {
      ScriptHost host;
      CHECK(_mm_getcsr() == custom);
      CHECK(host.Add(1, 2) == 3);
      CHECK(host.MultiplyThroughNative(2, 3) == 6);
      CHECK_FALSE(host.ThrowException("floating-point check"));
      CHECK(_mm_getcsr() == custom);
   }
   CHECK(_mm_getcsr() == custom);

   _mm_setcsr(original);
}
#endif
