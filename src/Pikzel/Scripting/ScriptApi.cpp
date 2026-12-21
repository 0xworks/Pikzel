#include "Pikzel/Scripting/ScriptApi.h"

#include "Pikzel/Core/Log.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Scene/AudioSystem.h"
#include "Pikzel/Scene/CameraSystem.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <exception>
#include <format>
#include <optional>
#include <string>
#include <string_view>

// The engine functions C# scripts call, through NativeApi (see ScriptInterop.h).
//
// Each is called from managed code through a function pointer, so none may let an exception
// escape (see "Exceptions never cross" in docs/Scripting.md): each catches everything, logs it and
// returns the failure value. None trusts what it is given: a null context, a negative length or a
// stale handle is reported and refused, never followed.
namespace Pikzel {

namespace {

// The kind of component the audio functions report missing (see ReportMissingComponent).
// Skeleton's, 103, is ScriptSkeletonApi.cpp's.
constexpr int32_t AudioEmitterComponentKind = 104;


ScriptVector3
ToScriptVector3(const rtm::vector4f vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
}


ScriptQuaternion
ToScriptQuaternion(const rtm::quatf rotation) {
   return {rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)};
}


ScriptTransform
ToScriptTransform(const Transform& transform) {
   return {.translation = ToScriptVector3(transform.Translation), .rotation = ToScriptQuaternion(transform.Rotation), .scale = ToScriptVector3(transform.Scale)};
}


bool
IsFinite(const ScriptTransform& transform) {
   const float values[] = {
      transform.translation.x, transform.translation.y, transform.translation.z,
      transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w,
      transform.scale.x, transform.scale.y, transform.scale.z
   };
   for (const float value : values) {
      if (!std::isfinite(value)) {
         return false;
      }
   }
   return true;
}


// Component by component, as the layouts differ (see ScriptVector3). The rotation is taken as
// given, not normalised, so that a value round-trips exactly; scripts pass unit quaternions, as
// System.Numerics' own rotation functions produce.
Transform
FromScriptTransform(const ScriptTransform& transform) {
   return {
      .Translation = rtm::vector_set(transform.translation.x, transform.translation.y, transform.translation.z),
      .Rotation = rtm::quat_set(transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w),
      .Scale = rtm::vector_set(transform.scale.x, transform.scale.y, transform.scale.z),
   };
}


int32_t
IsEntityValid(ScriptContext* context, const uint64_t entity) {
   try {
      return IsScriptContextValid(context) && !FromScriptHandle(*context, entity).IsNull() ? 1 : 0;
   } catch (...) {
      ReportScriptApiException("IsEntityValid");
      return 0;
   }
}


int32_t
GetEntityName(ScriptContext* context, const uint64_t entity, const char** name, int32_t* length) {
   try {
      if (!IsScriptContextValid(context) || !name || !length) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      const Name* component = context->scene.TryGet<Name>(resolved);
      *name = component ? component->Value.data() : "";
      *length = component ? static_cast<int32_t>(component->Value.size()) : 0;
      return 1;
   } catch (...) {
      ReportScriptApiException("GetEntityName");
      return 0;
   }
}


uint64_t
FindEntityByName(ScriptContext* context, const char* name, const int32_t length) {
   try {
      std::string_view wanted;
      if (!IsScriptContextValid(context) || !ToScriptStringView(name, length, wanted)) {
         return 0;
      }
      Entity found;
      context->scene.Each<const Name>([&](const Entity entity, const Name& entityName) {
         if (found.IsNull() && entityName.Value == wanted) {
            found = entity;
         }
      });
      return found.IsNull() ? 0 : ToScriptHandle(found, context->session);
   } catch (...) {
      ReportScriptApiException("FindEntityByName");
      return 0;
   }
}


// For script fields saved in scenes, which hold entities by Id. A stale handle is not reported:
// a field holding an entity that has since been destroyed is no mistake.
int32_t
GetEntityId(ScriptContext* context, const uint64_t entity, uint64_t* id) {
   try {
      if (!IsScriptContextValid(context) || id == nullptr) {
         return 0;
      }
      const Entity resolved = FromScriptHandle(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      *id = context->scene.Get<const Id>(resolved).Value;
      return 1;
   } catch (...) {
      ReportScriptApiException("GetEntityId");
      return 0;
   }
}


uint64_t
FindEntityById(ScriptContext* context, const uint64_t id) {
   try {
      if (!IsScriptContextValid(context) || id == 0) {
         return 0;
      }
      const Entity found = context->scene.FindEntity(Id{id});
      return found.IsNull() ? 0 : ToScriptHandle(found, context->session);
   } catch (...) {
      ReportScriptApiException("FindEntityById");
      return 0;
   }
}


int32_t
DestroyEntity(ScriptContext* context, const uint64_t entity) {
   try {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      // Deferred until the call into managed code returns (see ScriptContext::pendingDestroys).
      if (!std::ranges::contains(context->pendingDestroys, resolved)) {
         context->pendingDestroys.push_back(resolved);
      }
      return 1;
   } catch (...) {
      ReportScriptApiException("DestroyEntity");
      return 0;
   }
}


int32_t
GetTransform(ScriptContext* context, const uint64_t entity, const ScriptSpace space, ScriptTransform* transform) {
   try {
      if (!IsScriptContextValid(context) || !transform) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      // The world transform is computed now, rather than read from WorldTransform, so that it
      // reflects changes scripts made earlier in the frame (see Scene::ComputeWorldTransform).
      const Scene& scene = context->scene;
      *transform = ToScriptTransform(space == ScriptSpace::World ? scene.ComputeWorldTransform(resolved) : scene.Get<Transform>(resolved));
      return 1;
   } catch (...) {
      ReportScriptApiException("GetTransform");
      return 0;
   }
}


int32_t
SetTransform(ScriptContext* context, const uint64_t entity, const ScriptSpace space, const ScriptTransform* transform) {
   try {
      if (!IsScriptContextValid(context) || !transform) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      if (!IsFinite(*transform)) {
         PKZL_LOG_ERROR("A script set a transform that is not finite (NaN or infinity). It was ignored.");
         return 0;
      }
      Scene& scene = context->scene;
      Transform& local = scene.Get<Transform>(resolved);
      const Transform value = FromScriptTransform(*transform);
      local = space == ScriptSpace::World ? RelativeTransform(value, scene.ComputeParentWorldTransform(resolved), local) : value;
      return 1;
   } catch (...) {
      ReportScriptApiException("SetTransform");
      return 0;
   }
}


int32_t
IsActionDown(ScriptContext* context, const char* action, const int32_t length) {
   try {
      std::string_view name;
      return IsScriptContextValid(context) && ToScriptStringView(action, length, name) && context->actions.IsDown(name) ? 1 : 0;
   } catch (...) {
      ReportScriptApiException("IsActionDown");
      return 0;
   }
}


int32_t
IsActionPressed(ScriptContext* context, const char* action, const int32_t length) {
   try {
      std::string_view name;
      return IsScriptContextValid(context) && ToScriptStringView(action, length, name) && context->actions.IsPressed(name) ? 1 : 0;
   } catch (...) {
      ReportScriptApiException("IsActionPressed");
      return 0;
   }
}


int32_t
IsActionReleased(ScriptContext* context, const char* action, const int32_t length) {
   try {
      std::string_view name;
      return IsScriptContextValid(context) && ToScriptStringView(action, length, name) && context->actions.IsReleased(name) ? 1 : 0;
   } catch (...) {
      ReportScriptApiException("IsActionReleased");
      return 0;
   }
}


float
GetActionAxis(ScriptContext* context, const char* action, const int32_t length) {
   try {
      std::string_view name;
      return IsScriptContextValid(context) && ToScriptStringView(action, length, name) ? context->actions.GetAxis(name) : 0.0f;
   } catch (...) {
      ReportScriptApiException("GetActionAxis");
      return 0.0f;
   }
}


void
GetActionAxis2D(ScriptContext* context, const char* action, const int32_t length, ScriptVector2* value) {
   try {
      std::string_view name;
      if (!value || !IsScriptContextValid(context) || !ToScriptStringView(action, length, name)) {
         return;
      }
      const rtm::float2f axis = context->actions.GetAxis2D(name);
      *value = {axis.x, axis.y};
   } catch (...) {
      ReportScriptApiException("GetActionAxis2D");
   }
}


uint64_t
GetActiveCamera(ScriptContext* context) {
   try {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const Entity camera = context->cameras.GetActiveCamera(context->scene);
      return camera.IsNull() ? 0 : ToScriptHandle(camera, context->session);
   } catch (...) {
      ReportScriptApiException("GetActiveCamera");
      return 0;
   }
}


// The CameraSystem passes over a pushed entity without a Camera until it has one, which may be
// intended (the component is added next), so this only warns.
int32_t
PushCamera(ScriptContext* context, const uint64_t camera) {
   try {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, camera);
      if (resolved.IsNull()) {
         return 0;
      }
      if (!context->scene.Has<Camera>(resolved)) {
         const Name* name = context->scene.TryGet<Name>(resolved);
         PKZL_LOG_WARN("A script pushed entity '{}', which has no Camera, onto the camera stack. It is passed over until it has one.", name ? name->Value : std::string());
      }
      context->cameras.Push(resolved);
      return 1;
   } catch (...) {
      ReportScriptApiException("PushCamera");
      return 0;
   }
}


int32_t
RemoveCamera(ScriptContext* context, const uint64_t camera) {
   try {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      // A destroyed camera cannot be named any more, and need not be: the stack passes over it,
      // and the scene's handles carry a version, so a new entity in its slot is not mistaken for it.
      const Entity resolved = ResolveScriptEntity(*context, camera);
      if (resolved.IsNull()) {
         return 0;
      }
      context->cameras.Remove(resolved);
      return 1;
   } catch (...) {
      ReportScriptApiException("RemoveCamera");
      return 0;
   }
}


// A NaN or infinity reaching the renderer would draw a line across the screen, or nothing, with
// no hint why, so such a line is refused here, where it can be told to the script.
int32_t
DrawLine(ScriptContext* context, const ScriptVector3* from, const ScriptVector3* to, const ScriptColor* color) {
   try {
      if (!IsScriptContextValid(context) || !from || !to || !color || !context->debugLines) {
         return 0;
      }
      const std::array values = {from->x, from->y, from->z, to->x, to->y, to->z, color->r, color->g, color->b, color->a};
      if (!std::ranges::all_of(values, [](const float value) {
             return std::isfinite(value);
          })) {
         return 0;
      }
      ScriptDebugLines& debugLines = *context->debugLines;
      if (debugLines.lines.size() >= ScriptDebugLines::MaxLines) {
         if (!debugLines.isLimitReported) {
            debugLines.isLimitReported = true;
            PKZL_LOG_WARN("Scripts drew more than {} debug lines in one frame. The rest were dropped.", ScriptDebugLines::MaxLines);
         }
         return 0;
      }
      debugLines.lines.push_back({
         .from = rtm::vector_set(from->x, from->y, from->z, 1.0f),
         .to = rtm::vector_set(to->x, to->y, to->z, 1.0f),
         .color = {color->r, color->g, color->b, color->a},
      });
      return 1;
   } catch (...) {
      ReportScriptApiException("DrawLine");
      return 0;
   }
}


// Hierarchy

uint64_t
GetParent(ScriptContext* context, const uint64_t entity) {
   return CallSafely("GetParent", uint64_t{0}, [&]() -> uint64_t {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      return ToScriptHandle(context->scene.GetParent(resolved), context->session);
   });
}


// Scene::SetParent treats a cycle as a programmer error (an assertion), as engine code should
// never ask for one; a script asking for one is a mistake in game code, so it is refused here with
// an error instead. Keeping the world transform is SetParent's own recipe: the Transform that puts
// the entity where it was, under the new parent.
int32_t
SetParent(ScriptContext* context, const uint64_t entity, const uint64_t parent, const int32_t keepWorldTransform) {
   return CallSafely("SetParent", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const Entity child = ResolveScriptEntity(*context, entity);
      const Entity newParent = parent == 0 ? Entity{} : ResolveScriptEntity(*context, parent);
      if (child.IsNull() || (parent != 0 && newParent.IsNull())) {
         return 0;
      }
      Scene& scene = context->scene;
      if (newParent == child || (!newParent.IsNull() && scene.IsAncestorOf(child, newParent))) {
         const Name* name = scene.TryGet<Name>(child);
         PKZL_LOG_ERROR("A script tried to parent entity '{}' to itself or to an entity below it, which would make the hierarchy a cycle. It was ignored.", name ? name->Value : std::string());
         return 0;
      }
      const Transform world = scene.ComputeWorldTransform(child);
      scene.SetParent(child, newParent);
      if (keepWorldTransform != 0) {
         Transform& local = scene.Get<Transform>(child);
         local = RelativeTransform(world, scene.ComputeParentWorldTransform(child), local);
      }
      return 1;
   });
}


