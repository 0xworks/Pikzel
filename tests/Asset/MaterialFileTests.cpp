#include "Pikzel/Asset/MaterialFile.h"

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <string>

namespace pk = Pikzel;


TEST_CASE("Material files round-trip every field, but not the name", "[asset][material]") {
   pk::MaterialAsset material = pk::CreateNewMaterial();
   material.name = "Brick";
   material.baseColorFactor = {0.8f, 0.4f, 0.2f, 0.9f};
   material.baseColorTexture = pk::AssetId{.High = 1, .Low = 2};
   material.normalTexture = pk::AssetId{.High = 3, .Low = 4};
   material.normalScale = -1.5f;
   material.emissiveFactor = {4.0f, 2.0f, 0.0f};
   material.specularColorFactor = {1.5f, 1.0f, 1.0f};
   material.alphaMode = pk::AlphaMode::Mask;
   material.alphaCutoff = 0.25f;
   material.isDoubleSided = true;

   const std::string text = pk::WriteMaterialSource(material);
   CHECK(text.find(R"("format": "Pikzel Material")") != std::string::npos);
   CHECK(text.find(R"("alphaMode": "Mask")") != std::string::npos);
   // Floats are written in their shortest form, not as the doubles they widen to.
   CHECK(text.find("0.8,") != std::string::npos);
   CHECK(text.find("Brick") == std::string::npos);

   pk::MaterialAsset parsed = pk::ParseMaterialSource(text);
   CHECK(parsed.name.empty());
   parsed.name = material.name;
   CHECK(parsed == material);
}


TEST_CASE("Material file fields left out take glTF's defaults", "[asset][material]") {
   const pk::MaterialAsset material = pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 1, "roughness": 0.3})");
   pk::MaterialAsset expected;
   expected.roughnessFactor = 0.3f;
   CHECK(material == expected);
}


TEST_CASE("Material files that are not, or hold bad values, are rejected", "[asset][material]") {
   const auto parse = [](const std::string& fields) {
      return pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 1)" + fields + "}");
   };
   CHECK_THROWS_AS(pk::ParseMaterialSource(R"({"format": "Pikzel Bone Mask", "version": 1})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 2})"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "metallic": 1.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "roughness": "rough")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "baseColor": [1, 1, 1])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "baseColor": [1, 1, 1, 2])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "emissive": [-1, 0, 0])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "normalTexture": "nonsense")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "alphaMode": "Additive")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "doubleSided": 1)"), std::runtime_error);
   // Emissive colors may be brighter than 1.
   CHECK(parse(R"(, "emissive": [10, 5, 0])").emissiveFactor[0] == 10.0f);
}
