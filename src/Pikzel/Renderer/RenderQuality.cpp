#include "Pikzel/Renderer/RenderQuality.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneView.h"

namespace Pikzel {

RenderQualitySettings
GetRenderQualitySettings(const RenderQuality quality) {
   switch (quality) {
      case RenderQuality::Low:
         // Two samples rather than one: at this scale, unsmoothed edges would be enlarged into
         // steps wider than a pixel.
         return {
            .renderScale = 0.65f,
            .maxRenderHeight = 800,
            .sampleCount = 2,
            .isAmbientOcclusionEnabled = false,
            .shadowCascadeCount = 3,
            .maxShadowDistance = 100.0f,
            .isShadowFilterWide = false,
            .isBloomFilterWide = false,
            .shadowMapSize = 1024,
            .textureAnisotropy = 2,
         };
      case RenderQuality::Medium:
         return {
            .renderScale = 0.8f,
            .maxRenderHeight = 1440,
            .sampleCount = 2,
            .isAmbientOcclusionHalfResolution = true,
            .shadowMapSize = 1536,
            .textureAnisotropy = 4,
         };
      case RenderQuality::High:
         break;
   }
   return {};
}


void
ApplyRenderQuality(const RenderQualitySettings& settings, SceneView& view) {
   view.renderScale = settings.renderScale;
   view.maxRenderHeight = settings.maxRenderHeight;
   view.sampleCount = settings.sampleCount;
   view.isAmbientOcclusionEnabled = settings.isAmbientOcclusionEnabled;
   view.isAmbientOcclusionHalfResolution = settings.isAmbientOcclusionHalfResolution;
   view.shadowCascadeCount = settings.shadowCascadeCount;
   view.maxShadowDistance = settings.maxShadowDistance;
   view.isShadowFilterWide = settings.isShadowFilterWide;
   view.isBloomFilterWide = settings.isBloomFilterWide;
}


RenderQuality
ChooseRenderQuality(const GraphicsDevice& device) {
   return device.IsIntegrated() ? RenderQuality::Low : RenderQuality::High;
}

}
