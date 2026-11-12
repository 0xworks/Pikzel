#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Skeleton.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

pk::Skeleton MakeSkeleton() {
   const rtm::vqvf rest = rtm::vqv_identity();
   return pk::Skeleton({"Hips", "Spine", "LeftArm", "RightArm"}, {pk::NoParent, 0, 1, 1}, {rest, rest, rest, rest});
}

}


TEST_CASE("A bone mask resolves to a weight per joint of a skeleton, by name", "[animation][mask]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::BoneMask mask{.weights = {{"Spine", 0.5f}, {"LeftArm", 1.0f}, {"RightArm", 1.0f}}};
   std::array<float, 4> weights{};
   weights.fill(7.0f);

   const std::vector<std::string> missing = pk::ResolveBoneMask(mask, skeleton, weights);
   CHECK(missing.empty());
   // A joint the mask does not name has no weight, whatever was there before.
   CHECK(weights == std::array{0.0f, 0.5f, 1.0f, 1.0f});
}


TEST_CASE("Resolving a bone mask clamps its weights and reports joints the skeleton lacks", "[animation][mask]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::BoneMask mask{.weights = {{"Hips", 2.0f}, {"Spine", -1.0f}, {"LeftArm", std::numeric_limits<float>::quiet_NaN()}, {"mixamorig:Head", 1.0f}}};
   std::array<float, 4> weights{};

   const std::vector<std::string> missing = pk::ResolveBoneMask(mask, skeleton, weights);
   CHECK(missing == std::vector<std::string>{"mixamorig:Head"});
   CHECK(weights == std::array{1.0f, 0.0f, 0.0f, 0.0f});

   std::array<float, 3> tooFew{};
   CHECK_THROWS_AS(pk::ResolveBoneMask(mask, skeleton, tooFew), std::invalid_argument);
}