int32_t
GetChildren(ScriptContext* context, const uint64_t entity, uint64_t* children, const int32_t capacity) {
   return CallSafely("GetChildren", 0, [&] {
      if (!IsScriptContextValid(context) || capacity < 0 || (!children && capacity > 0)) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      int32_t count = 0;
      context->scene.ForEachChild(resolved, [&](const Entity child) {
         if (count < capacity) {
            children[count] = ToScriptHandle(child, context->session);
         }
         ++count;
      });
      return count;
   });
}


// Prefabs

uint64_t
InstantiatePrefabFromScript(ScriptContext* context, const ScriptGuid* prefab, const uint64_t parent, const ScriptVector3* position, const ScriptQuaternion* rotation) {
   return CallSafely("InstantiatePrefab", uint64_t{0}, [&]() -> uint64_t {
      if (!IsScriptContextValid(context) || !prefab) {
         return 0;
      }
      if (!context->prefabs || !context->registry) {
         PKZL_LOG_ERROR("A script instantiated a prefab where there are no prefabs to instantiate (outside a script system). It was ignored.");
         return 0;
      }
      const Entity parentEntity = parent == 0 ? Entity{} : ResolveScriptEntity(*context, parent);
      if (parent != 0 && parentEntity.IsNull()) {
         return 0;
      }
      if ((position == nullptr) != (rotation == nullptr)) {
         PKZL_CORE_LOG_ERROR("InstantiatePrefab was given a position without a rotation, or a rotation without a position");
         return 0;
      }
      const AssetId id{.High = prefab->high, .Low = prefab->low};
      if (id.IsNull()) {
         PKZL_LOG_ERROR("A script instantiated a Prefab that names no prefab (Prefab.Null): set the script's field in the editor. It was ignored.");
         return 0;
      }
      // Find logs why a prefab cannot be loaded, once.
      const Scene* source = context->prefabs->Find(id);
      if (!source) {
         return 0;
      }
      Scene& scene = context->scene;
      const Entity root = InstantiatePrefab(scene, *context->registry, *source, id, parentEntity);
      if (position) {
         ScriptTransform placed = ToScriptTransform(scene.ComputeWorldTransform(root));
         placed.translation = *position;
         placed.rotation = *rotation;
         if (!IsFinite(placed)) {
            PKZL_LOG_ERROR("A script instantiated a prefab at a position or rotation that is not finite (NaN or infinity). It was left where the prefab puts it.");
         } else {
            Transform& local = scene.Get<Transform>(root);
            local = RelativeTransform(FromScriptTransform(placed), scene.ComputeParentWorldTransform(root), local);
         }
      }
      return ToScriptHandle(root, context->session);
   });
}


