#include "Pikzel/Asset/MaterialFile.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <array>
#include <stdexcept>
#include <string>

namespace pk = Pikzel;

using Catch::Matchers::ContainsSubstring;


TEST_CASE("Material files round-trip every field, but not the name", "[asset][material]") {
   pk::MaterialAsset material = pk::CreateNewMaterial();
   material.name = "Brick";
   material.baseWeight = 0.9f;
   material.baseColor = {0.8f, 0.4f, 0.2f};
   material.baseMetalness = 0.25f;
   material.baseDiffuseRoughness = 0.7f;
   material.baseColorTexture = pk::AssetId{.High = 1, .Low = 2};
   material.metalnessRoughnessTexture = pk::AssetId{.High = 5, .Low = 6};
   material.specularWeight = 1.5f;
   material.specularColor = {1.0f, 0.9f, 0.8f};
   material.specularRoughness = 0.35f;
   material.specularIor = 1.33f;
   material.specularWeightTexture = pk::AssetId{.High = 7, .Low = 8};
   material.specularColorTexture = pk::AssetId{.High = 7, .Low = 8};
   material.emissionLuminance = 500.0f;
   material.emissionColor = {4.0f, 2.0f, 0.0f};
   material.emissionColorTexture = pk::AssetId{.High = 9, .Low = 10};
   material.geometryOpacity = 0.6f;
   material.isThinWalled = true;
   material.normalTexture = pk::AssetId{.High = 3, .Low = 4};
   material.normalScale = -1.5f;
   material.occlusionTexture = pk::AssetId{.High = 11, .Low = 12};
   material.occlusionStrength = 0.5f;
   material.alphaMode = pk::AlphaMode::Mask;
   material.alphaCutoff = 0.25f;
   material.isDoubleSided = true;

   const std::string text = pk::WriteMaterialSource(material);
   CHECK(text.find(R"("format": "Pikzel Material")") != std::string::npos);
   CHECK(text.find(R"("version": 2)") != std::string::npos);
   // The parameters have the OpenPBR specification's names.
   CHECK(text.find(R"("specular_ior": 1.33)") != std::string::npos);
   CHECK(text.find(R"("geometry_thin_walled": true)") != std::string::npos);
   CHECK(text.find(R"("alpha_mode": "Mask")") != std::string::npos);
   // Floats are written in their shortest form, not as the doubles they widen to.
   CHECK(text.find("0.8,") != std::string::npos);
   CHECK(text.find("Brick") == std::string::npos);

   pk::MaterialAsset parsed = pk::ParseMaterialSource(text);
   CHECK(parsed.name.empty());
   parsed.name = material.name;
   CHECK(parsed == material);
}


TEST_CASE("Material file fields left out take OpenPBR's defaults", "[asset][material]") {
   const pk::MaterialAsset material = pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 2, "specular_roughness": 0.6})");
   pk::MaterialAsset expected;
   expected.specularRoughness = 0.6f;
   CHECK(material == expected);
   CHECK(expected.baseColor == std::array{0.8f, 0.8f, 0.8f});
   CHECK(expected.specularIor == 1.5f);
}


TEST_CASE("Material files that are not, or hold bad values, are rejected", "[asset][material]") {
   const auto parse = [](const std::string& fields) {
      return pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 2)" + fields + "}");
   };
   CHECK_THROWS_AS(pk::ParseMaterialSource(R"({"format": "Pikzel Bone Mask", "version": 2})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 3})"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "base_metalness": 1.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "base_weight": -0.1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "base_diffuse_roughness": 2)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "specular_roughness": "rough")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "base_color": [1, 1, 1, 1])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "base_color": [1, 1, 2])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "specular_color": [1, 1.5, 1])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "specular_weight": -1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "specular_ior": 0)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "emission_luminance": -1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "emission_color": [-1, 0, 0])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "geometry_opacity": 1.1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "geometry_thin_walled": 1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "geometry_normal_texture": "nonsense")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "alpha_mode": "Additive")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "double_sided": 1)"), std::runtime_error);
   // OpenPBR allows these beyond the usual 0 to 1 (and 1 to 3 for the index of refraction).
   CHECK(parse(R"(, "emission_color": [10, 5, 0])").emissionColor[0] == 10.0f);
   CHECK(parse(R"(, "specular_weight": 2)").specularWeight == 2.0f);
   CHECK(parse(R"(, "specular_ior": 0.75)").specularIor == 0.75f);
}


TEST_CASE("Version 1 material files are refused, saying why", "[asset][material]") {
   const std::string versionOne = R"({"format": "Pikzel Material", "version": 1, "baseColor": [0.8, 0.8, 0.8, 1.0], "metallic": 0.0, "roughness": 0.5})";
   CHECK_THROWS_WITH(pk::ParseMaterialSource(versionOne), ContainsSubstring("version 1") && ContainsSubstring("no longer reads") && ContainsSubstring("OpenPBR"));
}
