#include "Pikzel/Scene/SceneMigration.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

// Null if there is none, or if object is not an object.
Json*
FindMember(Json& object, const std::string_view key) {
   const auto found = object.is_object() ? object.find(key) : object.end();
   return found != object.end() ? &*found : nullptr;
}


std::string
GetText(Json& object, const std::string_view key) {
   const Json* const value = FindMember(object, key);
   return value != nullptr && value->is_string() ? value->get<std::string>() : std::string();
}


// Removes a member of object, and gives back what it was.
std::optional<Json>
Take(Json& object, const std::string_view key) {
   Json* const found = FindMember(object, key);
   if (found == nullptr) {
      return std::nullopt;
   }
   std::optional<Json> value(std::move(*found));
   object.erase(std::string(key));
   return value;
}


// The same for a switch. One that is not true or false stays, for the loader to report.
std::optional<bool>
TakeSwitch(Json& object, const std::string_view key) {
   const Json* const found = FindMember(object, key);
   if (found == nullptr || !found->is_boolean()) {
      return std::nullopt;
   }
   return Take(object, key)->get<bool>();
}


// Before version 3, a Ragdoll had two switches, isSimulated and isPowered, where it now has one
// mode, and a strength for each: strength while powered, and fallStrength in a fall. Simulated won
// if both were on.
//
// The one Strength now is the one the ragdoll's mode was using. A fall that the engine started
// had fallStrength too, so that is what knockdownStrength becomes.
void
MigrateRagdoll(Json& ragdoll, const std::string_view entity, std::vector<std::string>& notes) {
   if (!ragdoll.is_object()) {
      return;
   }
   const std::optional<bool> simulated = TakeSwitch(ragdoll, "isSimulated");
   const std::optional<bool> powered = TakeSwitch(ragdoll, "isPowered");
   const bool wasSimulated = simulated.value_or(false);
   const bool wasPowered = powered.value_or(false);
   // Neither is there if the file was written by hand, with today's names but an old version.
   if (simulated || powered) {
      ragdoll["mode"] = wasSimulated ? "Falling" : wasPowered ? "Powered"
                                                              : "Animated";
   }
   if (std::optional<Json> distance = Take(ragdoll, "fallDeviation")) {
      ragdoll["knockdownDistance"] = std::move(*distance);
   }
   if (std::optional<Json> time = Take(ragdoll, "fallToneTime")) {
      ragdoll["fadeTime"] = std::move(*time);
   }

   const std::optional<Json> savedFallStrength = Take(ragdoll, "fallStrength");
   // A field left out of a file had its default, which was 0.
   const Json fallStrength = savedFallStrength.value_or(Json(0.0f));
   if (savedFallStrength) {
      ragdoll["knockdownStrength"] = fallStrength;
   }
   if (wasSimulated) {
      if (wasPowered) {
         notes.push_back(std::format("The Ragdoll of entity {} was both Simulated and Powered. It is now Falling, and nothing makes it Powered again once it is up: a script has to set its Mode", entity));
      }
      ragdoll["strength"] = fallStrength;
   } else if (fallStrength.is_number() && fallStrength.get<float>() != 0.0f) {
      notes.push_back(std::format("The Ragdoll of entity {} had a Fall Strength of {}, which is now its Knockdown Strength, for falls the engine starts. A script that makes it fall has to set its Strength", entity, fallStrength.get<float>()));
   }
}


// The fields that a Ragdoll field from before version 3 became. A prefab instance that overrode the
// old one has to override them all, or the prefab's values would replace its own.
std::vector<std::string_view>
FindRagdollFields(const std::string_view oldField) {
   if (oldField == "isSimulated" || oldField == "isPowered") {
      return {"mode"};
   }
   if (oldField == "fallStrength") {
      return {"strength", "knockdownStrength"};
   }
   if (oldField == "fallDeviation") {
      return {"knockdownDistance"};
   }
   if (oldField == "fallToneTime") {
      return {"fadeTime"};
   }
   return {oldField};
}


void
MigrateRagdollOverrides(Json& instance) {
   Json* const overrides = FindMember(instance, "overrides");
   if (overrides == nullptr || !overrides->is_array()) {
      return;
   }
   Json migrated = Json::array();
   const auto add = [&migrated](const Json& entry) {
      // Two old fields may have become the same new one.
      if (std::find(migrated.begin(), migrated.end(), entry) == migrated.end()) {
         migrated.push_back(entry);
      }
   };
   for (Json& entry : *overrides) {
      const std::string field = GetText(entry, "field");
      if (GetText(entry, "component") != "Ragdoll" || field.empty()) {
         add(entry);
         continue;
      }
      for (const std::string_view newField : FindRagdollFields(field)) {
         Json renamed = entry;
         renamed["field"] = newField;
         add(renamed);
      }
   }
   *overrides = std::move(migrated);
}

}


std::vector<std::string>
MigrateScene(Json& document) {
   std::vector<std::string> notes;
   const Json* const version = FindMember(document, "version");
   Json* const entities = FindMember(document, "entities");
   if (version == nullptr || !version->is_number_integer() || version->get<int64_t>() >= 3 || entities == nullptr || !entities->is_array()) {
      return notes;
   }
   for (Json& entity : *entities) {
      Json* const components = FindMember(entity, "components");
      if (components == nullptr) {
         continue;
      }
      if (Json* const ragdoll = FindMember(*components, "Ragdoll")) {
         MigrateRagdoll(*ragdoll, GetText(entity, "id"), notes);
      }
      if (Json* const instance = FindMember(*components, "PrefabInstance")) {
         MigrateRagdollOverrides(*instance);
      }
   }
   return notes;
}

}
