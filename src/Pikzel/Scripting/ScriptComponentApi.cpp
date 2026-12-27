#include "Pikzel/Scripting/ScriptApi.h"

#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

// The component functions C# scripts call, through NativeApi (see ScriptInterop.h): whether an
// entity has a component, adding and removing one, its fields, and the Animator's graph inputs.
//
// The field functions are generic: one get and one set for each kind of value, written once, for
// every registered component, the engine's and a game's alike. They know a component only through
// its ComponentDescription (see Scene/ComponentRegistry.h), as the serializer and the editor's
// properties panel do: tryGet finds it on an entity, and a field's access function finds the field
// in it. Which component and which field come as two indices into the table the script system
// resolved when it was made (ScriptContext::components), so nothing is looked up by name here.
//
// Like the rest of the API, nothing given is trusted: an index out of range, a field of another
// type than the function handles, a stale entity, an entity without the component, a field that
// is not editable, a value that is not finite: each is reported and refused, never followed.
namespace Pikzel {

namespace {

// Kinds of component reported missing (see ReportMissingComponent): a table component by its
// index past this, and those with functions of their own.
constexpr int32_t TableComponentKind = 1000;
constexpr int32_t AnimatorComponentKind = 101;
constexpr int32_t FootPlacementComponentKind = 105;
constexpr int32_t MeshInstanceComponentKind = 106;

// More submeshes than any mesh has: a script's submesh index past it is a mistake, which would
// otherwise make a list of that length.
constexpr int32_t MaxSubmeshCount = 1024;


// What a field function is about to do with a field.
enum class Access {
   Read,
   Write,
};


// The component's binding at index, or null, having reported a bad index. The managed side only
// passes indices from the generated table, so a bad one is a mistake in Pikzel.Managed.
const ScriptComponentBinding*
FindBinding(const ScriptContext& context, const int32_t component) {
   if (component < 0 || static_cast<size_t>(component) >= context.components.size()) {
      PKZL_CORE_LOG_ERROR("Script API was given component index {}, of {}", component, context.components.size());
      return nullptr;
   }
   return &context.components[static_cast<size_t>(component)];
}


// The live entity's component, or null, having reported why not: a stale handle, a component this
// program does not register, or an entity without it.
void*
ResolveComponent(ScriptContext& context, const uint64_t handle, const int32_t component, const ScriptComponentBinding& binding) {
   const Entity entity = ResolveScriptEntity(context, handle);
   if (entity.IsNull()) {
      return nullptr;
   }
   if (binding.component == nullptr) {
      ReportMissingComponent(context, handle, TableComponentKind + component, std::format("{} (which this program does not register)", binding.name));
      return nullptr;
   }
   void* object = binding.component->tryGet(context.scene, entity);
   if (object == nullptr) {
      ReportMissingComponent(context, handle, TableComponentKind + component, binding.name);
   }
   return object;
}


// Finds the field the indices name on the entity's component, checks it holds one of types and,
// for a write, that it may be changed, and calls use(field, component) with it. Returns 0, having
// reported why, if any of that fails, and otherwise what use returns.
template<typename Use>
int32_t
UseField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const Access access, const std::initializer_list<FieldType> types, Use&& use) {
   if (!IsScriptContextValid(context)) {
      return 0;
   }
   const ScriptComponentBinding* binding = FindBinding(*context, component);
   if (binding == nullptr) {
      return 0;
   }
   void* object = ResolveComponent(*context, entity, component, *binding);
   if (object == nullptr) {
      return 0;
   }
   if (field < 0 || static_cast<size_t>(field) >= binding->fields.size()) {
      PKZL_CORE_LOG_ERROR("Script API was given field index {} of {}, which has {}", field, binding->name, binding->fields.size());
      return 0;
   }
   const FieldDescription& description = *binding->fields[static_cast<size_t>(field)];
   if (!std::ranges::contains(types, description.type)) {
      PKZL_CORE_LOG_ERROR("Script API was asked for {}.{} as the wrong type: it is a {}", binding->name, description.name, GetFieldTypeName(description.type));
      return 0;
   }
   if (access == Access::Write && !description.settings.isEditable) {
      PKZL_LOG_ERROR("A script set {}.{}, which is read only. It was ignored.", binding->name, description.name);
      return 0;
   }
   return use(description, object);
}


bool
IsFinite(const std::initializer_list<float> values) {
   return std::ranges::all_of(values, [](const float value) {
      return std::isfinite(value);
   });
}


int32_t
RefuseNotFinite(const FieldDescription& field) {
   PKZL_LOG_ERROR("A script set {} to a value that is not finite (NaN or infinity). It was ignored.", field.name);
   return 0;
}


// Components

int32_t
HasComponent(ScriptContext* context, const uint64_t entity, const int32_t component) {
   return CallSafely("HasComponent", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const ScriptComponentBinding* binding = FindBinding(*context, component);
      const Entity resolved = binding ? ResolveScriptEntity(*context, entity) : Entity{};
      // Asking is not using: a missing component, or one the program does not register, is not
      // reported.
      return !resolved.IsNull() && binding->component != nullptr && binding->component->has(context->scene, resolved) ? 1 : 0;
   });
}


