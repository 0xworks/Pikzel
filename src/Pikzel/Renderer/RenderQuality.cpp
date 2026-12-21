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
            .sampleCount = 2,
            .isAmbientOcclusionEnabled = false,
            .shadowCascadeCount = 3,
            .isShadowFilterWide = false,
            .shadowMapSize = 1024,
         };
      case RenderQuality::Medium:
         return {
            .renderScale = 0.8f,
            .sampleCount = 2,
            .shadowMapSize = 1536,
         };
      case RenderQuality::High:
         break;
   }
   return {};
}


void
ApplyRenderQuality(const RenderQualitySettings& settings, SceneView& view) {
   view.renderScale = settings.renderScale;
   view.sampleCount = settings.sampleCount;
   view.isAmbientOcclusionEnabled = settings.isAmbientOcclusionEnabled;
   view.shadowCascadeCount = settings.shadowCascadeCount;
   view.isShadowFilterWide = settings.isShadowFilterWide;
}


RenderQuality
ChooseRenderQuality(const GraphicsDevice& device) {
   return device.IsIntegrated() ? RenderQuality::Low : RenderQuality::High;
}

}
