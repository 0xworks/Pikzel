#pragma once

#include <cstdint>

// The native/managed boundary: the tables of function pointers the engine and its managed
// assembly (src/Pikzel.Managed) exchange when the script host starts (see ScriptHost.h and
// docs/Scripting.md).
//
// Every type here has an exact twin on the managed side, in src/Pikzel.Managed/Interop, and the
// two must describe the same memory. So that a mismatch is caught rather than read as garbage,
// the managed Initialize is given the size of each table, and refuses to start if they differ
// from its own.
//
// The rules for anything crossing the boundary:
//
//  - Only blittable types: fixed-size integers and floats, enums with a fixed underlying type,
//    pointers, and structs of those. They have the same representation on both sides, so nothing
//    is converted or copied by a marshaller. bool is not used: C++ and .NET disagree on its size.
//  - Strings are UTF-8, passed as a pointer to the first byte and a length in bytes, with no
//    terminating zero required. The memory belongs to the caller and is only valid for the call.
//  - Exceptions never cross. Every managed entry point catches everything and returns a
//    ScriptResult, and every native function managed code calls catches everything too: an
//    exception unwinding into frames from the other side's runtime terminates the process.
//  - Calls are made on the main thread (the thread that created the ScriptHost).
namespace Pikzel {

// What a managed entry point reports back.
enum class ScriptResult : int32_t {
   Success = 0,
   // The managed code threw. The exception has already been logged.
   Exception = 1,
   // Initialize was given a table whose size it does not expect: the native and managed
   // definitions in this file and in Pikzel.Managed/Interop differ.
   LayoutMismatch = 2,
};

// The severity of a message logged from managed code. Matches Pikzel.LogLevel.
enum class ScriptLogLevel : int32_t {
   Info = 0,
   Warning = 1,
   Error = 2,
};

// The engine functions managed code can call (Pikzel.Interop.NativeApi).
struct NativeApi {
   // Logs a message to the application logger.
   void (*log)(ScriptLogLevel level, const char* message, int32_t length);
   // A trivial function for testing the managed->native direction.
   int32_t (*multiply)(int32_t a, int32_t b);
};

// The managed functions the engine can call (Pikzel.Interop.ManagedApi), filled in by
// Initialize. Each returns a ScriptResult, with any other result through an out pointer.
struct ManagedApi {
   // Releases what Initialize set up. The table must not be used afterwards.
   ScriptResult (*shutdown)();

   // Boundary checks, used by tests, and as small examples of each kind of call. Later phases
   // add the real engine API (scripts, entities, physics) beside them.
   ScriptResult (*add)(int32_t a, int32_t b, int32_t* result);
   ScriptResult (*multiplyThroughNative)(int32_t a, int32_t b, int32_t* result);
   ScriptResult (*log)(ScriptLogLevel level, const char* message, int32_t length);
   ScriptResult (*throwException)(const char* message, int32_t length);
};

// The managed entry point fetched through hostfxr (Pikzel.Interop.Bootstrap.Initialize). Every
// other managed function comes back in the ManagedApi table it fills in.
using ManagedInitializeFn = ScriptResult (*)(const NativeApi* nativeApi, int32_t nativeApiSize, ManagedApi* managedApi, int32_t managedApiSize);

}