// Audio

// The entity, if it is live and has an AudioEmitter and there is an AudioSystem to play it
// through, having reported whichever is missing.
Entity
ResolveEmitter(ScriptContext* context, const uint64_t handle, const std::string_view function) {
   if (!IsScriptContextValid(context)) {
      return {};
   }
   if (!context->audio) {
      PKZL_LOG_ERROR("A script called {} where there is no sound (outside a world). It was ignored.", function);
      return {};
   }
   const Entity entity = ResolveScriptEntity(*context, handle);
   if (entity.IsNull()) {
      return {};
   }
   if (!context->scene.Has<AudioEmitter>(entity)) {
      ReportMissingComponent(*context, handle, AudioEmitterComponentKind, "AudioEmitter");
      return {};
   }
   return entity;
}


int32_t
PlayAudio(ScriptContext* context, const uint64_t entity) {
   return CallSafely("PlayAudio", 0, [&] {
      const Entity emitter = ResolveEmitter(context, entity, "AudioEmitter.Play");
      if (emitter.IsNull()) {
         return 0;
      }
      context->audio->Play(emitter);
      return 1;
   });
}


int32_t
PlayAudioOneShot(ScriptContext* context, const uint64_t entity, const ScriptGuid* clip, const float volume, const float pitch) {
   return CallSafely("PlayAudioOneShot", 0, [&] {
      const Entity emitter = ResolveEmitter(context, entity, "AudioEmitter.PlayOneShot");
      if (emitter.IsNull()) {
         return 0;
      }
      const AssetId clipId = clip != nullptr ? AssetId{.High = clip->high, .Low = clip->low} : AssetId{};
      if (clipId.IsNull()) {
         PKZL_LOG_ERROR("A script played a one-shot of an AudioClip that names no clip (AudioClip.Null): set the script's field in the editor. It was ignored.");
         return 0;
      }
      if (!std::isfinite(volume) || volume < 0.0f || !std::isfinite(pitch) || pitch <= 0.0f) {
         PKZL_LOG_ERROR("A script played a one-shot at a volume of {} and a pitch of {}: the volume must be at least 0 and the pitch above 0. It was ignored.", volume, pitch);
         return 0;
      }
      context->audio->PlayOneShot(emitter, clipId, volume, pitch);
      return 1;
   });
}


