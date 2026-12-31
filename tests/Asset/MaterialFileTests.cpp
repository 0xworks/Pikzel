#include "PikzelAssetPipeline/MaterialFile.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <nlohmann/json.hpp>

#include <array>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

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
   material.specularRoughnessAnisotropy = 0.6f;
   material.specularAnisotropyTexture = pk::AssetId{.High = 13, .Low = 14};
   material.transmissionWeight = 0.9f;
   material.transmissionColor = {0.5f, 0.75f, 1.0f};
   material.transmissionDepth = 0.02f;
   material.transmissionWeightTexture = pk::AssetId{.High = 27, .Low = 28};
   material.thinFilmWeight = 0.75f;
   material.thinFilmThickness = 0.4f;
   material.thinFilmIor = 1.3f;
   material.thinFilmWeightTexture = pk::AssetId{.High = 15, .Low = 16};
   material.thinFilmThicknessTexture = pk::AssetId{.High = 17, .Low = 18};
   material.thinFilmThicknessMin = 0.1f;
   material.coatWeight = 0.5f;
   material.coatColor = {0.9f, 0.7f, 0.5f};
   material.coatRoughness = 0.2f;
   material.coatIor = 1.45f;
   material.coatDarkening = 0.25f;
   material.coatWeightTexture = pk::AssetId{.High = 19, .Low = 20};
   material.coatRoughnessTexture = pk::AssetId{.High = 21, .Low = 22};
   material.coatNormalTexture = pk::AssetId{.High = 23, .Low = 24};
   material.coatNormalScale = 0.5f;
   material.fuzzWeight = 0.8f;
   material.fuzzColor = {0.2f, 0.3f, 0.4f};
   material.fuzzRoughness = 0.65f;
   material.fuzzColorTexture = pk::AssetId{.High = 25, .Low = 26};
   material.fuzzRoughnessTexture = pk::AssetId{.High = 25, .Low = 26};
   material.emissionLuminance = 500.0f;
   material.emissionColor = {4.0f, 2.0f, 0.0f};
   material.emissionColorTexture = pk::AssetId{.High = 9, .Low = 10};
   material.geometryOpacity = 0.6f;
   material.isThinWalled = true;
   material.normalTexture = pk::AssetId{.High = 3, .Low = 4};
   material.normalScale = -1.5f;
   material.tangentRotation = 1.25f;
   material.occlusionTexture = pk::AssetId{.High = 11, .Low = 12};
   material.occlusionStrength = 0.5f;
   material.transmissionThickness = 0.05f;
   material.transmissionThicknessTexture = pk::AssetId{.High = 29, .Low = 30};
   material.alphaMode = pk::AlphaMode::Mask;
   material.alphaCutoff = 0.25f;
   material.isDoubleSided = true;
   material.grid = {
      .isEnabled = true,
      .space = pk::GridSpace::Object,
      .cellSize = 0.5f,
      .lineWidth = 0.03f,
      .lineColor = {0.1f, 0.2f, 0.3f},
      .subdivisions = 10,
      .secondaryLineWidth = 0.005f,
      .secondaryStrength = 0.75f,
      .checkerStrength = 0.2f,
      .floorColor = {0.9f, 0.8f, 0.7f},
      .wallColor = {0.6f, 0.5f, 0.4f},
      .blendSharpness = 16.0f,
   };

   const std::string text = pk::WriteMaterialSource(material);
   CHECK(text.find(R"("format": "Pikzel Material")") != std::string::npos);
   CHECK(text.find(R"("version": 2)") != std::string::npos);
   // The parameters have the OpenPBR specification's names.
   CHECK(text.find(R"("specular_ior": 1.33)") != std::string::npos);
   CHECK(text.find(R"("geometry_thin_walled": true)") != std::string::npos);
   CHECK(text.find(R"("coat_darkening": 0.25)") != std::string::npos);
   CHECK(text.find(R"("fuzz_roughness": 0.65)") != std::string::npos);
   CHECK(text.find(R"("thin_film_thickness": 0.4)") != std::string::npos);
   CHECK(text.find(R"("specular_roughness_anisotropy": 0.6)") != std::string::npos);
   // Lengths are in metres.
   CHECK(text.find(R"("transmission_depth": 0.02)") != std::string::npos);
   CHECK(text.find(R"("thickness": 0.05)") != std::string::npos);
   CHECK(text.find(R"("alpha_mode": "Mask")") != std::string::npos);
   CHECK(text.find(R"("grid_space": "Object")") != std::string::npos);
   CHECK(text.find(R"("grid_subdivisions": 10)") != std::string::npos);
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


TEST_CASE("Material files written before the grid pattern have none", "[asset][material]") {
   const pk::MaterialAsset material = pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 2, "base_color": [0.5, 0.5, 0.5]})");
   CHECK(material.grid == pk::MaterialGrid{});
   CHECK_FALSE(material.grid.isEnabled);
}


