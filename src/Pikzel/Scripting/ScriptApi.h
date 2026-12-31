#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Renderer/RenderQuality.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scripting/ScriptComponents.h"
#include "Pikzel/Scripting/ScriptInterop.h"

#include <rtm/types.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <type_traits>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// The engine API that C# scripts call (the functions of NativeApi), and the context it works in.
// Internal to src/Pikzel/Scripting: the script system makes the context, and the script host puts
// the functions in the table it gives managed code. ScriptApi.cpp has the entity, hierarchy,
// prefab, transform, input, camera, audio, debug drawing and time functions; ScriptPhysicsApi.cpp the physics ones;
// ScriptComponentApi.cpp the component ones; ScriptSkeletonApi.cpp the skeleton ones.
namespace Pikzel {

class AnimationSystem;
class AudioSystem;
class CameraSystem;
class ComponentRegistry;
class InputMap;
class PhysicsWorld;
class PrefabLibrary;
class RagdollSystem;
class Scene;
class UiContext;

// The lines scripts have drawn since scripts last started running (see drawLine in NativeApi).
// The script system owns them, and clears them at the start of each frame's scripts.
struct ScriptDebugLines {
   // A limit on lines a frame, so that a script drawing in a runaway loop fills a log line rather
   // than memory. Far more than anything meant to be read on screen.
   static constexpr size_t MaxLines = 100'000;

   std::vector<DebugLine> lines;
   // Whether the limit has been reported, so that a script hitting it every frame logs it once.
   bool isLimitReported = false;
};

// What the native API functions work on (ScriptContext in ScriptInterop.h is this). The script
// system makes one on the stack for each call into managed code, and managed code hands it back
// with each call into the engine, so the functions need no global state to find the scene.
struct ScriptContext {
   Scene& scene;
   const InputMap& actions;
   PhysicsWorld& physics;
   CameraSystem& cameras;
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
   // The components scripts know, at the indices the generated C# wrappers use (see
   // ScriptComponents.h), resolved against the script system's registry.
   std::span<const ScriptComponentBinding> components;
   // The characters' ragdolls, for the ragdoll functions. Null where there are none (a context
   // made outside a World), which they report.
   RagdollSystem* ragdolls = nullptr;
   // Where drawLine adds lines. Null where nothing collects them (a context made outside a script
   // system), in which case lines are refused.
   ScriptDebugLines* debugLines = nullptr;
   // For skeletons' joint names (see ScriptSkeletonApi.cpp). Null where there is none (a context
   // made outside a World), which the skeleton functions that need names report.
   AnimationSystem* animation = nullptr;
   // The world's time scale, which setTimeScale sets (see GameplayContext::timeScale). Null where
   // there is none (a context made outside a World), which setTimeScale reports.
   float* timeScale = nullptr;
   // The world's request to end the game, which requestQuit sets (see
   // GameplayContext::isQuitRequested). Null where there is none (a context made outside a World),
   // which requestQuit reports.
   bool* isQuitRequested = nullptr;
   // Whether the game fills the screen, which getFullscreen reads and setFullscreen sets (see
   // GameplayContext::isFullscreen). Null where there is none (a context made outside a World),
   // which they report.
   bool* isFullscreen = nullptr;
   // How well the game is drawn, which getRenderQuality reads and setRenderQuality sets (see
   // GameplayContext::renderQuality). Null where there is none (a context made outside a World),
   // which they report.
   RenderQuality* renderQuality = nullptr;
   // The scene the game should change to, which requestSceneLoad sets (see
   // GameplayContext::requestedScene). Null where there is none (a context made outside a World),
   // which requestSceneLoad reports.
   AssetId* requestedScene = nullptr;
   // The world's sounds, which the audio functions play AudioEmitters through. Null where there
   // is none (a context made outside a World), which they report.
   AudioSystem* audio = nullptr;
   // What instantiatePrefab loads prefabs into, and the registry it copies their entities with.
   // Null where there are none (a context made outside a script system), which it reports.
   PrefabLibrary* prefabs = nullptr;
   const ComponentRegistry* registry = nullptr;
   // The game's UI, which the UI functions draw into. Null where there is none (a context made
   // outside a World), which they report.
   UiContext* ui = nullptr;
};

// A script handle for entity in the given session, and back. FromScriptHandle returns null for a
// handle from another session, or to an entity that no longer exists.
uint64_t ToScriptHandle(Entity entity, uint32_t session);
Entity FromScriptHandle(const ScriptContext& context, uint64_t handle);

// Fills in the entity, hierarchy, prefab, transform, input, camera, audio, debug drawing and time
// functions of api.
void SetScriptApiFunctions(NativeApi& api);

// Fills in the physics functions of api: bodies, queries and characters.
void SetScriptPhysicsApiFunctions(NativeApi& api);

// Fills in the component functions of api: has, add and remove, the fields, and the Animator's
// inputs and triggers.
void SetScriptComponentApiFunctions(NativeApi& api);

// Fills in the skeleton functions of api: joints by name and index, and their transforms.
void SetScriptSkeletonApiFunctions(NativeApi& api);

// Fills in the UI functions of api: text, rectangles and images.
void SetScriptUiApiFunctions(NativeApi& api);

// Helpers shared by the API's functions.

// Logs the exception being handled, caught at the boundary while running function. Must be
// called from a catch block. Never throws.
void ReportScriptApiException(std::string_view function) noexcept;

// Runs function, returning its result, or failure if it throws, having logged the exception.
// Every API function is called from managed code and must not let an exception escape; this keeps
// each one's body to what it does.
template<typename Function>
auto
CallSafely(const std::string_view name, const std::invoke_result_t<Function> failure, Function&& function) noexcept {
   try {
      return function();
   } catch (...) {
      ReportScriptApiException(name);
      return failure;
   }
}

// The same, for a function that returns nothing.
template<typename Function>
void
CallSafely(const std::string_view name, Function&& function) noexcept {
   try {
      function();
   } catch (...) {
      ReportScriptApiException(name);
   }
}

// Whether the context is there; logs if not.
bool IsScriptContextValid(const ScriptContext* context);

// The live entity a handle refers to, or null, having reported a stale handle (once per handle).
Entity ResolveScriptEntity(ScriptContext& context, uint64_t handle);

// Logs, once per entity and kind, that a script asked an entity for a component it does not have.
void ReportMissingComponent(ScriptContext& context, uint64_t handle, int32_t kind, std::string_view component);

// A UTF-8 string from managed code, or false if the pointer and length do not make one.
bool ToScriptStringView(const char* text, int32_t length, std::string_view& view);

// Reads a joint transform a script passed in. If it is not finite, or its rotation is zero, logs an
// error and returns nothing.
// The rotation is made unit length, unlike an entity's (see FromScriptTransform in ScriptApi.cpp).
// Skinning uses it, where a quaternion that is not quite unit length scales the mesh, and a script
// that integrates rotations itself drifts away from unit length.
std::optional<rtm::vqvf> ReadJointTransform(const ScriptTransform& transform);

}