int32_t
StopAudio(ScriptContext* context, const uint64_t entity) {
   return CallSafely("StopAudio", 0, [&] {
      const Entity emitter = ResolveEmitter(context, entity, "AudioEmitter.Stop");
      if (emitter.IsNull()) {
         return 0;
      }
      context->audio->Stop(emitter);
      return 1;
   });
}


int32_t
IsAudioPlaying(ScriptContext* context, const uint64_t entity, int32_t* isPlaying) {
   return CallSafely("IsAudioPlaying", 0, [&] {
      const Entity emitter = isPlaying ? ResolveEmitter(context, entity, "AudioEmitter.IsPlaying") : Entity{};
      if (emitter.IsNull()) {
         return 0;
      }
      *isPlaying = context->audio->IsPlaying(emitter) ? 1 : 0;
      return 1;
   });
}


// The bus of that number, if there is one and there is an AudioSystem to set it on, having reported
// whichever is missing.
std::optional<AudioBus>
ResolveAudioBus(ScriptContext* context, const int32_t bus) {
   if (!IsScriptContextValid(context)) {
      return std::nullopt;
   }
   if (!context->audio) {
      PKZL_LOG_ERROR("A script used an audio bus where there is no sound (outside a world). It was ignored.");
      return std::nullopt;
   }
   if (bus < 0 || static_cast<std::size_t>(bus) >= AudioBusCount) {
      PKZL_LOG_ERROR("A script used audio bus {}, which does not exist. It was ignored.", bus);
      return std::nullopt;
   }
   return static_cast<AudioBus>(bus);
}


