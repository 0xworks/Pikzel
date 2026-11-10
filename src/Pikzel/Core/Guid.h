#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string_view>

namespace Pikzel {

// A globally unique identifier: a 128-bit number that can be created anywhere, by anyone,
// with no coordination, and never collide with another in practice. Assets are identified
// by Guids (see Asset/AssetId.h), as are the source files they are imported from; anything
// else that must stay unique across every project and package (projects themselves,
// packages, plugins) can use them too.
//
// Compare Id (Core/Id.h), which is 64 bits and only needs to be unique within one document,
// such as the entities of a scene. At 128 bits a random collision is not a practical concern
// at any scale; at 64 bits it becomes likely at a few billion ids, which is plenty inside a
// scene but not across everything ever made.
//
// A Guid is either random (GenerateGuid), or derived from another Guid and a name
// (DeriveGuid), so that things made from one source (the meshes, materials and textures of a
// glTF file, say) get ids that need not be stored anywhere and come out the same every time.
// That is the same idea as RFC 4122's random and name-based UUIDs, without the version
// bits: nothing here needs to interoperate with other UUIDs. They are written as 32
// hexadecimal digits, as Unity writes its asset GUIDs.
//
// The all-zero Guid is never generated or derived, and means "none".
struct Guid {
   uint64_t High = 0;
   uint64_t Low = 0;

   bool IsNull() const {
      return High == 0 && Low == 0;
   }

   auto operator<=>(const Guid&) const = default;
};

// A new random Guid. Thread-safe.
Guid GenerateGuid();

// The Guid of the thing called key within parent, for example the mesh "Mesh/Body" of a glTF
// file. The same parent and key always give the same Guid. It is a hash, so two different
// keys could in principle give the same Guid, with the same negligible probability as two
// random ones.
Guid DeriveGuid(Guid parent, std::string_view key);

// Reads a Guid written by std::format("{}", guid): exactly 32 hexadecimal digits. Returns
// nothing for anything else, including the null Guid.
std::optional<Guid> ParseGuid(std::string_view text);

}


template<>
struct std::hash<Pikzel::Guid> {
   std::size_t operator()(const Pikzel::Guid guid) const noexcept {
      // Guids are random or hashed already, so either half is well distributed; combining
      // them costs nothing and keeps distinct Guids that share a half apart.
      return std::hash<uint64_t>{}(guid.High ^ (guid.Low * 0x9e3779b97f4a7c15ull));
   }
};


// Formats as 32 hexadecimal digits, for example "3fa2c0ffee0123456789abcdef0123e1".
template<>
struct std::formatter<Pikzel::Guid> {
   constexpr auto parse(std::format_parse_context& context) {
      return context.begin();
   }

   auto format(const Pikzel::Guid guid, std::format_context& context) const {
      return std::format_to(context.out(), "{:016x}{:016x}", guid.High, guid.Low);
   }
};
