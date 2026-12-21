#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/GpuAssets.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

namespace pk = Pikzel;

namespace {

pk::AssetId
MakeTextureId(const uint64_t value) {
   return pk::AssetId{.High = value, .Low = value};
}

}


TEST_CASE("A material without optional layers uses no features", "[renderer][material]") {
   const pk::MaterialAsset material;
   CHECK(pk::GetMaterialFeatures(material) == 0);
}


TEST_CASE("Each optional layer sets its feature bit only when it is used", "[renderer][material]") {
   pk::MaterialAsset material;

   SECTION("coat") {
      material.coatRoughness = 0.5f;
      material.coatColor = {0.5f, 0.2f, 0.1f};
      CHECK(pk::GetMaterialFeatures(material) == 0);
      material.coatWeight = 0.25f;
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureCoat);
   }

   SECTION("fuzz") {
      material.fuzzColor = {0.5f, 0.2f, 0.1f};
      CHECK(pk::GetMaterialFeatures(material) == 0);
      material.fuzzWeight = 1.0f;
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureFuzz);
   }

   SECTION("anisotropy") {
      material.tangentRotation = 1.0f;
      material.specularAnisotropyTexture = MakeTextureId(1);
      CHECK(pk::GetMaterialFeatures(material) == 0);
      material.specularRoughnessAnisotropy = 0.5f;
      CHECK(pk::GetMaterialFeatures(material) == (pk::MaterialFeatureAnisotropy | pk::MaterialFeatureAnisotropyTexture));
      material.specularAnisotropyTexture.reset();
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureAnisotropy);
   }

   SECTION("transmission") {
      material.transmissionColor = {0.5f, 0.2f, 0.1f};
      material.transmissionThickness = 0.1f;
      CHECK(pk::GetMaterialFeatures(material) == 0);
      material.transmissionWeight = 1.0f;
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureTransmission);
      // A metal has no dielectric body to transmit through.
      material.baseMetalness = 1.0f;
      CHECK(pk::GetMaterialFeatures(material) == 0);
      // Unless a metalness texture can make parts of it dielectric: glTF leaves the factor at its
      // default of 1 when the texture holds the metalness.
      material.metalnessRoughnessTexture = MakeTextureId(1);
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureTransmission);
   }

   SECTION("thin film") {
      material.thinFilmThickness = 0.3f;
      CHECK(pk::GetMaterialFeatures(material) == 0);
      material.thinFilmWeight = 1.0f;
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureThinFilm);
   }

   SECTION("grid") {
      material.grid.cellSize = 0.5f;
      CHECK(pk::GetMaterialFeatures(material) == 0);
      material.grid.isEnabled = true;
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureGrid);
   }
}


TEST_CASE("Only the textures a material has are read", "[renderer][material]") {
   pk::MaterialAsset material;

   SECTION("textures nearly every material has") {
      material.baseColorTexture = MakeTextureId(1);
      material.normalTexture = MakeTextureId(2);
      material.metalnessRoughnessTexture = MakeTextureId(3);
      CHECK(pk::GetMaterialFeatures(material) == 0);
   }

   SECTION("textures few materials have") {
      material.emissionColorTexture = MakeTextureId(1);
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureEmissionTexture);
      material.specularWeightTexture = MakeTextureId(2);
      material.specularColorTexture = MakeTextureId(2);
      CHECK(pk::GetMaterialFeatures(material) == (pk::MaterialFeatureEmissionTexture | pk::MaterialFeatureSpecularWeightTexture | pk::MaterialFeatureSpecularColorTexture));
   }

   SECTION("occlusion") {
      material.occlusionTexture = MakeTextureId(1);
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureOcclusionTexture);
      material.metalnessRoughnessTexture = MakeTextureId(2);
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureOcclusionTexture);
      // One texture for all three is read once.
      material.metalnessRoughnessTexture = MakeTextureId(1);
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeaturePackedOcclusion);
   }
}


TEST_CASE("Textures of unused layers are not bound", "[renderer][material]") {
   pk::MaterialAsset material;
   material.coatWeightTexture = MakeTextureId(1);
   material.coatNormalTexture = MakeTextureId(2);
   material.fuzzColorTexture = MakeTextureId(3);
   material.specularAnisotropyTexture = MakeTextureId(4);
   material.thinFilmThicknessTexture = MakeTextureId(5);
   material.baseColorTexture = MakeTextureId(6);
   material.transmissionWeightTexture = MakeTextureId(7);
   material.transmissionThicknessTexture = MakeTextureId(8);

   const auto slot = [](const auto& ids, const pk::MaterialBinding binding) {
      return ids[binding - pk::MaterialBindingBaseColor];
   };

   auto ids = pk::GetMaterialTextureIds(material);
   CHECK(slot(ids, pk::MaterialBindingBaseColor) == MakeTextureId(6));
   CHECK_FALSE(slot(ids, pk::MaterialBindingCoatWeight));
   CHECK_FALSE(slot(ids, pk::MaterialBindingCoatNormal));
   CHECK_FALSE(slot(ids, pk::MaterialBindingFuzzColor));
   CHECK_FALSE(slot(ids, pk::MaterialBindingSpecularAnisotropy));
   CHECK_FALSE(slot(ids, pk::MaterialBindingThinFilmThickness));
   CHECK_FALSE(slot(ids, pk::MaterialBindingTransmissionWeight));
   CHECK_FALSE(slot(ids, pk::MaterialBindingTransmissionThickness));

   material.coatWeight = 1.0f;
   material.fuzzWeight = 1.0f;
   material.specularRoughnessAnisotropy = 1.0f;
   material.thinFilmWeight = 1.0f;
   material.transmissionWeight = 1.0f;
   ids = pk::GetMaterialTextureIds(material);
   CHECK(slot(ids, pk::MaterialBindingCoatWeight) == MakeTextureId(1));
   CHECK(slot(ids, pk::MaterialBindingCoatNormal) == MakeTextureId(2));
   CHECK(slot(ids, pk::MaterialBindingFuzzColor) == MakeTextureId(3));
   CHECK(slot(ids, pk::MaterialBindingSpecularAnisotropy) == MakeTextureId(4));
   CHECK(slot(ids, pk::MaterialBindingThinFilmThickness) == MakeTextureId(5));
   CHECK(slot(ids, pk::MaterialBindingTransmissionWeight) == MakeTextureId(7));
   CHECK(slot(ids, pk::MaterialBindingTransmissionThickness) == MakeTextureId(8));

   // A thin-walled surface has no thickness, so its thickness texture is not bound.
   material.isThinWalled = true;
   ids = pk::GetMaterialTextureIds(material);
   CHECK(slot(ids, pk::MaterialBindingTransmissionWeight) == MakeTextureId(7));
   CHECK_FALSE(slot(ids, pk::MaterialBindingTransmissionThickness));
}
