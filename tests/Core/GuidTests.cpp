#include "Pikzel/Core/Guid.h"

#include <catch2/catch_test_macros.hpp>

#include <format>
#include <set>
#include <string>

namespace pk = Pikzel;

TEST_CASE("Guids format as 32 hex digits and parse back", "[core][id]") {
   const pk::Guid id{.High = 0x0123456789abcdefull, .Low = 0xfedcba9876543210ull};
   const std::string text = std::format("{}", id);
   CHECK(text == "0123456789abcdeffedcba9876543210");
   CHECK(pk::ParseGuid(text) == id);

   CHECK_FALSE(pk::ParseGuid(""));
   CHECK_FALSE(pk::ParseGuid("0123456789abcdeffedcba987654321"));   // 31 digits
   CHECK_FALSE(pk::ParseGuid("0123456789abcdeffedcba98765432100")); // 33 digits
   CHECK_FALSE(pk::ParseGuid("0123456789abcdefxedcba9876543210"));
   CHECK_FALSE(pk::ParseGuid("+123456789abcdeffedcba9876543210"));
   CHECK_FALSE(pk::ParseGuid("00000000000000000000000000000000")); // null
}


TEST_CASE("Generated Guids are distinct and never null", "[core][id]") {
   std::set<pk::Guid> ids;
   for (int i = 0; i < 1000; ++i) {
      const pk::Guid id = pk::GenerateGuid();
      CHECK_FALSE(id.IsNull());
      ids.insert(id);
   }
   CHECK(ids.size() == 1000);
}


TEST_CASE("Derived Guids depend only on the parent and key", "[core][id]") {
   const pk::Guid parent{.High = 1, .Low = 2};
   const pk::Guid other{.High = 1, .Low = 3};

   CHECK(pk::DeriveGuid(parent, "Mesh/Body") == pk::DeriveGuid(parent, "Mesh/Body"));
   CHECK(pk::DeriveGuid(parent, "Mesh/Body") != pk::DeriveGuid(parent, "Mesh/Body#1"));
   CHECK(pk::DeriveGuid(parent, "Mesh/Body") != pk::DeriveGuid(other, "Mesh/Body"));
   CHECK(pk::DeriveGuid(parent, "Mesh/Body") != parent);
   CHECK_FALSE(pk::DeriveGuid(parent, "").IsNull());

   // Derived ids end up in saved scenes, so derivation must never change, or every scene
   // would lose its meshes. This pins its output (computed independently of the engine).
   CHECK(std::format("{}", pk::DeriveGuid(parent, "Mesh/Body")) == "86ca233a3ea98da23f9704144ac01de6");
}
