#include "PikzelEd/MultiEdit.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelEd/EditorContext.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <typeinfo>

namespace Pikzel {

namespace {

// Two numbers that are not numbers are the same here: unlike ==, which would have a value that
// physics has blown up look edited every frame.
bool
AreSame(const float a, const float b) {
   return a == b || (std::isnan(a) && std::isnan(b));
}


template<std::size_t N>
bool
AreSame(const std::array<float, N>& a, const std::array<float, N>& b) {
   return std::ranges::equal(a, b, [](const float x, const float y) {
      return AreSame(x, y);
   });
}


template<typename T>
bool
AreSame(const T& a, const T& b) {
   return a == b;
}


// Named apart, as rtm::vector4f and rtm::quatf can be the same type. A Vector3's w is unused, and may
// hold anything.
std::array<float, 3>
VectorToArray(const rtm::vector4f& vector) {
   std::array<float, 3> result = {};
   rtm::vector_store3(vector, result.data());
   return result;
}


std::array<float, 4>
RotationToArray(const rtm::quatf& rotation) {
   std::array<float, 4> result = {};
   rtm::quat_store(rotation, result.data());
   return result;
}


// target with those of its numbers that differ between before and after set to after's.
template<std::size_t N>
std::array<float, N>
CopyChangedAxes(const std::array<float, N>& before, const std::array<float, N>& after, std::array<float, N> target) {
   for (std::size_t i = 0; i < N; ++i) {
      if (!AreSame(before[i], after[i])) {
         target[i] = after[i];
      }
   }
   return target;
}


// Whether a field is a reading of runtime state rather than a setting: neither edited nor compared.
bool
IsReading(const FieldDescription& field) {
   return !field.settings.isSaved && !field.settings.isEditable;
}


template<typename T>
bool
AreFieldsSame(const FieldDescription& field, const void* a, const void* b) {
   return AreSame(field.Get<T>(a), field.Get<T>(b));
}


template<typename T, typename ToArray>
bool
AreMapsSame(const FieldDescription& field, const void* a, const void* b, ToArray&& toArray) {
   return std::ranges::equal(field.Get<std::map<std::string, T>>(a), field.Get<std::map<std::string, T>>(b), [&](const auto& x, const auto& y) {
      return x.first == y.first && AreSame(toArray(x.second), toArray(y.second));
   });
}


// Whether a field has the same value in two objects.
bool
AreValuesSame(const FieldDescription& field, const void* a, const void* b) {
   switch (field.type) {
      case FieldType::Bool:
         return AreFieldsSame<bool>(field, a, b);
      case FieldType::Float:
         return AreFieldsSame<float>(field, a, b);
      case FieldType::Uint32:
         return AreFieldsSame<uint32_t>(field, a, b);
      case FieldType::String:
      case FieldType::JsonObject:
         return AreFieldsSame<std::string>(field, a, b);
      case FieldType::Path:
         return AreFieldsSame<std::filesystem::path>(field, a, b);
      case FieldType::Float3:
         return AreFieldsSame<std::array<float, 3>>(field, a, b);
      case FieldType::OptionalFloat:
         return AreFieldsSame<std::optional<float>>(field, a, b);
      case FieldType::Vector3:
         return AreSame(VectorToArray(field.Get<rtm::vector4f>(a)), VectorToArray(field.Get<rtm::vector4f>(b)));
      case FieldType::Quaternion:
         return AreSame(RotationToArray(field.Get<rtm::quatf>(a)), RotationToArray(field.Get<rtm::quatf>(b)));
      case FieldType::Enum:
         return field.GetEnum(a) == field.GetEnum(b);
      case FieldType::Guid:
         return AreFieldsSame<Guid>(field, a, b);
      case FieldType::Id:
         return AreFieldsSame<Id>(field, a, b);
      case FieldType::FloatMap:
         return AreFieldsSame<std::map<std::string, float>>(field, a, b);
      case FieldType::GuidMap:
         return AreFieldsSame<std::map<std::string, Guid>>(field, a, b);
      case FieldType::IdMap:
         return AreFieldsSame<std::map<std::string, Id>>(field, a, b);
      case FieldType::Vector3Map:
         return AreMapsSame<rtm::vector4f>(field, a, b, VectorToArray);
      case FieldType::QuaternionMap:
         return AreMapsSame<rtm::quatf>(field, a, b, RotationToArray);
      case FieldType::List: {
         const std::size_t size = field.GetListSize(a);
         if (size != field.GetListSize(b)) {
            return false;
         }
         for (std::size_t i = 0; i < size; ++i) {
            const void* elementA = field.GetListElement(a, i);
            const void* elementB = field.GetListElement(b, i);
            for (const FieldDescription& elementField : field.elementFields) {
               if (!IsReading(elementField) && !AreValuesSame(elementField, elementA, elementB)) {
                  return false;
               }
            }
         }
         return true;
      }
   }
   return true;
}


bool
HoldsJoints(const FieldDescription& field) {
   return field.settings.hint == FieldHint::Joint || std::ranges::any_of(field.elementFields, HoldsJoints);
}


bool
IsMap(const FieldType type) {
   return type == FieldType::FloatMap || type == FieldType::GuidMap || type == FieldType::IdMap || type == FieldType::Vector3Map || type == FieldType::QuaternionMap;
}


// Whether a field is a MeshInstance's material slots. They are a list, but one whose elements
// correspond by their numbers, so they are edited and compared one by one.
bool
AreMaterialSlots(const ComponentDescription& description, const FieldDescription& field) {
   return description.type == typeid(MeshInstance) && field.type == FieldType::List;
}


// The skeleton whose joints a component of entity names: its parent's for a Socket, which attaches it
// to one of those, and the one it animates for anything else. Null if there is none.
AssetId
FindJointSkeleton(const Scene& scene, const ComponentDescription& description, const Entity entity) {
   const Entity skeletonEntity = description.type == typeid(Socket) ? scene.GetParent(entity) : FindAnimatedSkeleton(scene, entity);
   const SkeletonPose* pose = skeletonEntity.IsNull() ? nullptr : scene.TryGet<SkeletonPose>(skeletonEntity);
   return pose != nullptr ? pose->Skeleton : AssetId{};
}


// Why an edit to active's component, whose value before it is given, is not made to other's.
UnsharedReason
FindUnsharedReason(const Scene& scene, const ComponentDescription& description, const FieldDescription& field, const Entity active, const void* before, const Entity other, const void* component) {
   if (HoldsJoints(field) && FindJointSkeleton(scene, description, active) != FindJointSkeleton(scene, description, other)) {
      return UnsharedReason::Skeleton;
   }
   if (description.type == typeid(Animator) && IsMap(field.type) && static_cast<const Animator*>(before)->Graph != static_cast<const Animator*>(component)->Graph) {
      return UnsharedReason::Graph;
   }
   if (description.type == typeid(Script) && field.type == FieldType::JsonObject && static_cast<const Script*>(before)->ClassName != static_cast<const Script*>(component)->ClassName) {
      return UnsharedReason::ScriptClass;
   }
   if (field.type == FieldType::List && !AreMaterialSlots(description, field) && !AreValuesSame(field, before, component)) {
      return UnsharedReason::List;
   }
   return UnsharedReason::None;
}


// The parts of a field that are edited separately (see FieldComparison::differingParts), each with its
// value as text, which is only compared.
using FieldParts = std::map<std::string, std::string>;

template<typename T, typename ToText>
FieldParts
GetMapParts(const FieldDescription& field, const void* component, ToText&& toText) {
   FieldParts parts;
   for (const auto& [name, value] : field.Get<std::map<std::string, T>>(component)) {
      parts.emplace(name, toText(value));
   }
   return parts;
}


// Nothing for a field that is edited as a whole.
std::optional<FieldParts>
GetFieldParts(const ComponentDescription& description, const FieldDescription& field, const void* component) {
   const auto toText = [](const auto& value) {
      return std::format("{}", value);
   };
   if (AreMaterialSlots(description, field)) {
      FieldParts parts;
      const MeshInstance& instance = *static_cast<const MeshInstance*>(component);
      for (std::size_t i = 0; i < instance.Materials.size(); ++i) {
         if (const std::optional<AssetId> material = FindMaterialOverride(instance, i)) {
            parts.emplace(std::to_string(i), toText(*material));
         }
      }
      return parts;
   }
   switch (field.type) {
      case FieldType::FloatMap:
         return GetMapParts<float>(field, component, toText);
      case FieldType::GuidMap:
         return GetMapParts<Guid>(field, component, toText);
      case FieldType::IdMap:
         return GetMapParts<Id>(field, component, toText);
      case FieldType::Vector3Map:
         return GetMapParts<rtm::vector4f>(field, component, [](const rtm::vector4f& vector) {
            const auto [x, y, z] = VectorToArray(vector);
            return std::format("{} {} {}", x, y, z);
         });
      case FieldType::QuaternionMap:
         return GetMapParts<rtm::quatf>(field, component, [](const rtm::quatf& rotation) {
            const auto [x, y, z, w] = RotationToArray(rotation);
            return std::format("{} {} {} {}", x, y, z, w);
         });
      case FieldType::JsonObject: {
         FieldParts parts;
         if (description.type == typeid(Script)) {
            for (const ScriptFieldEntry& entry : ReadScriptFields(field.Get<std::string>(component)).value_or(std::vector<ScriptFieldEntry>{})) {
               parts.emplace(entry.name, std::format("{} {}", entry.tag, entry.text));
            }
         }
         return parts;
      }
      default:
         return std::nullopt;
   }
}


// Adds to names, which is sorted, those of the parts that are in only one of a and b, or differ.
void
AddDifferingParts(const FieldParts& a, const FieldParts& b, std::vector<std::string>& names) {
   const auto addMissing = [&names](const FieldParts& from, const FieldParts& in) {
      for (const auto& [name, value] : from) {
         const auto found = in.find(name);
         if (found != in.end() && found->second == value) {
            continue;
         }
         if (const auto place = std::ranges::lower_bound(names, name); place == names.end() || *place != name) {
            names.insert(place, name);
         }
      }
   };
   addMissing(a, b);
   addMissing(b, a);
}


FieldComparison
CompareField(const Scene& scene, const ComponentDescription& description, const FieldDescription& field, const Entity active, const void* component, const std::span<const Entity> others, const std::span<const void* const> otherComponents) {
   FieldComparison result{.name = field.name};
   // Read only if one of the others is different, as they rarely are.
   std::optional<FieldParts> parts;
   for (std::size_t i = 0; i < others.size(); ++i) {
      if (const UnsharedReason reason = FindUnsharedReason(scene, description, field, active, component, others[i], otherComponents[i]); reason != UnsharedReason::None) {
         // Entities can be left out for different reasons, but one is enough to say.
         result.unsharedReason = result.unsharedCount == 0 ? reason : result.unsharedReason;
         ++result.unsharedCount;
         // Another graph's inputs, or another class's fields, are not the same parts, whatever they
         // are called.
         if (reason == UnsharedReason::Graph || reason == UnsharedReason::ScriptClass) {
            continue;
         }
      }
      if (result.isDiffering && !parts) {
         continue;
      }
      if (AreValuesSame(field, component, otherComponents[i])) {
         continue;
      }
      result.isDiffering = true;
      if (!parts) {
         parts = GetFieldParts(description, field, component);
      }
      if (parts) {
         AddDifferingParts(*parts, *GetFieldParts(description, field, otherComponents[i]), result.differingParts);
      }
   }
   return result;
}


// Whether a component is left out of editing several entities at once (see CompareEntities).
bool
IsIdentity(const ComponentDescription& description) {
   return description.type == typeid(Name) || description.type == typeid(PrefabInstance) || description.type == typeid(PrefabSource);
}


// Sets a field to its value in another object, except readings within a list.
void
AssignValue(const FieldDescription& field, const void* from, void* to) {
   switch (field.type) {
      case FieldType::Bool:
         field.Get<bool>(to) = field.Get<bool>(from);
         break;
      case FieldType::Float:
         field.Get<float>(to) = field.Get<float>(from);
         break;
      case FieldType::Uint32:
         field.Get<uint32_t>(to) = field.Get<uint32_t>(from);
         break;
      case FieldType::String:
      case FieldType::JsonObject:
         field.Get<std::string>(to) = field.Get<std::string>(from);
         break;
      case FieldType::Path:
         field.Get<std::filesystem::path>(to) = field.Get<std::filesystem::path>(from);
         break;
      case FieldType::Float3:
         field.Get<std::array<float, 3>>(to) = field.Get<std::array<float, 3>>(from);
         break;
      case FieldType::OptionalFloat:
         field.Get<std::optional<float>>(to) = field.Get<std::optional<float>>(from);
         break;
      case FieldType::Vector3:
         field.Get<rtm::vector4f>(to) = field.Get<rtm::vector4f>(from);
         break;
      case FieldType::Quaternion:
         field.Get<rtm::quatf>(to) = field.Get<rtm::quatf>(from);
         break;
      case FieldType::Enum:
         field.SetEnum(to, field.GetEnum(from));
         break;
      case FieldType::Guid:
         field.Get<Guid>(to) = field.Get<Guid>(from);
         break;
      case FieldType::Id:
         field.Get<Id>(to) = field.Get<Id>(from);
         break;
      case FieldType::FloatMap:
         field.Get<std::map<std::string, float>>(to) = field.Get<std::map<std::string, float>>(from);
         break;
      case FieldType::GuidMap:
         field.Get<std::map<std::string, Guid>>(to) = field.Get<std::map<std::string, Guid>>(from);
         break;
      case FieldType::IdMap:
         field.Get<std::map<std::string, Id>>(to) = field.Get<std::map<std::string, Id>>(from);
         break;
      case FieldType::Vector3Map:
         field.Get<std::map<std::string, rtm::vector4f>>(to) = field.Get<std::map<std::string, rtm::vector4f>>(from);
         break;
      case FieldType::QuaternionMap:
         field.Get<std::map<std::string, rtm::quatf>>(to) = field.Get<std::map<std::string, rtm::quatf>>(from);
         break;
      case FieldType::List:
         field.ResizeList(to, field.GetListSize(from));
         for (std::size_t i = 0; i < field.GetListSize(from); ++i) {
            for (const FieldDescription& elementField : field.elementFields) {
               if (!IsReading(elementField)) {
                  AssignValue(elementField, field.GetListElement(from, i), field.GetListElement(to, i));
               }
            }
         }
         break;
   }
}


// Makes target's entries differ from before's as after's do: calls copy, with an entry's name, its
// value before if it had one, its value after and target's map, for each that was added or changed,
// and erases those that were removed.
template<typename T, typename ToArray, typename Copy>
void
CopyMapChanges(const FieldDescription& field, const void* before, const void* after, void* target, ToArray&& toArray, Copy&& copy) {
   using Map = std::map<std::string, T>;
   const Map& beforeMap = field.Get<Map>(before);
   const Map& afterMap = field.Get<Map>(after);
   Map& targetMap = field.Get<Map>(target);
   for (const auto& [name, value] : afterMap) {
      const auto found = beforeMap.find(name);
      const T* valueBefore = found != beforeMap.end() ? &found->second : nullptr;
      if (valueBefore == nullptr || !AreSame(toArray(*valueBefore), toArray(value))) {
         copy(name, valueBefore, value, targetMap);
      }
   }
   for (const auto& [name, value] : beforeMap) {
      if (!afterMap.contains(name)) {
         targetMap.erase(name);
      }
   }
}


// Whether a script field's value is a vector, whose numbers are edited one at a time.
bool
IsScriptVector(const ScriptFieldType type) {
   return type == ScriptFieldType::Vector2 || type == ScriptFieldType::Vector3 || type == ScriptFieldType::Vector4;
}


bool
RefersTo(const ScriptFieldValue& value, const Id id) {
   if (!IsScriptEntityType(value.type)) {
      return false;
   }
   const auto isId = [id](const ScriptValue& item) {
      return std::get<Id>(item) == id;
   };
   return value.isList ? std::ranges::any_of(value.items, isId) : isId(value.value);
}


bool
IsScriptRunning(const EditorContext& context) {
   return context.isPlaying && context.scriptSystem != nullptr;
}


// The value entity's script has for field: its instance's own while playing, and otherwise the one
// saved, or the class's default.
ScriptFieldValue
GetScriptFieldValue(const EditorContext& context, const Entity entity, const Script& script, const ScriptFieldDescription& field) {
   const auto find = [&field](const std::string_view fields) -> std::optional<ScriptFieldValue> {
      for (const ScriptFieldEntry& entry : ReadScriptFields(fields).value_or(std::vector<ScriptFieldEntry>{})) {
         if (entry.name == field.name && field.Accepts(entry)) {
            return entry.value;
         }
      }
      return std::nullopt;
   };
   if (IsScriptRunning(context)) {
      if (const std::optional<std::string> live = context.scriptSystem->GetScriptFields(entity)) {
         if (std::optional<ScriptFieldValue> value = find(*live)) {
            return *value;
         }
      }
   }
   return find(script.Fields).value_or(field.defaultValue);
}

}


bool
FieldComparison::IsPartDiffering(const std::string_view part) const {
   return std::ranges::contains(differingParts, part);
}


const FieldComparison*
ComponentComparison::FindField(const std::string_view name) const {
   const auto found = std::ranges::find(fields, name, &FieldComparison::name);
   return found != fields.end() ? &*found : nullptr;
}


const ComponentComparison*
EntityComparison::FindShared(const ComponentDescription& description) const {
   const auto found = std::ranges::find(shared, &description, &ComponentComparison::description);
   return found != shared.end() ? &*found : nullptr;
}


EntityComparison
CompareEntities(const Scene& scene, const ComponentRegistry& registry, const Entity active, const std::span<const Entity> others) {
   EntityComparison result;
   std::vector<const void*> components;
   for (const ComponentDescription& description : registry.GetComponents()) {
      if (IsIdentity(description)) {
         continue;
      }
      const void* component = description.tryGetConst(scene, active);
      bool isOnAll = component != nullptr;
      bool isOnAny = component != nullptr;
      components.clear();
      for (const Entity other : others) {
         components.push_back(description.tryGetConst(scene, other));
         isOnAll = isOnAll && components.back() != nullptr;
         isOnAny = isOnAny || components.back() != nullptr;
         if (isOnAny && !isOnAll) {
            break;
         }
      }
      if (!isOnAll) {
         if (isOnAny) {
            result.unshared.push_back(&description);
         }
         continue;
      }
      ComponentComparison& comparison = result.shared.emplace_back(ComponentComparison{.description = &description});
      for (const FieldDescription& field : description.fields) {
         if (!IsReading(field)) {
            comparison.fields.push_back(CompareField(scene, description, field, active, component, others, components));
         }
      }
   }
   return result;
}


std::vector<Entity>
AddMissingComponent(Scene& scene, const ComponentDescription& description, const std::span<const Entity> entities) {
   std::vector<Entity> added;
   for (const Entity entity : entities) {
      if (!description.has(scene, entity)) {
         description.add(scene, entity);
         added.push_back(entity);
      }
   }
   return added;
}


void
RemoveComponent(Scene& scene, const ComponentDescription& description, const std::span<const Entity> entities) {
   PKZL_ASSERT(!description.isCore, "Every entity has the core components");
   for (const Entity entity : entities) {
      if (description.has(scene, entity)) {
         description.remove(scene, entity);
      }
   }
}


std::array<float, 4>
MultiEdit::EditRotation(const Entity entity, const std::string_view name, const std::array<float, 4>& rotation, const std::array<float, 4>& after, const std::optional<EulerAngleEdit>& rotationEdit) {
   if (!rotationEdit || rotationEdit->rotation != after) {
      return after;
   }
   const auto [entry, isNew] = m_Angles.try_emplace({entity.GetHandle(), std::string(name)});
   Angles& angles = entry->second;
   if (isNew || angles.rotation != rotation) {
      angles.degrees = ToEulerDegrees(rtm::quat_load(rotation.data()), isNew ? rotationEdit->before : angles.degrees);
   }
   for (std::size_t i = 0; i < angles.degrees.size(); ++i) {
      angles.degrees[i] = rotationEdit->degrees[i].value_or(angles.degrees[i]);
   }
   angles.rotation = RotationToArray(FromEulerDegrees(angles.degrees));
   return angles.rotation;
}


void
MultiEdit::CopyField(const FieldDescription& field, const std::string& name, const void* before, const void* after, const Entity entity, const Id entityId, void* target, const std::optional<EulerAngleEdit>& rotationEdit) {
   if (AreValuesSame(field, before, after)) {
      return;
   }
   const auto keepWhole = [](const auto& value) -> const auto& {
      return value;
   };
   const auto editRotation = [&](const std::string_view rotationName, const rtm::quatf& rotation, const rtm::quatf& rotationAfter) {
      return rtm::quat_load(EditRotation(entity, rotationName, RotationToArray(rotation), RotationToArray(rotationAfter), rotationEdit).data());
   };
   const auto editVector = [](const rtm::vector4f& vectorBefore, const rtm::vector4f& vectorAfter, const rtm::vector4f& vector) {
      return rtm::vector_load3(CopyChangedAxes(VectorToArray(vectorBefore), VectorToArray(vectorAfter), VectorToArray(vector)).data());
   };

   switch (field.type) {
      case FieldType::Float3:
         if (field.settings.hint == FieldHint::Color) {
            AssignValue(field, after, target);
         } else {
            using Float3 = std::array<float, 3>;
            field.Get<Float3>(target) = CopyChangedAxes(field.Get<Float3>(before), field.Get<Float3>(after), field.Get<Float3>(target));
         }
         break;

      case FieldType::Vector3:
         field.Get<rtm::vector4f>(target) = editVector(field.Get<rtm::vector4f>(before), field.Get<rtm::vector4f>(after), field.Get<rtm::vector4f>(target));
         break;

      case FieldType::Quaternion:
         field.Get<rtm::quatf>(target) = editRotation(name, field.Get<rtm::quatf>(target), field.Get<rtm::quatf>(after));
         break;

      case FieldType::Id:
         if (field.settings.hint != FieldHint::Entity || field.Get<Id>(after) != entityId) {
            AssignValue(field, after, target);
         }
         break;

      case FieldType::FloatMap:
         CopyMapChanges<float>(field, before, after, target, keepWhole, [](const std::string& key, const float*, const float value, auto& map) {
            map[key] = value;
         });
         break;

      case FieldType::GuidMap:
         CopyMapChanges<Guid>(field, before, after, target, keepWhole, [](const std::string& key, const Guid*, const Guid& value, auto& map) {
            map[key] = value;
         });
         break;

      case FieldType::IdMap:
         CopyMapChanges<Id>(field, before, after, target, keepWhole, [&](const std::string& key, const Id*, const Id value, auto& map) {
            if (field.settings.hint != FieldHint::Entity || value != entityId) {
               map[key] = value;
            }
         });
         break;

      case FieldType::Vector3Map:
         CopyMapChanges<rtm::vector4f>(field, before, after, target, VectorToArray, [&](const std::string& key, const rtm::vector4f* valueBefore, const rtm::vector4f& value, auto& map) {
            const auto [found, isNew] = map.try_emplace(key, value);
            if (!isNew) {
               found->second = valueBefore != nullptr ? editVector(*valueBefore, value, found->second) : value;
            }
         });
         break;

      case FieldType::QuaternionMap:
         CopyMapChanges<rtm::quatf>(field, before, after, target, RotationToArray, [&](const std::string& key, const rtm::quatf*, const rtm::quatf& value, auto& map) {
            const auto [found, isNew] = map.try_emplace(key, value);
            if (!isNew) {
               found->second = editRotation(std::format("{}/{}", name, key), found->second, value);
            }
         });
         break;

      // Only a list that was the same as the active entity's gets here (see FindUnsharedReason).
      case FieldType::List: {
         const std::size_t size = field.GetListSize(after);
         if (size != field.GetListSize(before)) {
            AssignValue(field, after, target);
            break;
         }
         for (std::size_t i = 0; i < size; ++i) {
            for (const FieldDescription& elementField : field.elementFields) {
               if (!IsReading(elementField)) {
                  CopyField(elementField, std::format("{}/{}/{}", name, i, elementField.name), field.GetListElement(before, i), field.GetListElement(after, i), entity, entityId, field.GetListElement(target, i), rotationEdit);
               }
            }
         }
         break;
      }

      default:
         AssignValue(field, after, target);
         break;
   }
}


void
MultiEdit::CopyChanges(Scene& scene, const ComponentDescription& description, const std::any& before, const Entity active, const std::span<const Entity> others, const std::optional<EulerAngleEdit>& rotationEdit) {
   const void* beforeComponent = description.getValue(before);
   const void* afterComponent = description.tryGetConst(scene, active);
   if (beforeComponent == nullptr || afterComponent == nullptr) {
      return;
   }
   // Few fields have changed, so finding which first saves comparing every field for each entity.
   std::vector<const FieldDescription*> changed;
   for (const FieldDescription& field : description.fields) {
      if (field.settings.isEditable && !AreValuesSame(field, beforeComponent, afterComponent)) {
         changed.push_back(&field);
      }
   }
   // The panel keeps a light's inner angle within its outer one, so narrowing the outer can change the
   // inner too. That is worked out for each light, from its own.
   const bool isLight = description.type == typeid(Light);
   if (isLight && std::ranges::contains(changed, "outerConeAngle", &FieldDescription::name)) {
      std::erase_if(changed, [](const FieldDescription* field) {
         return field->name == "innerConeAngle";
      });
   }

   for (const Entity other : others) {
      void* component = description.tryGet(scene, other);
      if (component == nullptr) {
         continue;
      }
      const Id otherId = scene.Get<const Id>(other);
      for (const FieldDescription* field : changed) {
         if (FindUnsharedReason(scene, description, *field, active, beforeComponent, other, component) == UnsharedReason::None) {
            CopyField(*field, std::format("{}/{}", description.name, field->name), beforeComponent, afterComponent, other, otherId, component, rotationEdit);
         }
      }
      if (isLight) {
         Light& light = *static_cast<Light*>(component);
         light.InnerConeAngle = std::min(light.InnerConeAngle, light.OuterConeAngle);
      }
   }
}


void
MultiEdit::CopyGraphVector(Scene& scene, const std::span<const Entity> others, const AssetId graph, const AnimationVectorInput& input, const std::array<float, 4>& before, const std::array<float, 4>& after, const std::optional<EulerAngleEdit>& rotationEdit) {
   for (const Entity other : others) {
      Animator* animator = scene.TryGet<Animator>(other);
      if (animator == nullptr || animator->Graph != graph) {
         continue;
      }
      if (input.type == AnimationVectorType::Vector3) {
         const auto found = animator->Vector3Inputs.find(input.name);
         const rtm::vector4f current = found != animator->Vector3Inputs.end() ? found->second : rtm::vector_load3(input.defaultValue.data());
         const auto [x, y, z] = VectorToArray(current);
         animator->Vector3Inputs[input.name] = rtm::vector_load3(CopyChangedAxes(before, after, {x, y, z, 0.0f}).data());
      } else {
         const auto found = animator->QuaternionInputs.find(input.name);
         const std::array<float, 4> current = found != animator->QuaternionInputs.end() ? RotationToArray(found->second) : input.defaultValue;
         animator->QuaternionInputs[input.name] = rtm::quat_load(EditRotation(other, std::format("Animator/graph/{}", input.name), current, after, rotationEdit).data());
      }
   }
}


void
MultiEdit::CopyScriptField(const EditorContext& context, const std::span<const Entity> others, const std::string_view className, const ScriptFieldDescription& field, const ScriptFieldValue& before, const ScriptFieldValue& after, const std::optional<EulerAngleEdit>& rotationEdit) {
   using Numbers = std::array<float, 4>;
   for (const Entity other : others) {
      Script* script = context.scene.TryGet<Script>(other);
      if (script == nullptr || script->ClassName != className || RefersTo(after, context.scene.Get<const Id>(other))) {
         continue;
      }
      ScriptFieldValue value = after;
      if (field.isList) {
         // As for a component's lists (see UnsharedReason::List).
         if (GetScriptFieldValue(context, other, *script, field) != before) {
            continue;
         }
      } else if (IsScriptVector(field.type)) {
         const ScriptFieldValue current = GetScriptFieldValue(context, other, *script, field);
         value.value = CopyChangedAxes(std::get<Numbers>(before.value), std::get<Numbers>(after.value), std::get<Numbers>(current.value));
      } else if (field.type == ScriptFieldType::Quaternion) {
         const ScriptFieldValue current = GetScriptFieldValue(context, other, *script, field);
         value.value = EditRotation(other, std::format("Script/{}", field.name), std::get<Numbers>(current.value), std::get<Numbers>(after.value), rotationEdit);
      }
      script->Fields = SetScriptField(script->Fields, field.name, value);
      if (IsScriptRunning(context)) {
         context.scriptSystem->SetScriptField(other, field.name, value);
      }
   }
}


void
MultiEdit::Clear() {
   m_Angles.clear();
}


void
RemoveScriptFieldValue(const EditorContext& context, const std::span<const Entity> others, const std::string_view className, const std::string_view name, const ScriptFieldDescription* field) {
   for (const Entity other : others) {
      Script* script = context.scene.TryGet<Script>(other);
      if (script == nullptr || script->ClassName != className) {
         continue;
      }
      script->Fields = RemoveScriptField(script->Fields, name);
      if (field != nullptr && IsScriptRunning(context)) {
         context.scriptSystem->SetScriptField(other, name, field->defaultValue);
      }
   }
}


void
SetMaterialOverrides(const EditorContext& context, const std::span<const Entity> others, const std::size_t submesh, const AssetId material) {
   for (const Entity other : others) {
      MeshInstance* instance = context.scene.TryGet<MeshInstance>(other);
      if (instance == nullptr || instance->Mesh.IsNull()) {
         continue;
      }
      try {
         const AssetHandle<MeshAsset> mesh = context.assetManager.Load<MeshAsset>(instance->Mesh);
         if (submesh < mesh.Wait().submeshes.size()) {
            SetMaterialOverride(*instance, submesh, material);
         }
      } catch (const std::exception&) {
         // Logged by the manager. With no mesh there is nothing to draw with the material.
      }
   }
}

}