int32_t
GetAudioBus(ScriptContext* context, const int32_t bus, float* volume, int32_t* isMuted) {
   return CallSafely("GetAudioBus", 0, [&] {
      const std::optional<AudioBus> resolved = volume && isMuted ? ResolveAudioBus(context, bus) : std::nullopt;
      if (!resolved) {
         return 0;
      }
      *volume = context->audio->GetBusVolume(*resolved);
      *isMuted = context->audio->IsBusMuted(*resolved) ? 1 : 0;
      return 1;
   });
}


int32_t
SetAudioBusVolume(ScriptContext* context, const int32_t bus, const float volume) {
   return CallSafely("SetAudioBusVolume", 0, [&] {
      const std::optional<AudioBus> resolved = ResolveAudioBus(context, bus);
      if (!resolved) {
         return 0;
      }
      if (!std::isfinite(volume) || volume < 0.0f) {
         PKZL_LOG_ERROR("A script set the {} bus's volume to {}, which is negative or not finite. It was ignored.", AudioBusNames[GetBusIndex(*resolved)], volume);
         return 0;
      }
      context->audio->SetBusVolume(*resolved, volume);
      return 1;
   });
}


int32_t
SetAudioBusMuted(ScriptContext* context, const int32_t bus, const int32_t isMuted) {
   return CallSafely("SetAudioBusMuted", 0, [&] {
      const std::optional<AudioBus> resolved = ResolveAudioBus(context, bus);
      if (!resolved) {
         return 0;
      }
      context->audio->SetBusMuted(*resolved, isMuted != 0);
      return 1;
   });
}


