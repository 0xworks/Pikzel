#pragma once

#include <cstddef>
#include <cstdint>

// The native/managed boundary: the tables of function pointers the engine and its managed
// assembly (src/Pikzel.Managed) exchange when the script host starts, and the plain structs
// passed through them (see ScriptHost.h and docs/Scripting.md).
//
// Every type here has an exact twin on the managed side, in src/Pikzel.Managed/Interop, and the
// two must describe the same memory. So that a mismatch is caught rather than read as garbage,
// the managed Initialize is given an InteropLayout, the size of each shared type (and the offsets
// that could differ), and refuses to start if they differ from its own.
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
   // Initialize was given a layout it does not expect: the native and managed definitions in
   // this file and in Pikzel.Managed/Interop differ.
   LayoutMismatch = 2,
};

// The severity of a message logged from managed code. Matches Pikzel.LogLevel.
enum class ScriptLogLevel : int32_t {
   Info = 0,
   Warning = 1,
   Error = 2,
};

// Math values, as System.Numerics lays them out: Vector2 is X, Y; Vector3 is X, Y, Z; Quaternion
// is X, Y, Z, W, with W the scalar part, which is also RTM's order. Each is packed floats with no
// padding, unlike rtm::vector4f and rtm::quatf, which are 16-byte SIMD registers, so the engine
// converts component by component (see ScriptApi.cpp) rather than copying bytes.
struct ScriptVector2 {
   float x = 0.0f;
   float y = 0.0f;
};

struct ScriptVector3 {
   float x = 0.0f;
   float y = 0.0f;
   float z = 0.0f;
};

struct ScriptQuaternion {
   float x = 0.0f;
   float y = 0.0f;
   float z = 0.0f;
   float w = 1.0f;
};

// An entity's transform, local or world, as one value (Pikzel.Interop.TransformData).
struct ScriptTransform {
   ScriptVector3 translation;
   ScriptQuaternion rotation;
   ScriptVector3 scale = {1.0f, 1.0f, 1.0f};
};

static_assert(sizeof(ScriptVector2) == 8 && sizeof(ScriptVector3) == 12 && sizeof(ScriptQuaternion) == 16, "Script math types must be packed floats, as System.Numerics lays them out");
static_assert(offsetof(ScriptTransform, rotation) == 12 && offsetof(ScriptTransform, scale) == 28 && sizeof(ScriptTransform) == 40, "ScriptTransform must have no padding");

// Whether a transform is relative to the entity's parent (its Transform component) or to the scene.
enum class ScriptSpace : int32_t {
   Local = 0,
   World = 1,
};

// What a native API function is called with, as its first argument: the scene and input the
// script system is running scripts against (see ScriptApi.h). Managed code never looks inside it.
// It holds it only while the engine is inside UpdateScripts, so a script cannot call the engine
// at any other time.
struct ScriptContext;

// The engine functions managed code can call (Pikzel.Interop.NativeApi).
//
// Entities are passed as a uint64_t script handle: the entity's own handle (Entity::GetHandle)
// in the low 32 bits, and the script system's session number in the high 32 (see ScriptSystem.h),
// so a handle kept from an earlier play, or another scene, is recognised as stale. Zero is the
// null handle. Functions given a stale handle log it, and return 0 (false) without touching
// anything; those that read something leave their outputs as they were.
struct NativeApi {
   // Logs a message to the application logger.
   void (*log)(ScriptLogLevel level, const char* message, int32_t length);
   // A trivial function for testing the managed->native direction.
   int32_t (*multiply)(int32_t a, int32_t b);

   // Entities. getEntityName gives the entity's Name (empty if it has none) as a pointer to
   // the engine's own copy, which is valid until the scene changes: the caller copies it at once.
   int32_t (*isEntityValid)(ScriptContext* context, uint64_t entity);
   int32_t (*getEntityName)(ScriptContext* context, uint64_t entity, const char** name, int32_t* length);
   // The first entity with the given Name, or 0. A linear search: for finding things once, in
   // OnCreate, not every frame.
   uint64_t (*findEntityByName)(ScriptContext* context, const char* name, int32_t length);

   // Transforms.
   int32_t (*getTransform)(ScriptContext* context, uint64_t entity, ScriptSpace space, ScriptTransform* transform);
   int32_t (*setTransform)(ScriptContext* context, uint64_t entity, ScriptSpace space, const ScriptTransform* transform);