int32_t
AddComponent(ScriptContext* context, const uint64_t entity, const int32_t component) {
   return CallSafely("AddComponent", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const ScriptComponentBinding* binding = FindBinding(*context, component);
      const Entity resolved = binding ? ResolveScriptEntity(*context, entity) : Entity{};
      if (resolved.IsNull()) {
         return 0;
      }
      const ComponentDescription* description = binding->component;
      if (description == nullptr || description->add == nullptr) {
         PKZL_LOG_ERROR("A script added a {} to an entity, which {}. It was ignored.", binding->name, description ? "every entity has already" : "this program does not register");
         return 0;
      }
      // Adding one it has already would replace it, losing its settings; Add<T> gives the one
      // there is instead, as C++ code would check first.
      if (!description->has(context->scene, resolved)) {
         description->add(context->scene, resolved);
      }
      return 1;
   });
}


int32_t
RemoveComponent(ScriptContext* context, const uint64_t entity, const int32_t component) {
   return CallSafely("RemoveComponent", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const ScriptComponentBinding* binding = FindBinding(*context, component);
      const Entity resolved = binding ? ResolveScriptEntity(*context, entity) : Entity{};
      const ComponentDescription* description = binding ? binding->component : nullptr;
      if (resolved.IsNull() || description == nullptr || !description->has(context->scene, resolved)) {
         return 0;
      }
      if (description->remove == nullptr) {
         PKZL_LOG_ERROR("A script removed an entity's {}, which every entity has. It was ignored.", binding->name);
         return 0;
      }
      description->remove(context->scene, resolved);
      return 1;
   });
}


// Fields

int32_t
GetBoolField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, int32_t* value) {
   return CallSafely("GetBoolField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Bool}, [&](const FieldDescription& description, void* object) {
         *value = description.Get<bool>(object) ? 1 : 0;
         return 1;
      });
   });
}


int32_t
SetBoolField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const int32_t value) {
   return CallSafely("SetBoolField", 0, [&] {
      return UseField(context, entity, component, field, Access::Write, {FieldType::Bool}, [&](const FieldDescription& description, void* object) {
         description.Get<bool>(object) = value != 0;
         return 1;
      });
   });
}


int32_t
GetFloatField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, float* value) {
   return CallSafely("GetFloatField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Float}, [&](const FieldDescription& description, void* object) {
         *value = description.Get<float>(object);
         return 1;
      });
   });
}


int32_t
SetFloatField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const float value) {
   return CallSafely("SetFloatField", 0, [&] {
      return UseField(context, entity, component, field, Access::Write, {FieldType::Float}, [&](const FieldDescription& description, void* object) {
         if (!std::isfinite(value)) {
            return RefuseNotFinite(description);
         }
         description.Get<float>(object) = value;
         return 1;
      });
   });
}


int32_t
GetUint32Field(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, uint32_t* value) {
   return CallSafely("GetUint32Field", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Uint32}, [&](const FieldDescription& description, void* object) {
         *value = description.Get<uint32_t>(object);
         return 1;
      });
   });
}


int32_t
SetUint32Field(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const uint32_t value) {
   return CallSafely("SetUint32Field", 0, [&] {
      return UseField(context, entity, component, field, Access::Write, {FieldType::Uint32}, [&](const FieldDescription& description, void* object) {
         description.Get<uint32_t>(object) = value;
         return 1;
      });
   });
}


// A Vector3 field holds an rtm::vector4f, with w unused; a Float3 three floats. Both are a
// Vector3 to scripts, converted component by component (see "Math across the boundary" in
// docs/Scripting.md).
int32_t
GetVector3Field(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, ScriptVector3* value) {
   return CallSafely("GetVector3Field", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Vector3, FieldType::Float3}, [&](const FieldDescription& description, void* object) {
         if (description.type == FieldType::Float3) {
            const std::array<float, 3>& vector = description.Get<std::array<float, 3>>(object);
            *value = {vector[0], vector[1], vector[2]};
         } else {
            const rtm::vector4f vector = description.Get<rtm::vector4f>(object);
            *value = {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
         }
         return 1;
      });
   });
}


