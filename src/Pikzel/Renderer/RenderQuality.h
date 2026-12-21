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

// What a preset sets. The fields are SceneView's, apart from shadowMapSize, which belongs to the
// renderer (SceneRenderer::SetShadowMapSize), as every view shares its shadow maps.
struct RenderQualitySettings {
   float renderScale = 1.0f;
   uint32_t sampleCount = 4;
   bool isAmbientOcclusionEnabled = true;
   uint32_t shadowCascadeCount = 4;
   bool isShadowFilterWide = true;
   uint32_t shadowMapSize = 2048;
};

// High is the renderer's defaults. The others give up what costs the most for what it shows.
RenderQualitySettings GetRenderQualitySettings(RenderQuality quality);

// Sets the view's part of settings, leaving the rest of the view (its camera, exposure, bloom)
// alone.
void ApplyRenderQuality(const RenderQualitySettings& settings, SceneView& view);

// The preset to start with on this GPU, until the player chooses: Low on an integrated GPU, which
// shares the CPU's memory and power, and High otherwise. It goes by the kind of GPU, not a
// measurement, so an old graphics card starts too high, and a fast integrated GPU too low.
RenderQuality ChooseRenderQuality(const GraphicsDevice& device);

}
