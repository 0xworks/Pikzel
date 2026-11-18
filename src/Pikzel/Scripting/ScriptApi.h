#pragma once

#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scripting/ScriptInterop.h"

#include <cstdint>
#include <set>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// The engine API that C# scripts call (the functions of NativeApi), and the context it works in.
// Internal to src/Pikzel/Scripting: the script system makes the context, and the script host puts
// the functions in the table it gives managed code. ScriptApi.cpp has the entity, transform and
// input functions; ScriptPhysicsApi.cpp the physics ones.
namespace Pikzel {

class InputMap;
class PhysicsWorld;
class Scene;

// What the native API functions work on (ScriptContext in ScriptInterop.h is this). The script
// system makes one on the stack for each call into managed code, and managed code hands it back
// with each call into the engine, so the functions need no global state to find the scene.
struct ScriptContext {
   Scene& scene;
   const InputMap& actions;
   PhysicsWorld& physics;
   // The script system's session (see ScriptSystem.h): script handles from any other session
   // are stale.
   uint32_t session = 0;
   // The stale handles already reported, so that a script using one every frame logs it once.
   std::unordered_set<uint64_t>& reportedStaleHandles;
   // The components already reported missing, by script handle and kind (see
   // ReportMissingComponent), for the same reason.
   std::set<std::pair<uint64_t, int32_t>>& reportedMissingComponents;
   // Entities scripts have asked to destroy during this call. The script system destroys them
   // once the call returns, so that nothing disappears in the middle of a batch.
   std::vector<Entity>& pendingDestroys;
   // Reused by queries that find many entities, so that they do not allocate every call.
   std::vector<Entity>& queryResults;
};

// A script handle for entity in the given session, and back. FromScriptHandle returns null for a
// handle from another session, or to an entity that no longer exists.
uint64_t ToScriptHandle(Entity entity, uint32_t session);
Entity FromScriptHandle(const ScriptContext& context, uint64_t handle);

// Fills in the entity, transform and input functions of api.
void SetScriptApiFunctions(NativeApi& api);

// Fills in the physics functions of api: bodies, queries, joints and characters.
void SetScriptPhysicsApiFunctions(NativeApi& api);

// Helpers shared by the API's functions.

// Logs the exception being handled, caught at the boundary while running function. Must be
// called from a catch block. Never throws.
void ReportScriptApiException(std::string_view function) noexcept;

// Whether the context is there; logs if not.
bool IsScriptContextValid(const ScriptContext* context);

// The live entity a handle refers to, or null, having reported a stale handle (once per handle).
Entity ResolveScriptEntity(ScriptContext& context, uint64_t handle);

// Logs, once per entity and kind, that a script asked an entity for a component it does not have.
void ReportMissingComponent(ScriptContext& context, uint64_t handle, int32_t kind, std::string_view component);

// A UTF-8 string from managed code, or false if the pointer and length do not make one.
bool ToScriptStringView(const char* text, int32_t length, std::string_view& view);

}