int32_t
SetVector3Field(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const ScriptVector3* value) {
   return CallSafely("SetVector3Field", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Write, {FieldType::Vector3, FieldType::Float3}, [&](const FieldDescription& description, void* object) {
         if (!IsFinite({value->x, value->y, value->z})) {
            return RefuseNotFinite(description);
         }
         if (description.type == FieldType::Float3) {
            description.Get<std::array<float, 3>>(object) = {value->x, value->y, value->z};
         } else {
            description.Get<rtm::vector4f>(object) = rtm::vector_set(value->x, value->y, value->z);
         }
         return 1;
      });
   });
}


int32_t
GetQuaternionField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, ScriptQuaternion* value) {
   return CallSafely("GetQuaternionField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Quaternion}, [&](const FieldDescription& description, void* object) {
         const rtm::quatf rotation = description.Get<rtm::quatf>(object);
         *value = {rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)};
         return 1;
      });
   });
}


// As given, not normalised, as transforms are: scripts pass unit quaternions (see ScriptApi.cpp).
int32_t
SetQuaternionField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const ScriptQuaternion* value) {
   return CallSafely("SetQuaternionField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Write, {FieldType::Quaternion}, [&](const FieldDescription& description, void* object) {
         if (!IsFinite({value->x, value->y, value->z, value->w})) {
            return RefuseNotFinite(description);
         }
         description.Get<rtm::quatf>(object) = rtm::quat_set(value->x, value->y, value->z, value->w);
         return 1;
      });
   });
}


int32_t
GetEnumField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, int64_t* value) {
   return CallSafely("GetEnumField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Enum}, [&](const FieldDescription& description, void* object) {
         *value = description.GetEnum(object);
         return 1;
      });
   });
}


// Only one of the enum's named values: a C# enum can be cast from any number, and a C++ switch
// over the enum would not expect one it does not name.
int32_t
SetEnumField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const int64_t value) {
   return CallSafely("SetEnumField", 0, [&] {
      return UseField(context, entity, component, field, Access::Write, {FieldType::Enum}, [&](const FieldDescription& description, void* object) {
         if (description.GetEnumName(value).empty()) {
            PKZL_LOG_ERROR("A script set {} to {}, which is none of its values. It was ignored.", description.name, value);
            return 0;
         }
         description.SetEnum(object, value);
         return 1;
      });
   });
}


int32_t
GetAssetField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, ScriptGuid* value) {
   return CallSafely("GetAssetField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Guid}, [&](const FieldDescription& description, void* object) {
         const Guid guid = description.Get<Guid>(object);
         *value = {.high = guid.High, .low = guid.Low};
         return 1;
      });
   });
}


// Any Guid is taken: whether it names an asset of the right type is for whatever uses the field to
// find out, as when one is typed into a scene file.
int32_t
SetAssetField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const ScriptGuid* value) {
   return CallSafely("SetAssetField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Write, {FieldType::Guid}, [&](const FieldDescription& description, void* object) {
         description.Get<Guid>(object) = Guid{.High = value->high, .Low = value->low};
         return 1;
      });
   });
}


// An entity field holds the entity's Id, which is saved with the scene, rather than its handle,
// which is not (see Scene/Components/Identity.h). Scripts see an Entity, so the two are converted
// here: an Id that no entity has, its entity since destroyed, reads as no entity.
int32_t
GetEntityField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, uint64_t* value) {
   return CallSafely("GetEntityField", 0, [&] {
      return value == nullptr ? 0 : UseField(context, entity, component, field, Access::Read, {FieldType::Id}, [&](const FieldDescription& description, void* object) {
         const Id id = description.Get<Id>(object);
         *value = id.Value == 0 ? 0 : ToScriptHandle(context->scene.FindEntity(id), context->session);
         return 1;
      });
   });
}


int32_t
SetEntityField(ScriptContext* context, const uint64_t entity, const int32_t component, const int32_t field, const uint64_t value) {
   return CallSafely("SetEntityField", 0, [&] {
      return UseField(context, entity, component, field, Access::Write, {FieldType::Id}, [&](const FieldDescription& description, void* object) {
         Id id;
         if (value != 0) {
            const Entity target = ResolveScriptEntity(*context, value);
            if (target.IsNull()) {
               return 0;
            }
            id = context->scene.Get<const Id>(target);
         }
         description.Get<Id>(object) = id;
         return 1;
      });
   });
}


