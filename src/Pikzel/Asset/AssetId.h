#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string_view>

namespace Pikzel {

// The stable identity of an asset: a 128-bit number that never changes for the asset's
// lifetime, however its source file is renamed or moved. Scenes, materials and anything
// else that refers to an asset store its AssetId, never a path.
//
// A source file's id is random, created when the file is first seen and kept in the
// .meta file next to it (see AssetDatabase.h). The assets imported from it (the meshes,
// materials and textures of a glTF file, say) get ids derived from the source's id and
// the sub-asset's name (DeriveAssetId), so they need not be stored anywhere and come out
// the same every time the source is imported.
//
// Entity Ids are 64 bits; asset ids are 128 because their scope is much larger. Entity
// Ids only need to be unique within one scene, but asset ids must stay unique across
// every project and package whose assets may one day be combined, created by many people
// on many machines with no coordination. At 128 bits a random collision is not a
// practical concern at any scale; at 64 bits it becomes likely at a few billion ids.
//
// The all-zero id is never generated or derived, and means "no asset".
struct AssetId {
   uint64_t High = 0;
   uint64_t Low = 0;

   bool IsNull() const {
      return High == 0 && Low == 0;
   }

   auto operator<=>(const AssetId&) const = default;
};

// A new random id. Thread-safe.
AssetId GenerateAssetId();

// The id of the sub-asset called key of the asset parent, for example the mesh
// "Mesh/Body" of a glTF file. The same parent and key always give the same id. It is a
// hash, so two different keys could in principle give the same id, with the same
// negligible probability as two random ids.
AssetId DeriveAssetId(AssetId parent, std::string_view key);

// Reads an id written by std::format("{}", id): exactly 32 hexadecimal digits. Returns
// nothing for anything else, including the null id.
std::optional<AssetId> ParseAssetId(std::string_view text);

}


template<>
struct std::hash<Pikzel::AssetId> {
   std::size_t operator()(const Pikzel::AssetId id) const noexcept {
      // Ids are random or hashed already, so either half is well distributed; combining
      // them costs nothing and keeps distinct ids that share a half apart.
      return std::hash<uint64_t>{}(id.High ^ (id.Low * 0x9e3779b97f4a7c15ull));
   }
};


// Formats as 32 hexadecimal digits, for example "3fa2c0ffee0123456789abcdef0123e1".
template<>
struct std::formatter<Pikzel::AssetId> {
   constexpr auto parse(std::format_parse_context& context) {
      return context.begin();
   }

   auto format(const Pikzel::AssetId id, std::format_context& context) const {
      return std::format_to(context.out(), "{:016x}{:016x}", id.High, id.Low);
   }
};
