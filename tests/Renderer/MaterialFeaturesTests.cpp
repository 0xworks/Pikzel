#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/GpuAssets.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

namespace pk = Pikzel;

namespace {

pk::AssetId MakeTextureId(const uint64_t value) {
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

   SECTION("thin film") {
      material.thinFilmThickness = 0.3f;
      CHECK(pk::GetMaterialFeatures(material) == 0);
      material.thinFilmWeight = 1.0f;
      CHECK(pk::GetMaterialFeatures(material) == pk::MaterialFeatureThinFilm);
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

   material.coatWeight = 1.0f;
   material.fuzzWeight = 1.0f;
   material.specularRoughnessAnisotropy = 1.0f;
   material.thinFilmWeight = 1.0f;
   ids = pk::GetMaterialTextureIds(material);
   CHECK(slot(ids, pk::MaterialBindingCoatWeight) == MakeTextureId(1));
   CHECK(slot(ids, pk::MaterialBindingCoatNormal) == MakeTextureId(2));
   CHECK(slot(ids, pk::MaterialBindingFuzzColor) == MakeTextureId(3));
   CHECK(slot(ids, pk::MaterialBindingSpecularAnisotropy) == MakeTextureId(4));
   CHECK(slot(ids, pk::MaterialBindingThinFilmThickness) == MakeTextureId(5));
}