// The Animator

// The entity's Animator and the name given, or null, having reported why.
Animator*
ResolveAnimator(ScriptContext* context, const uint64_t handle, const char* name, const int32_t length, std::string_view& view) {
   if (!IsScriptContextValid(context) || !ToScriptStringView(name, length, view)) {
      return nullptr;
   }
   const Entity entity = ResolveScriptEntity(*context, handle);
   if (entity.IsNull()) {
      return nullptr;
   }
   Animator* animator = context->scene.TryGet<Animator>(entity);
   if (animator == nullptr) {
      ReportMissingComponent(*context, handle, AnimatorComponentKind, "Animator");
   }
   return animator;
}


// The value set for name in one of the Animator's maps, or null. The maps are keyed by
// std::string, so the name is copied into one to look it up; an input's name is short enough to
// fit in the string itself (the small string optimisation), so that does not allocate.
template<typename Map>
typename Map::mapped_type*
FindInput(Map& map, const std::string& name) {
   const auto found = map.find(name);
   return found == map.end() ? nullptr : &found->second;
}


int32_t
GetAnimatorFloat(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, float* value) {
   return CallSafely("GetAnimatorFloat", 0, [&] {
      std::string_view input;
      Animator* animator = value ? ResolveAnimator(context, entity, name, length, input) : nullptr;
      const float* found = animator ? FindInput(animator->Inputs, std::string(input)) : nullptr;
      if (found == nullptr) {
         return 0;
      }
      *value = *found;
      return 1;
   });
}


int32_t
SetAnimatorFloat(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, const float value) {
   return CallSafely("SetAnimatorFloat", 0, [&] {
      std::string_view input;
      Animator* animator = ResolveAnimator(context, entity, name, length, input);
      if (animator == nullptr || !std::isfinite(value)) {
         return 0;
      }
      animator->Inputs.insert_or_assign(std::string(input), value);
      return 1;
   });
}


int32_t
GetAnimatorVector3(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, ScriptVector3* value) {
   return CallSafely("GetAnimatorVector3", 0, [&] {
      std::string_view input;
      Animator* animator = value ? ResolveAnimator(context, entity, name, length, input) : nullptr;
      const rtm::vector4f* found = animator ? FindInput(animator->Vector3Inputs, std::string(input)) : nullptr;
      if (found == nullptr) {
         return 0;
      }
      *value = {rtm::vector_get_x(*found), rtm::vector_get_y(*found), rtm::vector_get_z(*found)};
      return 1;
   });
}


int32_t
SetAnimatorVector3(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, const ScriptVector3* value) {
   return CallSafely("SetAnimatorVector3", 0, [&] {
      std::string_view input;
      Animator* animator = value ? ResolveAnimator(context, entity, name, length, input) : nullptr;
      if (animator == nullptr || !IsFinite({value->x, value->y, value->z})) {
         return 0;
      }
      const rtm::vector4f vector = rtm::vector_set(value->x, value->y, value->z);
      animator->Vector3Inputs.insert_or_assign(std::string(input), vector);
      return 1;
   });
}


int32_t
GetAnimatorQuaternion(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, ScriptQuaternion* value) {
   return CallSafely("GetAnimatorQuaternion", 0, [&] {
      std::string_view input;
      Animator* animator = value ? ResolveAnimator(context, entity, name, length, input) : nullptr;
      const rtm::quatf* found = animator ? FindInput(animator->QuaternionInputs, std::string(input)) : nullptr;
      if (found == nullptr) {
         return 0;
      }
      *value = {rtm::quat_get_x(*found), rtm::quat_get_y(*found), rtm::quat_get_z(*found), rtm::quat_get_w(*found)};
      return 1;
   });
}


int32_t
SetAnimatorQuaternion(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, const ScriptQuaternion* value) {
   return CallSafely("SetAnimatorQuaternion", 0, [&] {
      std::string_view input;
      Animator* animator = value ? ResolveAnimator(context, entity, name, length, input) : nullptr;
      if (animator == nullptr || !IsFinite({value->x, value->y, value->z, value->w})) {
         return 0;
      }
      // Kept as set: the animation system normalises Quaternion inputs when it uses them.
      const rtm::quatf rotation = rtm::quat_set(value->x, value->y, value->z, value->w);
      animator->QuaternionInputs.insert_or_assign(std::string(input), rotation);
      return 1;
   });
}