// Time

int32_t
SetTimeScale(ScriptContext* context, const float timeScale) {
   return CallSafely("SetTimeScale", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      if (!context->timeScale) {
         PKZL_LOG_ERROR("A script set the time scale where there is no clock to scale (outside a world). It was ignored.");
         return 0;
      }
      if (!std::isfinite(timeScale) || timeScale < 0.0f) {
         PKZL_LOG_ERROR("A script set the time scale to {}, which is negative or not finite. It was ignored.", timeScale);
         return 0;
      }
      *context->timeScale = timeScale;
      return 1;
   });
}


// Application

int32_t
RequestQuit(ScriptContext* context) {
   return CallSafely("RequestQuit", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      if (!context->isQuitRequested) {
         PKZL_LOG_ERROR("A script asked to quit where there is no game to end (outside a world). It was ignored.");
         return 0;
      }
      *context->isQuitRequested = true;
      return 1;
   });
}


int32_t
GetFullscreen(ScriptContext* context, int32_t* isFullscreen) {
   return CallSafely("GetFullscreen", 0, [&] {
      if (!IsScriptContextValid(context) || !isFullscreen) {
         return 0;
      }
      if (!context->isFullscreen) {
         PKZL_LOG_ERROR("A script asked whether the game is full screen where there is no game (outside a world).");
         return 0;
      }
      *isFullscreen = *context->isFullscreen ? 1 : 0;
      return 1;
   });
}


int32_t
SetFullscreen(ScriptContext* context, const int32_t isFullscreen) {
   return CallSafely("SetFullscreen", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      if (!context->isFullscreen) {
         PKZL_LOG_ERROR("A script switched full screen where there is no game (outside a world). It was ignored.");
         return 0;
      }
      *context->isFullscreen = isFullscreen != 0;
      return 1;
   });
}


int32_t
GetRenderQuality(ScriptContext* context, int32_t* quality) {
   return CallSafely("GetRenderQuality", 0, [&] {
      if (!IsScriptContextValid(context) || !quality) {
         return 0;
      }
      if (!context->renderQuality) {
         PKZL_LOG_ERROR("A script asked for the render quality where there is no game (outside a world).");
         return 0;
      }
      *quality = static_cast<int32_t>(*context->renderQuality);
      return 1;
   });
}


int32_t
SetRenderQuality(ScriptContext* context, const int32_t quality) {
   return CallSafely("SetRenderQuality", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      if (!context->renderQuality) {
         PKZL_LOG_ERROR("A script set the render quality where there is no game (outside a world). It was ignored.");
         return 0;
      }
      if (quality < 0 || quality >= RenderQualityCount) {
         PKZL_LOG_ERROR("A script set the render quality to {}, which is not a RenderQuality. It was ignored.", quality);
         return 0;
      }
      *context->renderQuality = static_cast<RenderQuality>(quality);
      return 1;
   });
}


int32_t
RequestSceneLoad(ScriptContext* context, const ScriptGuid* scene) {
   return CallSafely("RequestSceneLoad", 0, [&] {
      if (!IsScriptContextValid(context) || !scene) {
         return 0;
      }
      if (!context->requestedScene) {
         PKZL_LOG_ERROR("A script asked to load a scene where there is no game to load it into (outside a world). It was ignored.");
         return 0;
      }
      const AssetId id{.High = scene->high, .Low = scene->low};
      if (id.IsNull()) {
         PKZL_LOG_ERROR("A script loaded a Scene that names no scene (Scene.Null): set the script's field in the editor. It was ignored.");
         return 0;
      }
      *context->requestedScene = id;
      return 1;
   });
}

}


uint64_t
ToScriptHandle(const Entity entity, const uint32_t session) {
   if (entity.IsNull()) {
      return 0;
   }
   return (static_cast<uint64_t>(session) << 32) | entity.GetHandle();
}


