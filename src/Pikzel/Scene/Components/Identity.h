#pragma once

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <string>

// Components that identify an entity: Id, for code and saved data, and Name, for people.
namespace Pikzel {

// The entity's stable identity: a random 64-bit number that stays the same when the scene
// is saved and loaded again. A core component: every entity has one.
//
// An Entity handle only lasts for one run of the program: it names a storage slot, and
// which slot an entity gets depends on the order entities were created and destroyed. Saved
// scenes, and anything else that must refer to an entity across runs (editor undo history,
// prefab overrides, scripts), use the Id instead, and Scene::FindEntity turns it back into a
// handle.
//
// Random identifiers need no coordination: any scene, tool or user can create entities
// without consulting a central counter, and merging two scenes keeps every Id. With 64 bits,
// a collision only becomes likely at around four billion entities, and Scene checks for one
// anyway. Zero is never assigned, so a zero Id can mean "none".
//
// Scene assigns Ids and keeps a map from Id to entity, so it hands out Id only as const.
struct Id {
   uint64_t Value = 0;

   bool operator==(const Id&) const = default;
};

// A human-readable name, for the editor and debugging. Optional: entities that nobody
// needs to identify by eye, such as projectiles, need not have one. Names need not be
// unique, and the engine never looks entities up by name.
struct Name {
   std::string Value;
};

}


template<>
struct std::hash<Pikzel::Id> {
   std::size_t operator()(const Pikzel::Id id) const noexcept {
      return std::hash<uint64_t>{}(id.Value);
   }
};


// Formats as 16 hexadecimal digits, for example "00c0ffee12345678".
template<>
struct std::formatter<Pikzel::Id> {
   constexpr auto parse(std::format_parse_context& context) {
      return context.begin();
   }

   auto format(const Pikzel::Id id, std::format_context& context) const {
      return std::format_to(context.out(), "{:016x}", id.Value);
   }
};
