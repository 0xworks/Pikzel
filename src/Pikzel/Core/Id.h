#pragma once

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>

namespace Pikzel {

// A stable identity that is unique within one document: a random 64-bit number that stays
// the same when the document is saved and loaded again. Entities are the main user: every
// entity has an Id (see Scene/Components/Identity.h), and anything that must refer to an
// entity across runs (saved scenes, editor undo history, a component pointing at another
// entity) uses it, since an Entity handle only lasts for one run of the program. Anything
// else that needs a lasting identity within one document can use Ids too.
//
// Random identifiers need no coordination: anyone can create them without consulting a
// central counter, and merging two documents keeps every Id. With 64 bits, a collision only
// becomes likely at around four billion Ids, which is plenty within a document but not
// across everything ever made: for that, use a Guid (Core/Guid.h). Whoever hands Ids out
// can check for collisions anyway, as Scene does. Zero is never assigned, so a zero Id can
// mean "none".
struct Id {
   uint64_t Value = 0;

   bool operator==(const Id&) const = default;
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
