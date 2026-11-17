#pragma once

#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scripting/ScriptInterop.h"

#include <cstdint>
#include <unordered_set>

// The engine API that C# scripts call (the entity, transform and input functions of NativeApi),
// and the context it works in. Internal to src/Pikzel/Scripting: the script system makes the
// context, and the script host puts the functions in the table it gives managed code.
namespace Pikzel {

class InputMap;
class Scene;

// What the native API functions work on (ScriptContext in ScriptInterop.h is this). The script
// system makes one on the stack for each UpdateScripts call, and managed code hands it back with
// each call into the engine, so the functions need no global state to find the scene.
struct ScriptContext {
   Scene& scene;
   const InputMap& actions;
   // The script system's session (see ScriptSystem.h): script handles from any other session
   // are stale.
   uint32_t session = 0;
   // The stale handles already reported, so that a script using one every frame logs it once.
   std::unordered_set<uint64_t>& reportedStaleHandles;
};

// A script handle for entity in the given session, and back. FromScriptHandle returns null for a
// handle from another session, or to an entity that no longer exists.
uint64_t ToScriptHandle(Entity entity, uint32_t session);
Entity FromScriptHandle(const ScriptContext& context, uint64_t handle);

// Fills in the entity, transform and input functions of api.
void SetScriptApiFunctions(NativeApi& api);

}