   // Input actions, by name (see Input/InputMap.h). An action the project does not define reads
   // as nothing.
   int32_t (*isActionDown)(ScriptContext* context, const char* action, int32_t length);
   int32_t (*isActionPressed)(ScriptContext* context, const char* action, int32_t length);
   int32_t (*isActionReleased)(ScriptContext* context, const char* action, int32_t length);
   float (*getActionAxis)(ScriptContext* context, const char* action, int32_t length);
   void (*getActionAxis2D)(ScriptContext* context, const char* action, int32_t length, ScriptVector2* value);
};

// A script instance to create: on entity, of the class named className (a C# type's full name).
struct ScriptCreate {
   uint64_t entity = 0;
   const char* className = nullptr;
   int32_t classNameLength = 0;
   int32_t reserved = 0; // makes the padding the compilers would add explicit
};

// One frame's work for the managed side, given to UpdateScripts in a single call (see "Batching"
// in docs/Scripting.md). Instances are destroyed, then created, then updated: an instance
// created this frame is also updated this frame.
struct ScriptUpdate {
   ScriptContext* context = nullptr;
   const uint64_t* destroyed = nullptr;
   const ScriptCreate* created = nullptr;
   const uint64_t* updated = nullptr;
   int32_t destroyedCount = 0;
   int32_t createdCount = 0;
   int32_t updatedCount = 0;
   // How far the clock advanced this frame, and since play started, in seconds (Pikzel.Time).
   float deltaTime = 0.0f;
   float elapsedTime = 0.0f;
   int32_t reserved = 0;
};

// Receives the script classes found in a game assembly, one call per class (see
// ManagedApi::getScriptClasses).
using ScriptClassReceiver = void (*)(void* receiver, const char* className, int32_t length);

// The managed functions the engine can call (Pikzel.Interop.ManagedApi), filled in by
// Initialize. Each returns a ScriptResult, with any other result through an out pointer.
struct ManagedApi {
   // Releases what Initialize set up. The table must not be used afterwards.
   ScriptResult (*shutdown)();

   // Boundary checks, used by tests, and as small examples of each kind of call.
   ScriptResult (*add)(int32_t a, int32_t b, int32_t* result);
   ScriptResult (*multiplyThroughNative)(int32_t a, int32_t b, int32_t* result);
   ScriptResult (*log)(ScriptLogLevel level, const char* message, int32_t length);
   ScriptResult (*throwException)(const char* message, int32_t length);

   // Loads a game's script assembly (a UTF-8 path) into a collectible AssemblyLoadContext of its
   // own, releasing the one loaded before. No script instances may exist.
   ScriptResult (*loadGameAssembly)(const char* path, int32_t length);
   // Calls receive once for each script class in the game assembly: every public, non-abstract
   // subclass of Pikzel.Script with a parameterless constructor.
   ScriptResult (*getScriptClasses)(void* receiver, ScriptClassReceiver receive);
   // Runs one frame of scripts (see ScriptUpdate). An exception in a script does not fail the
   // call: the instance is disabled and the rest carry on.
   ScriptResult (*updateScripts)(const ScriptUpdate* update);
};

// The size of every type shared across the boundary, and the offsets most likely to differ, for
// Initialize to check against its own. Every field is an int32_t, so the struct itself cannot
// be laid out differently.
struct InteropLayout {
   int32_t nativeApiSize = sizeof(NativeApi);
   int32_t managedApiSize = sizeof(ManagedApi);
   int32_t vector2Size = sizeof(ScriptVector2);
   int32_t vector3Size = sizeof(ScriptVector3);
   int32_t quaternionSize = sizeof(ScriptQuaternion);
   int32_t transformSize = sizeof(ScriptTransform);
   int32_t transformRotationOffset = offsetof(ScriptTransform, rotation);
   int32_t transformScaleOffset = offsetof(ScriptTransform, scale);
   int32_t createSize = sizeof(ScriptCreate);
   int32_t updateSize = sizeof(ScriptUpdate);
   int32_t updateDeltaTimeOffset = offsetof(ScriptUpdate, deltaTime);
};

// The managed entry point fetched through hostfxr (Pikzel.Interop.Bootstrap.Initialize). Every
// other managed function comes back in the ManagedApi table it fills in.
using ManagedInitializeFn = ScriptResult (*)(const InteropLayout* layout, const NativeApi* nativeApi, ManagedApi* managedApi);

}
