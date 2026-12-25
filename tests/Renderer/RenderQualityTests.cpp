#include "Pikzel/Renderer/RenderQuality.h"
#include "Pikzel/Renderer/SceneView.h"

#include <catch2/catch_test_macros.hpp>

namespace pk = Pikzel;


TEST_CASE("High quality leaves a view as it is by default", "[renderer][quality]") {
   const pk::SceneView expected;
   // Start from the other presets, so that every setting a preset has must be put back.
   pk::SceneView view;
   pk::ApplyRenderQuality(pk::GetRenderQualitySettings(pk::RenderQuality::Low), view);
   pk::ApplyRenderQuality(pk::GetRenderQualitySettings(pk::RenderQuality::Medium), view);
   pk::ApplyRenderQuality(pk::GetRenderQualitySettings(pk::RenderQuality::High), view);
   CHECK(view.renderScale == expected.renderScale);
   CHECK(view.sampleCount == expected.sampleCount);
   CHECK(view.isAmbientOcclusionEnabled == expected.isAmbientOcclusionEnabled);
   CHECK(view.isAmbientOcclusionHalfResolution == expected.isAmbientOcclusionHalfResolution);
   CHECK(view.shadowCascadeCount == expected.shadowCascadeCount);
   CHECK(view.isShadowFilterWide == expected.isShadowFilterWide);
   CHECK(view.maxRenderHeight == expected.maxRenderHeight);
   CHECK(view.isBloomFilterWide == expected.isBloomFilterWide);
   CHECK(view.maxShadowDistance == expected.maxShadowDistance);
}


TEST_CASE("Each quality preset costs no more than the one above it", "[renderer][quality]") {
   for (int32_t i = 0; i < pk::RenderQualityCount; ++i) {
      const pk::RenderQualitySettings settings = pk::GetRenderQualitySettings(static_cast<pk::RenderQuality>(i));
      CHECK(settings.renderScale > 0.0f);
      CHECK(settings.renderScale <= 1.0f);
      if (i + 1 < pk::RenderQualityCount) {
         const pk::RenderQualitySettings above = pk::GetRenderQualitySettings(static_cast<pk::RenderQuality>(i + 1));
         CHECK(settings.renderScale < above.renderScale);
         CHECK(settings.sampleCount <= above.sampleCount);
         CHECK((!settings.isAmbientOcclusionEnabled || above.isAmbientOcclusionEnabled));
         CHECK((!settings.isAmbientOcclusionEnabled || settings.isAmbientOcclusionHalfResolution || !above.isAmbientOcclusionHalfResolution));
         CHECK(settings.shadowCascadeCount <= above.shadowCascadeCount);
         CHECK((!settings.isShadowFilterWide || above.isShadowFilterWide));
         CHECK(settings.shadowMapSize < above.shadowMapSize);
         CHECK((!settings.isBloomFilterWide || above.isBloomFilterWide));
         CHECK(settings.textureAnisotropy < above.textureAnisotropy);
         // 0 is no limit.
         CHECK((above.maxShadowDistance == 0.0f || (settings.maxShadowDistance > 0.0f && settings.maxShadowDistance <= above.maxShadowDistance)));
         CHECK(settings.maxRenderHeight > 0);
         CHECK((above.maxRenderHeight == 0 || settings.maxRenderHeight < above.maxRenderHeight));
      }
   }
}


TEST_CASE("A view's render scale is lowered only on targets too high for its limit", "[renderer][quality]") {
   pk::SceneView view;
   view.renderScale = 0.5f;
   SECTION("no limit") {
      CHECK(pk::GetRenderScale(view, 4320) == 0.5f);
   }
   SECTION("a limit") {
      view.maxRenderHeight = 800;
      CHECK(pk::GetRenderScale(view, 1080) == 0.5f);
      CHECK(pk::GetRenderScale(view, 1600) == 0.5f);
      CHECK(pk::GetRenderScale(view, 3200) == 0.25f);
      // Never enlarged to reach the limit.
      CHECK(pk::GetRenderScale(view, 100) == 0.5f);
   }
}


TEST_CASE("A quality preset leaves the camera's part of a view alone", "[renderer][quality]") {
   pk::SceneView view;
   view.verticalFov = 0.5f;
   view.ev100 = 3.0f;
   view.bloomStrength = 0.2f;
   pk::ApplyRenderQuality(pk::GetRenderQualitySettings(pk::RenderQuality::Low), view);
   CHECK(view.renderScale < 1.0f);
   CHECK(view.verticalFov == 0.5f);
   CHECK(view.ev100 == 3.0f);
   CHECK(view.bloomStrength == 0.2f);
}
