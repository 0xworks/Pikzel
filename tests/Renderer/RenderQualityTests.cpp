#include "Pikzel/Renderer/RenderQuality.h"
#include "Pikzel/Renderer/SceneView.h"

#include <catch2/catch_test_macros.hpp>

namespace pk = Pikzel;


TEST_CASE("High quality leaves a view as it is by default", "[renderer][quality]") {
   const pk::SceneView expected;
   // Start from another preset, so that every setting a preset has must be put back.
   pk::SceneView view;
   pk::ApplyRenderQuality(pk::GetRenderQualitySettings(pk::RenderQuality::Low), view);
   pk::ApplyRenderQuality(pk::GetRenderQualitySettings(pk::RenderQuality::High), view);
   CHECK(view.renderScale == expected.renderScale);
   CHECK(view.sampleCount == expected.sampleCount);
   CHECK(view.isAmbientOcclusionEnabled == expected.isAmbientOcclusionEnabled);
   CHECK(view.shadowCascadeCount == expected.shadowCascadeCount);
   CHECK(view.isShadowFilterWide == expected.isShadowFilterWide);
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
         CHECK(settings.shadowCascadeCount <= above.shadowCascadeCount);
         CHECK((!settings.isShadowFilterWide || above.isShadowFilterWide));
         CHECK(settings.shadowMapSize < above.shadowMapSize);
      }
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