Entity
FromScriptHandle(const ScriptContext& context, const uint64_t handle) {
   if (static_cast<uint32_t>(handle >> 32) != context.session) {
      return {};
   }
   // FindEntityByHandle checks the version too, so a handle to a destroyed entity does not find a
   // new entity that has since taken its slot.
   return context.scene.FindEntityByHandle(static_cast<uint32_t>(handle));
}


void
ReportScriptApiException(const std::string_view function) noexcept {
   // Logging itself may throw (it allocates), and there is nothing to be done about that, so it is
   // swallowed.
   try {
      throw;
   } catch (const std::exception& exception) {
      try {
         PKZL_CORE_LOG_ERROR("Script API {} failed: {}", function, exception.what());
      } catch (...) {
      }
   } catch (...) {
      try {
         PKZL_CORE_LOG_ERROR("Script API {} failed", function);
      } catch (...) {
      }
   }
}


bool
ToScriptStringView(const char* text, const int32_t length, std::string_view& view) {
   if (length < 0 || (!text && length > 0)) {
      PKZL_CORE_LOG_ERROR("Script API was given a string with an invalid length ({})", length);
      return false;
   }
   view = std::string_view(text, static_cast<size_t>(length));
   return true;
}


bool
IsScriptContextValid(const ScriptContext* context) {
   if (!context) {
      // Managed code checks before it calls, so this is a mistake in Pikzel.Managed.
      PKZL_CORE_LOG_ERROR("Script API called with no context: the engine API is only available while scripts run");
      return false;
   }
   return true;
}


Entity
ResolveScriptEntity(ScriptContext& context, const uint64_t handle) {
   const Entity entity = FromScriptHandle(context, handle);
   if (entity.IsNull() && handle != 0 && context.reportedStaleHandles.insert(handle).second) {
      PKZL_LOG_ERROR("A script used a stale entity handle ({:016x}): the entity was destroyed, or belongs to an earlier play. The call was ignored.", handle);
   }
   return entity;
}


void
ReportMissingComponent(ScriptContext& context, const uint64_t handle, const int32_t kind, const std::string_view component) {
   if (context.reportedMissingComponents.insert({handle, kind}).second) {
      const Name* name = context.scene.TryGet<Name>(FromScriptHandle(context, handle));
      PKZL_LOG_ERROR("A script used entity '{}' as a {}, which it does not have. The call was ignored.", name ? name->Value : std::string(), component);
   }
}


void
SetScriptApiFunctions(NativeApi& api) {
   api.isEntityValid = &IsEntityValid;
   api.getEntityName = &GetEntityName;
   api.findEntityByName = &FindEntityByName;
   api.destroyEntity = &DestroyEntity;
   api.getEntityId = &GetEntityId;
   api.findEntityById = &FindEntityById;
   api.getTransform = &GetTransform;
   api.setTransform = &SetTransform;
   api.isActionDown = &IsActionDown;
   api.isActionPressed = &IsActionPressed;
   api.isActionReleased = &IsActionReleased;
   api.getActionAxis = &GetActionAxis;
   api.getActionAxis2D = &GetActionAxis2D;
   api.getActiveCamera = &GetActiveCamera;
   api.pushCamera = &PushCamera;
   api.removeCamera = &RemoveCamera;
   api.drawLine = &DrawLine;
   api.setTimeScale = &SetTimeScale;
   api.requestQuit = &RequestQuit;
   api.getFullscreen = &GetFullscreen;
   api.setFullscreen = &SetFullscreen;
   api.getRenderQuality = &GetRenderQuality;
   api.setRenderQuality = &SetRenderQuality;
   api.requestSceneLoad = &RequestSceneLoad;
   api.getParent = &GetParent;
   api.setParent = &SetParent;
   api.getChildren = &GetChildren;
   api.instantiatePrefab = &InstantiatePrefabFromScript;
   api.playAudio = &PlayAudio;
   api.playAudioOneShot = &PlayAudioOneShot;
   api.stopAudio = &StopAudio;
   api.isAudioPlaying = &IsAudioPlaying;
   api.getAudioBus = &GetAudioBus;
   api.setAudioBusVolume = &SetAudioBusVolume;
   api.setAudioBusMuted = &SetAudioBusMuted;
}

}
