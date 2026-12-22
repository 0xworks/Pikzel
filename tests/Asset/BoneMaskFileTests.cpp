#include "PikzelAssetPipeline/BoneMaskFile.h"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>

namespace pk = Pikzel;


TEST_CASE("Bone mask files round-trip, listing only weighted joints, by name", "[asset][mask]") {
   const pk::BoneMaskSource source{.skeleton = {.High = 1, .Low = 2}, .mask = {.weights = {{"Spine", 0.5f}, {"LeftArm", 1.0f}}}};
   const std::string text = pk::WriteBoneMaskSource(source);
   CHECK(text.find(R"("format": "Pikzel Bone Mask")") != std::string::npos);
   // Sorted by name, so that the file changes little when a mask is edited.
   CHECK(text.find("LeftArm") < text.find("Spine"));
   CHECK(pk::ParseBoneMaskSource(text) == source);

   // A mask with no skeleton chosen yet.
   CHECK(pk::ParseBoneMaskSource(pk::WriteBoneMaskSource({})) == pk::BoneMaskSource{});
}


TEST_CASE("Bone mask files that are not, or hold bad weights, are rejected", "[asset][mask]") {
   CHECK_THROWS_AS(pk::ParseBoneMaskSource(R"({"format": "Pikzel Graph", "version": 1})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseBoneMaskSource(R"({"format": "Pikzel Bone Mask", "version": 2})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseBoneMaskSource(R"({"format": "Pikzel Bone Mask", "version": 1, "skeleton": "nonsense"})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseBoneMaskSource(R"({"format": "Pikzel Bone Mask", "version": 1, "weights": {"Spine": 1.5}})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseBoneMaskSource(R"({"format": "Pikzel Bone Mask", "version": 1, "weights": {"Spine": "all"}})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseBoneMaskSource(R"({"format": "Pikzel Bone Mask", "version": 1, "weights": [1]})"), std::runtime_error);
}
