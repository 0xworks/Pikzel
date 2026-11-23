#include "Pikzel/Renderer/DescriptorSetRecycler.h"

#include <catch2/catch_test_macros.hpp>

#include <array>

namespace pk = Pikzel;

namespace {

// The recycler only stores and hands back pointers, so stand-ins for NRI's opaque sets are
// enough: addresses of distinct objects, never dereferenced.
std::array<std::byte, 4> s_Sets;

nri::DescriptorSet&
FakeSet(const std::size_t index) {
   return *reinterpret_cast<nri::DescriptorSet*>(&s_Sets[index]);
}

}


TEST_CASE("A set given back is taken again for the same layout and set index only", "[renderer][descriptors]") {
   pk::DescriptorSetRecycler recycler;
   const uint64_t layoutA = recycler.AddLayout();
   const uint64_t layoutB = recycler.AddLayout();
   CHECK(layoutA != 0);
   CHECK(layoutA != layoutB);

   CHECK(recycler.Take(layoutA, 0) == nullptr);

   recycler.Give(layoutA, 1, FakeSet(0));
   CHECK(recycler.Take(layoutA, 0) == nullptr);
   CHECK(recycler.Take(layoutB, 1) == nullptr);
   CHECK(recycler.Take(layoutA, 1) == &FakeSet(0));
   CHECK(recycler.Take(layoutA, 1) == nullptr);
}


TEST_CASE("Every set given back is taken once", "[renderer][descriptors]") {
   pk::DescriptorSetRecycler recycler;
   const uint64_t layout = recycler.AddLayout();
   recycler.Give(layout, 0, FakeSet(0));
   recycler.Give(layout, 2, FakeSet(1));
   recycler.Give(layout, 0, FakeSet(2));
   CHECK(recycler.GetFreeSetCount() == 3);

   nri::DescriptorSet* const first = recycler.Take(layout, 0);
   nri::DescriptorSet* const second = recycler.Take(layout, 0);
   CHECK(first != nullptr);
   CHECK(second != nullptr);
   CHECK(first != second);
   CHECK((first == &FakeSet(0) || first == &FakeSet(2)));
   CHECK((second == &FakeSet(0) || second == &FakeSet(2)));
   CHECK(recycler.Take(layout, 0) == nullptr);
   CHECK(recycler.Take(layout, 2) == &FakeSet(1));
   CHECK(recycler.GetFreeSetCount() == 0);
}


TEST_CASE("Sets of a removed layout are dropped and not kept again", "[renderer][descriptors]") {
   pk::DescriptorSetRecycler recycler;
   const uint64_t layout = recycler.AddLayout();
   recycler.Give(layout, 0, FakeSet(0));
   recycler.RemoveLayout(layout);
   CHECK(recycler.GetFreeSetCount() == 0);
   CHECK(recycler.Take(layout, 0) == nullptr);

   // A set destroyed after its pipeline is not kept, and a new layout never reuses the id.
   recycler.Give(layout, 0, FakeSet(1));
   CHECK(recycler.GetFreeSetCount() == 0);
   const uint64_t newLayout = recycler.AddLayout();
   CHECK(newLayout != layout);
   CHECK(recycler.Take(newLayout, 0) == nullptr);
}
