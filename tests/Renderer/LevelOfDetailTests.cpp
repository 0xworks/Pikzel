#include "Pikzel/Renderer/LevelOfDetail.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <numbers>

namespace pk = Pikzel;


TEST_CASE("The simplest level of detail within the error is selected", "[renderer][lod]") {
   const std::array<pk::MeshLod, 3> lods = {{{.indexCount = 300, .error = 0.01f}, {.indexCount = 200, .error = 0.1f}, {.indexCount = 100, .error = 1.0f}}};
   CHECK(pk::SelectLod(lods, 0.0f) == nullptr);
   CHECK(pk::SelectLod(lods, 0.009f) == nullptr);
   CHECK(pk::SelectLod(lods, 0.01f) == &lods[0]);
   CHECK(pk::SelectLod(lods, 0.5f) == &lods[1]);
   CHECK(pk::SelectLod(lods, 100.0f) == &lods[2]);
   CHECK(pk::SelectLod({}, 100.0f) == nullptr);
}


TEST_CASE("A pixel's size follows from the view's height and field of view", "[renderer][lod]") {
   // 90 degrees sees 2 m of a wall 1 m away.
   CHECK(pk::GetPixelSize(0.5f * std::numbers::pi_v<float>, 1000) == Catch::Approx(0.002f));
   CHECK(pk::GetPixelSize(0.5f * std::numbers::pi_v<float>, 500) == Catch::Approx(0.004f));
}
