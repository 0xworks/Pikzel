#include "Pikzel/Asset/AssetId.h"

#include <catch2/catch_test_macros.hpp>

#include <format>
#include <set>
#include <string>

namespace pk = Pikzel;

TEST_CASE("Asset ids format as 32 hex digits and parse back", "[asset][id]") {
   const pk::AssetId id{.High = 0x0123456789abcdefull, .Low = 0xfedcba9876543210ull};
   const std::string text = std::format("{}", id);
   CHECK(text == "0123456789abcdeffedcba9876543210");
   CHECK(pk::ParseAssetId(text) == id);

   CHECK_FALSE(pk::ParseAssetId(""));
   CHECK_FALSE(pk::ParseAssetId("0123456789abcdeffedcba987654321"));   // 31 digits
   CHECK_FALSE(pk::ParseAssetId("0123456789abcdeffedcba98765432100")); // 33 digits
   CHECK_FALSE(pk::ParseAssetId("0123456789abcdefxedcba9876543210"));
   CHECK_FALSE(pk::ParseAssetId("+123456789abcdeffedcba9876543210"));
   CHECK_FALSE(pk::ParseAssetId("00000000000000000000000000000000")); // null
}


TEST_CASE("Generated asset ids are distinct and never null", "[asset][id]") {
   std::set<pk::AssetId> ids;
   for (int i = 0; i < 1000; ++i) {
      const pk::AssetId id = pk::GenerateAssetId();
      CHECK_FALSE(id.IsNull());
      ids.insert(id);
   }
   CHECK(ids.size() == 1000);
}


TEST_CASE("Derived asset ids depend only on the parent and key", "[asset][id]") {
   const pk::AssetId parent{.High = 1, .Low = 2};
   const pk::AssetId other{.High = 1, .Low = 3};

   CHECK(pk::DeriveAssetId(parent, "Mesh/Body") == pk::DeriveAssetId(parent, "Mesh/Body"));
   CHECK(pk::DeriveAssetId(parent, "Mesh/Body") != pk::DeriveAssetId(parent, "Mesh/Body#1"));
   CHECK(pk::DeriveAssetId(parent, "Mesh/Body") != pk::DeriveAssetId(other, "Mesh/Body"));
   CHECK(pk::DeriveAssetId(parent, "Mesh/Body") != parent);
   CHECK_FALSE(pk::DeriveAssetId(parent, "").IsNull());

   // Derived ids end up in saved scenes, so derivation must never change, or every scene
   // would lose its meshes. This pins its output (computed independently of the engine).
   CHECK(std::format("{}", pk::DeriveAssetId(parent, "Mesh/Body")) == "86ca233a3ea98da23f9704144ac01de6");
}