TEST_CASE("Material files without the optional layers leave them off", "[asset][material]") {
   // A version 2 file written before the coat, fuzz, thin film and anisotropy existed: each
   // takes OpenPBR's default, whose weight of 0 leaves the layer out.
   const pk::MaterialAsset material = pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 2, "base_color": [0.5, 0.5, 0.5]})");
   CHECK(material.coatWeight == 0.0f);
   CHECK(material.coatIor == 1.6f);
   CHECK(material.coatDarkening == 1.0f);
   CHECK(material.coatColor == std::array{1.0f, 1.0f, 1.0f});
   CHECK(material.fuzzWeight == 0.0f);
   CHECK(material.fuzzRoughness == 0.5f);
   CHECK(material.thinFilmWeight == 0.0f);
   CHECK(material.thinFilmThickness == 0.5f);
   CHECK(material.thinFilmIor == 1.4f);
   CHECK(material.specularRoughnessAnisotropy == 0.0f);
   CHECK(material.tangentRotation == 0.0f);
   CHECK(material.transmissionWeight == 0.0f);
   CHECK(material.transmissionColor == std::array{1.0f, 1.0f, 1.0f});
   CHECK(material.transmissionDepth == 0.0f);
   CHECK(material.transmissionThickness == 0.0f);
   CHECK_FALSE(material.isThinWalled);

   // A new material is darkened by its coat, as OpenPBR's default is; glTF imports are not.
   CHECK(pk::CreateNewMaterial().coatDarkening == 1.0f);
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
   CHECK_THROWS_AS(parse(R"(, "coat_weight": 1.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "coat_color": [1, 1, 1.1])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "coat_roughness": -0.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "coat_ior": 0)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "coat_darkening": 2)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "coat_weight_texture": "nonsense")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "fuzz_weight": -0.1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "fuzz_color": [2, 0, 0])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "fuzz_roughness": 1.01)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "specular_roughness_anisotropy": 1.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "thin_film_weight": 1.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "thin_film_thickness": -0.1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "thin_film_ior": -1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "thin_film_thickness_texture_min": -1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "geometry_tangent_rotation": "left")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "transmission_weight": 1.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "transmission_weight": -0.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "transmission_color": [1, 1.2, 1])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "transmission_depth": -0.01)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "transmission_weight_texture": "nonsense")"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "thickness": -1)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "thickness_texture": 5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_enabled": 1)"), std::runtime_error);
   CHECK_THROWS_WITH(parse(R"(, "grid_space": "Screen")"), ContainsSubstring("World or Object"));
   CHECK_THROWS_AS(parse(R"(, "grid_cell_size": 0)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_line_width": -0.01)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_line_color": [0, 0, 1.5])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_subdivisions": 0)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_subdivisions": 2.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_subdivisions": -4)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_secondary_strength": 1.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_checker_strength": -0.5)"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"(, "grid_blend_sharpness": 0.5)"), std::runtime_error);
   CHECK_THROWS_WITH(parse(R"(, "alpha_mode": "Additive")"), ContainsSubstring("Opaque, Mask or Blend"));
   // OpenPBR allows these beyond the usual 0 to 1 (and 1 to 3 for the index of refraction).
   CHECK(parse(R"(, "emission_color": [10, 5, 0])").emissionColor[0] == 10.0f);
   CHECK(parse(R"(, "specular_weight": 2)").specularWeight == 2.0f);
   CHECK(parse(R"(, "specular_ior": 0.75)").specularIor == 0.75f);
   CHECK(parse(R"(, "coat_ior": 3.5)").coatIor == 3.5f);
   CHECK(parse(R"(, "thin_film_thickness": 2.5)").thinFilmThickness == 2.5f);
   CHECK(parse(R"(, "transmission_depth": 25)").transmissionDepth == 25.0f);
}


TEST_CASE("Version 1 material files are refused, saying why", "[asset][material]") {
   const std::string versionOne = R"({"format": "Pikzel Material", "version": 1, "baseColor": [0.8, 0.8, 0.8, 1.0], "metallic": 0.0, "roughness": 0.5})";
   CHECK_THROWS_WITH(pk::ParseMaterialSource(versionOne), ContainsSubstring("version 1") && ContainsSubstring("no longer reads") && ContainsSubstring("OpenPBR"));
}


TEST_CASE("A material holding numbers JSON cannot hold still saves a file that loads", "[asset][material]") {
   constexpr float infinity = std::numeric_limits<float>::infinity();
   constexpr float max = std::numeric_limits<float>::max();
   // A number too large for a float, as a hand-written file may have, is read as an infinity.
   pk::MaterialAsset material = pk::ParseMaterialSource(R"({"format": "Pikzel Material", "version": 2, "emission_luminance": 1e300})");
   REQUIRE(material.emissionLuminance == infinity);
   material.normalScale = -infinity;
   material.emissionColor = {infinity, 0.5f, std::numeric_limits<float>::quiet_NaN()};
   material.baseMetalness = std::numeric_limits<float>::quiet_NaN();
   // The largest float is outside the range of a roughness, and 0 of an index of refraction and a
   // cell size: they take their defaults.
   material.specularRoughness = infinity;
   material.specularIor = std::numeric_limits<float>::quiet_NaN();
   material.grid.cellSize = -infinity;

   pk::MaterialAsset expected;
   expected.emissionLuminance = max;
   expected.normalScale = -max;
   expected.emissionColor = {max, 0.5f, 0.0f};
   expected.baseMetalness = 0.0f;
   CHECK(pk::ParseMaterialSource(pk::WriteMaterialSource(material)) == expected);
}


TEST_CASE("Every field written to a material file is described", "[asset][material]") {
   // The writer has its own list of the fields, which the reader's has to match.
   const auto written = nlohmann::ordered_json::parse(pk::WriteMaterialSource(pk::CreateNewMaterial()));
   std::vector<std::string> names = {"format", "version"};
   for (const pk::MaterialFieldDescription& field : pk::DescribeMaterialFields()) {
      names.push_back(field.name);
   }
   std::vector<std::string> keys;
   for (const auto& [key, value] : written.items()) {
      keys.push_back(key);
   }
   CHECK(names == keys);
}
