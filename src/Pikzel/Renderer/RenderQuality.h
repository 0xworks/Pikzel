#pragma once

#include <cstdint>

namespace Pikzel {

class GraphicsDevice;
struct SceneView;

// How much of the GPU's time to spend on how the game looks: one choice, as a game's settings menu
// offers it, that stands for several of the renderer's settings (see "Quality presets" in
// docs/SceneRenderer.md). The values are shared with scripts (Pikzel.RenderQuality), and must match.
enum class RenderQuality : int32_t {
   Low,
   Medium,
   High,
};

inline constexpr int32_t RenderQualityCount = 3;

// What a preset sets. The fields are SceneView's, apart from shadowMapSize and textureAnisotropy,
// which belong to the renderer (SceneRenderer::SetShadowMapSize and SetTextureAnisotropy), as every
// view shares its shadow maps and materials.
struct RenderQualitySettings {
   float renderScale = 1.0f;
   uint32_t maxRenderHeight = 0;
   uint32_t sampleCount = 4;
   bool isAmbientOcclusionEnabled = true;
   bool isAmbientOcclusionHalfResolution = false;
   uint32_t shadowCascadeCount = 4;
   float maxShadowDistance = 0.0f;
   bool isShadowFilterWide = true;
   bool isBloomFilterWide = true;
   uint32_t shadowMapSize = 2048;
   uint32_t textureAnisotropy = 16;
};

// High is the renderer's defaults. The others give up what costs the most for what it shows.
RenderQualitySettings GetRenderQualitySettings(RenderQuality quality);

// Sets the view's part of settings, leaving the rest of the view (its camera, exposure, bloom strength)
// alone.
void ApplyRenderQuality(const RenderQualitySettings& settings, SceneView& view);

// The preset to start with on this GPU, until the player chooses: Low on an integrated GPU, which
// shares the CPU's memory and power, and High otherwise. It goes by the kind of GPU, not a
// measurement, so an old graphics card starts too high, and a fast integrated GPU too low.
RenderQuality ChooseRenderQuality(const GraphicsDevice& device);

}
