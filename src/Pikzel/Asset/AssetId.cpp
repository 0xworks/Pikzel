#include "Pikzel/Asset/AssetId.h"

#include <charconv>
#include <random>

namespace Pikzel {

namespace {

// The finaliser of the SplitMix64 generator: a cheap, well-studied mix in which every bit
// of the input affects every bit of the output.
uint64_t Mix(uint64_t value) {
   value ^= value >> 30;
   value *= 0xbf58476d1ce4e5b9ull;
   value ^= value >> 27;
   value *= 0x94d049bb133111ebull;
   value ^= value >> 31;
   return value;
}


// 64-bit FNV-1a over bytes, continuing from hash.
uint64_t Fnv1a(uint64_t hash, const std::string_view bytes) {
   for (const char c : bytes) {
      hash ^= static_cast<uint8_t>(c);
      hash *= 0x100000001b3ull;
   }
   return hash;
}


uint64_t Fnv1a(uint64_t hash, uint64_t value) {
   for (int i = 0; i < 8; ++i) {
      hash ^= value & 0xff;
      hash *= 0x100000001b3ull;
      value >>= 8;
   }
   return hash;
}

}


AssetId GenerateAssetId() {
   // One generator per thread, so no locking is needed. Each is seeded from the operating
   // system's entropy source (std::random_device), with enough seed material for the
   // generator's whole state, so different threads, processes and machines produce
   // independent sequences.
   thread_local std::mt19937_64 generator = [] {
      std::random_device device;
      std::seed_seq seed{device(), device(), device(), device(), device(), device(), device(), device()};
      return std::mt19937_64(seed);
   }();

   AssetId id;
   do {
      id = {.High = generator(), .Low = generator()};
   } while (id.IsNull());
   return id;
}


AssetId DeriveAssetId(const AssetId parent, const std::string_view key) {
   // Two independent 64-bit FNV-1a hashes of the parent and key, started from different
   // offset bases, each then mixed so that similar keys ("Mesh/#1", "Mesh/#2") give
   // unrelated ids. FNV-1a is simple and has no dependencies; it is not a cryptographic
   // hash, which ids do not need: nobody gains anything by forging one.
   const auto hash = [&](const uint64_t offsetBasis) {
      uint64_t h = Fnv1a(offsetBasis, parent.High);
      h = Fnv1a(h, parent.Low);
      h = Fnv1a(h, key);
      return Mix(h);
   };
   AssetId id{.High = hash(0xcbf29ce484222325ull), .Low = hash(0x84222325cbf29ce4ull)};
   if (id.IsNull()) {
      id.Low = 1;
   }
   return id;
}


std::optional<AssetId> ParseAssetId(const std::string_view text) {
   if (text.size() != 32) {
      return std::nullopt;
   }
   const auto parseHalf = [](const std::string_view half) -> std::optional<uint64_t> {
      uint64_t value = 0;
      const auto [end, error] = std::from_chars(half.data(), half.data() + half.size(), value, 16);
      if (error != std::errc{} || end != half.data() + half.size()) {
         return std::nullopt;
      }
      return value;
   };
   // from_chars accepts neither signs nor "0x", but does accept upper case, which is fine.
   const std::optional<uint64_t> high = parseHalf(text.substr(0, 16));
   const std::optional<uint64_t> low = parseHalf(text.substr(16));
   if (!high || !low) {
      return std::nullopt;
   }
   const AssetId id{.High = *high, .Low = *low};
   if (id.IsNull()) {
      return std::nullopt;
   }
   return id;
}

}