int32_t
GetAnimatorCurve(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, float* value) {
   return CallSafely("GetAnimatorCurve", 0, [&] {
      std::string_view curve;
      const Animator* animator = value ? ResolveAnimator(context, entity, name, length, curve) : nullptr;
      const std::optional<float> found = animator ? FindCurveValue(animator->Curves, curve) : std::nullopt;
      if (!found) {
         return 0;
      }
      *value = *found;
      return 1;
   });
}


int32_t
FireAnimatorTrigger(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length) {
   return CallSafely("FireAnimatorTrigger", 0, [&] {
      std::string_view trigger;
      Animator* animator = ResolveAnimator(context, entity, name, length, trigger);
      if (animator == nullptr) {
         return 0;
      }
      // The animation system clears the list once the graph has seen it, in the same frame.
      animator->Triggers.emplace_back(trigger);
      return 1;
   });
}


int32_t
SetAnimatorTarget(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, const uint64_t target) {
   return CallSafely("SetAnimatorTarget", 0, [&] {
      std::string_view input;
      Animator* animator = ResolveAnimator(context, entity, name, length, input);
      if (animator == nullptr) {
         return 0;
      }
      if (target == 0) {
         animator->Targets.erase(std::string(input));
         return 1;
      }
      const Entity resolved = ResolveScriptEntity(*context, target);
      if (resolved.IsNull()) {
         return 0;
      }
      animator->Targets.insert_or_assign(std::string(input), context->scene.Get<const Id>(resolved));
      return 1;
   });
}


int32_t
SetAnimatorWarpTarget(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, const ScriptVector3* position, const ScriptQuaternion* rotation) {
   return CallSafely("SetAnimatorWarpTarget", 0, [&] {
      std::string_view window;
      Animator* animator = ResolveAnimator(context, entity, name, length, window);
      if (animator == nullptr) {
         return 0;
      }
      if (position == nullptr) {
         animator->WarpTargets.erase(std::string(window));
         return 1;
      }
      if (rotation == nullptr || !IsFinite({position->x, position->y, position->z, rotation->x, rotation->y, rotation->z, rotation->w})) {
         return 0;
      }
      // Normalized by the animation system when it is used, as a Quaternion input is.
      const Transform target{.Translation = rtm::vector_set(position->x, position->y, position->z), .Rotation = rtm::quat_set(rotation->x, rotation->y, rotation->z, rotation->w)};
      animator->WarpTargets.insert_or_assign(std::string(window), target);
      return 1;
   });
}


int32_t
SetAnimatorTargetTransform(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length, const ScriptVector3* position, const ScriptQuaternion* rotation) {
   return CallSafely("SetAnimatorTargetTransform", 0, [&] {
      std::string_view input;
      Animator* animator = ResolveAnimator(context, entity, name, length, input);
      if (animator == nullptr) {
         return 0;
      }
      if (position == nullptr) {
         animator->TargetTransforms.erase(std::string(input));
         return 1;
      }
      if (rotation == nullptr || !IsFinite({position->x, position->y, position->z, rotation->x, rotation->y, rotation->z, rotation->w})) {
         return 0;
      }
      const Transform target{.Translation = rtm::vector_set(position->x, position->y, position->z), .Rotation = rtm::quat_normalize(rtm::quat_set(rotation->x, rotation->y, rotation->z, rotation->w))};
      animator->TargetTransforms.insert_or_assign(std::string(input), target);
      return 1;
   });
}


int32_t
SetFootPlacementTarget(ScriptContext* context, const uint64_t handle, const int32_t leg, const ScriptVector3* position, const ScriptQuaternion* rotation, const float weight) {
   return CallSafely("SetFootPlacementTarget", 0, [&] {
      if (!IsScriptContextValid(context) || position == nullptr || rotation == nullptr) {
         return 0;
      }
      const Entity entity = ResolveScriptEntity(*context, handle);
      if (entity.IsNull()) {
         return 0;
      }
      FootPlacement* placement = context->scene.TryGet<FootPlacement>(entity);
      if (placement == nullptr) {
         ReportMissingComponent(*context, handle, FootPlacementComponentKind, "FootPlacement");
         return 0;
      }
      if (leg < 0 || static_cast<size_t>(leg) >= placement->Legs.size() || !IsFinite({position->x, position->y, position->z, rotation->x, rotation->y, rotation->z, rotation->w, weight})) {
         return 0;
      }
      const rtm::quatf targetRotation = rtm::quat_set(rotation->x, rotation->y, rotation->z, rotation->w);
      if (rtm::quat_length_squared(targetRotation) < 1e-12f) {
         return 0;
      }
      FootPlacementLeg& target = placement->Legs[static_cast<size_t>(leg)];
      target.TargetPosition = rtm::vector_set(position->x, position->y, position->z);
      target.TargetRotation = rtm::quat_normalize(targetRotation);
      target.TargetWeight = std::clamp(weight, 0.0f, 1.0f);
      return 1;
   });
}


