#pragma once

#include "Pikzel/Renderer/AutoExposure.h"
#include "Pikzel/Renderer/DebugLine.h"

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <numbers>
#include <span>

namespace Pikzel {

struct Camera;

// Where the scene is seen from, and how the camera exposes it. Passed to every
// SceneRenderer::Render call.
//
// The renderer takes a view rather than finding a camera in the scene itself, because what is
// rendered is the caller's choice: a game renders its active Camera entity (CreateSceneView,
// below), while an editor renders from a camera of its own that is not part of the scene.
struct SceneView {
   // World to view space, as made by CreateLookAtMatrix.
   rtm::matrix4x4f viewMatrix = rtm::matrix_identity();
   // The camera's position, and the unit direction it looks in, in world space. They must
   // agree with viewMatrix.
   rtm::vector4f position = rtm::vector_zero();
   rtm::vector4f forward = rtm::vector_set(0.0f, 0.0f, -1.0f);
   float verticalFov = std::numbers::pi_v<float> / 3.0f;
   // With reversed-Z and an infinite far plane, the near plane can be very close without
   // hurting depth precision much.
   float nearDistance = 0.1f;
   // Set for the first frame after a cut: a change to another camera, or another scene. What fades
   // from frame to frame then starts afresh, so spot and point lights have their shadows at once (see
   // LightSelection.h). Automatic exposure is the caller's to reset (AutoExposure::Reset).
   bool isCameraCut = false;
   // The camera's exposure value (see Exposure.h). With automatic exposure, only until the
   // first measurement.
   float ev100 = 15.0f;
   // Choose the exposure by measuring the rendered image, adapting over time, instead of using
   // ev100 (see AutoExposure.h). Needs autoExposure, the state that is kept from frame to frame,
   // which the caller owns; without it, ev100 is used.
   bool isAutoExposureEnabled = false;
   AutoExposureSettings autoExposureSettings;
   AutoExposure* autoExposure = nullptr;
   // How much of the image is spread into a glow around it, as a lens scatters light (see
   // "Bloom" in docs/SceneRenderer.md): the fraction of each pixel's light replaced by the
   // blurred image. It shows only around light much brighter than its surroundings, such as
   // highlights, the sun and emissive surfaces. 0 turns bloom off, skipping its passes.
   float bloomStrength = 0.04f;
   // Enlarge the bloom image to the target's size with a tent filter of nine lookups a pixel, rather
   // than one bilinear lookup, which can show faint squares around small, very bright lights.
   bool isBloomFilterWide = true;
   // Samples per pixel of the scene's colour and depth: 1, 2, 4 or 8 (see "Multisampling" in
   // docs/SceneRenderer.md). More smooth triangles' edges, and the edges of alpha-tested
   // (cut-out) surfaces, which are drawn with alpha to coverage when this is above 1. A count
   // the device does not support falls back to the largest it does below it.
   uint32_t sampleCount = 4;
   // The size the scene is drawn at, as a fraction of the target's width and height, above 0 and up
   // to 1. Below 1, tone mapping enlarges it to the target's size (see "Render scale" in
   // docs/SceneRenderer.md); lines are still drawn at full size. The caller's depth target is
   // then left as it was, since the scene's depth is of another size.
   float renderScale = 1.0f;
   // The most rows of pixels the scene is drawn with, or 0 for no limit. On a target so large that
   // renderScale would give more, the scale is lowered to fit (see GetRenderScale). A fraction alone
   // makes a 4K display cost four times what a 1080p one does.
   uint32_t maxRenderHeight = 0;
   // How many pixels a mesh's surface may be out by for a simpler level of detail to be drawn in its
   // place (see LevelOfDetail.h). 0 draws every mesh in full, in the shadow maps too.
   float lodPixelError = 1.0f;
   // How many cascades the directional light's shadows are split into, from 1 to 4 (see
   // ShadowCascades.h). Each is a pass over the scene; fewer stretch each map over more of the view.
   uint32_t shadowCascadeCount = 4;
   // How far from the camera the directional light's shadows reach, in metres, or 0 for as far as the
   // scene does. They fade out over the last part of it. Nearer, the cascades cover less, so shadows
   // are sharper and fewer objects are drawn into them, but surfaces further away are lit as if
   // nothing were in the light's way.
   float maxShadowDistance = 0.0f;
   // Soften shadow edges (of directional and spot lights) with nine lookups, over about four texels,
   // rather than four, over about three.
   bool isShadowFilterWide = true;
   // Darken the light from the surroundings where nearby geometry hides part of them, such as
   // under a character's feet and in corners (see "Ambient occlusion" in docs/Lighting.md). Off skips the
   // depth prepass and the ambient occlusion passes.
   bool isAmbientOcclusionEnabled = true;
   // Work out ambient occlusion for a quarter of the pixels, at half the size drawn, and enlarge it
   // keeping surfaces' edges sharp. Costs about half as much. Fine contact shadows are softer, and
   // things only a pixel or two wide get the ambient occlusion of what is behind them.
   bool isAmbientOcclusionHalfResolution = false;
   // The distance, in metres, within which geometry occludes. About half a character's height
   // darkens contact areas and creases without darkening whole rooms.
   float ambientOcclusionRadius = 0.75f;
   // How strongly ambient occlusion darkens, from 0 (not at all) to 1 (as computed). 1 is
   // physically right; less is an artistic choice.
   float ambientOcclusionStrength = 1.0f;
   // Tint each shadow cascade a different colour, to show where they begin and end.
   bool isCascadeViewEnabled = false;
   // Show how many lights each surface's light cluster lists (see LightClusters.h) in place of the
   // scene: black for none, then blue through green and yellow to red, for 16 or more. Lights that
   // reach everywhere, which every pixel uses, are not counted.
   bool isLightClusterViewEnabled = false;
   // Off lights every pixel with every light, whether or not it reaches it. The image is the same but
   // for rounding, and slower with many lights: it is there to check and to measure the clusters.
   bool isLightClusteringEnabled = true;
   // Draw every posed skeleton over the scene: a line for each bone, and each joint's axes
   // (x red, y green, z blue) scaled by its length.
   bool isSkeletonViewEnabled = false;
   // Show the ambient occlusion alone, as grey, in place of the scene. Shows nothing when
   // ambient occlusion is off.
   bool isAmbientOcclusionViewEnabled = false;
   // Lines to draw over the scene (see DebugLine), which must outlive the Render call.
   std::span<const DebugLine> debugLines;
};

// The fraction of a target's width and height that view is drawn at, for a target targetHeight pixels
// high: its renderScale, lowered if need be to keep to its maxRenderHeight.
float GetRenderScale(const SceneView& view, uint32_t targetHeight);

// The view through a Camera component whose entity has the world transform world (its
// WorldTransform::Matrix). The camera looks down the transform's -Z axis with its Y axis up;
// any scale in the transform is ignored. The debug options are left off. If the camera exposes
// automatically, so does the view, but the caller must still give it an AutoExposure.
//
// Needs no GPU, so a game's view can be worked out, and tested, without a graphics device.
SceneView CreateSceneView(const Camera& camera, const rtm::matrix3x4f& world);

}