// The live entity's MeshInstance, or null, having reported why not, or that submesh is no index of
// a submesh.
MeshInstance*
ResolveMeshInstance(ScriptContext* context, const uint64_t handle, const int32_t submesh) {
   if (!IsScriptContextValid(context)) {
      return nullptr;
   }
   const Entity entity = ResolveScriptEntity(*context, handle);
   if (entity.IsNull()) {
      return nullptr;
   }
   MeshInstance* instance = context->scene.TryGet<MeshInstance>(entity);
   if (instance == nullptr) {
      ReportMissingComponent(*context, handle, MeshInstanceComponentKind, "MeshInstance");
      return nullptr;
   }
   if (submesh < 0 || submesh >= MaxSubmeshCount) {
      PKZL_LOG_ERROR("A script used material {} of a MeshInstance: they are numbered from 0, one for each part of the mesh. It was ignored.", submesh);
      return nullptr;
   }
   return instance;
}


int32_t
GetMeshMaterial(ScriptContext* context, const uint64_t handle, const int32_t submesh, ScriptGuid* material) {
   return CallSafely("GetMeshMaterial", 0, [&] {
      const MeshInstance* instance = ResolveMeshInstance(context, handle, submesh);
      if (instance == nullptr || material == nullptr) {
         return 0;
      }
      const AssetId id = FindMaterialOverride(*instance, static_cast<size_t>(submesh)).value_or(AssetId{});
      *material = {.high = id.High, .low = id.Low};
      return 1;
   });
}


int32_t
SetMeshMaterial(ScriptContext* context, const uint64_t handle, const int32_t submesh, const ScriptGuid* material) {
   return CallSafely("SetMeshMaterial", 0, [&] {
      MeshInstance* instance = ResolveMeshInstance(context, handle, submesh);
      if (instance == nullptr || material == nullptr) {
         return 0;
      }
      SetMaterialOverride(*instance, static_cast<size_t>(submesh), AssetId{.High = material->high, .Low = material->low});
      return 1;
   });
}

}


void
SetScriptComponentApiFunctions(NativeApi& api) {
   api.hasComponent = &HasComponent;
   api.addComponent = &AddComponent;
   api.removeComponent = &RemoveComponent;

   api.getBoolField = &GetBoolField;
   api.setBoolField = &SetBoolField;
   api.getFloatField = &GetFloatField;
   api.setFloatField = &SetFloatField;
   api.getUint32Field = &GetUint32Field;
   api.setUint32Field = &SetUint32Field;
   api.getVector3Field = &GetVector3Field;
   api.setVector3Field = &SetVector3Field;
   api.getQuaternionField = &GetQuaternionField;
   api.setQuaternionField = &SetQuaternionField;
   api.getEnumField = &GetEnumField;
   api.setEnumField = &SetEnumField;
   api.getAssetField = &GetAssetField;
   api.setAssetField = &SetAssetField;
   api.getEntityField = &GetEntityField;
   api.setEntityField = &SetEntityField;

   api.getAnimatorFloat = &GetAnimatorFloat;
   api.setAnimatorFloat = &SetAnimatorFloat;
   api.getAnimatorVector3 = &GetAnimatorVector3;
   api.setAnimatorVector3 = &SetAnimatorVector3;
   api.getAnimatorQuaternion = &GetAnimatorQuaternion;
   api.setAnimatorQuaternion = &SetAnimatorQuaternion;
   api.getAnimatorCurve = &GetAnimatorCurve;
   api.fireAnimatorTrigger = &FireAnimatorTrigger;
   api.setAnimatorTarget = &SetAnimatorTarget;
   api.setAnimatorWarpTarget = &SetAnimatorWarpTarget;
   api.setAnimatorTargetTransform = &SetAnimatorTargetTransform;
   api.setFootPlacementTarget = &SetFootPlacementTarget;

   api.getMeshMaterial = &GetMeshMaterial;
   api.setMeshMaterial = &SetMeshMaterial;
}

}
