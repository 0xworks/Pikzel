#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Environment.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <vector>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class Scene;
class SwapChain;
struct Frame;
struct GpuMaterial;
struct GpuMesh;
struct RenderModel;
class RenderTarget;
struct ScissorRect;

// Where the scene is seen from, and how the camera exposes it. Passed to every
// SceneRenderer::Render call: the camera is not (yet) part of the scene.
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
   // The camera's exposure value (see Exposure.h).
   float ev100 = 15.0f;
   // Tint each shadow cascade a different colour, to show where they begin and end.
   bool isCascadeViewEnabled = false;
};

// Draws a Scene: every entity with a MeshInstance, lit by every entity with a Light.
//
// The renderer reads the scene; it never changes it. Each Render call gathers what to draw
// from the scene's components (MeshInstance and WorldTransform, Light and WorldTransform),
// so whatever moved, appeared or disappeared since the last frame is simply drawn as it is
// now. There is no retained copy of the scene to keep in step.
//
// It also owns the GPU side of the meshes the scene refers to. AddModel uploads a model's
// geometry, textures and materials, and returns handles that MeshInstance components hold.
// The renderer owns them, rather than a separate resource store, because a material's
// descriptor set is made for the renderer's pipelines.
//
// Each frame it renders:
//
//  1. cascaded shadow maps for the brightest directional light, fitted to the camera's view
//     of the scene's bounds (see ShadowCascades.h);
//  2. shadow maps for the brightest spot lights (one perspective map each) and point lights
//     (a cube of six maps each);
//  3. opaque and alpha-tested surfaces, sorted to minimise state changes;
//  4. the environment, as a skybox behind them;
//  5. blended surfaces, back to front.
//
// Surfaces are shaded with glTF's metallic-roughness BRDF (Pbr.slang), lit by the lights and
// by image-based lighting from the environment. See docs/SceneRenderer.md and
// docs/Lighting.md.
// The render targets a SceneRenderer draws into, which its pipelines are made for.
struct SceneRendererSettings {
   Format colorFormat = Format::Unknown;
   // Required: the renderer depth tests.
   Format depthFormat = Format::D32Float;
   // How many frames the CPU records ahead of the GPU (SwapChain::GetFramesInFlight). The
   // renderer keeps per-frame data once per frame in flight.
   uint32_t framesInFlight = 2;
};

class SceneRenderer {
public:
   SceneRenderer(GraphicsDevice& device, const SceneRendererSettings& settings);

   // Renders straight into the swap chain's back buffers: pipelines are made for its color
   // and depth formats, so it must have a depth buffer. SetEnvironment must be called before
   // the first Render.
   SceneRenderer(GraphicsDevice& device, const SwapChain& swapChain);
   ~SceneRenderer();

   // The renderer's GPU resources refer to each other and to the device, so it stays put.
   SceneRenderer(const SceneRenderer&) = delete;
   SceneRenderer& operator=(const SceneRenderer&) = delete;
   SceneRenderer(SceneRenderer&&) = delete;
   SceneRenderer& operator=(SceneRenderer&&) = delete;

   // Uploads a model's geometry, textures and materials, and returns one handle per mesh:
   // the handle at index i is for model.meshes[i]. Pass them to InstantiateModel. The
   // model's data is copied; it need not outlive the call.
   std::vector<MeshHandle> AddModel(const ModelData& model);

   // Sets the light surrounding the scene, which lights it (image-based lighting) and is
   // drawn behind it. Waits for the GPU to finish any frames in flight, since they may be
   // reading the previous environment.
   void SetEnvironment(Environment environment);

   // The axis-aligned box, in world space, around every mesh in the scene, or nothing if no
   // entity has a visible mesh. Uses WorldTransforms as they are: update them first.
   std::optional<BoundingBox> ComputeBounds(const Scene& scene) const;

   // Records the frame's rendering into frame.commandList, into its back buffer and depth
   // buffer. WorldTransforms must be up to date (Scene::UpdateWorldTransforms).
   void Render(const Scene& scene, const SceneView& view, Frame& frame);

   // As above, but into any color and depth target of the formats the renderer was made
   // for, such as an off-screen texture that an editor shows in a viewport. inFlightIndex
   // is the frame's Frame::inFlightIndex. The targets must already be in the
   // ColorAttachment and DepthAttachment states, and are left in them.
   void Render(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget, uint32_t inFlightIndex);

   // The format of the target RenderEntityIds draws into.
   static constexpr Format EntityIdFormat = Format::R32Uint;

   // Renders, for each pixel, which entity's mesh is visible there: the entity's handle plus
   // one (Entity::GetHandle), or 0 where there is no mesh. Scene::FindEntityByHandle turns a
   // handle back into an Entity. This is how an editor finds what was clicked: render the ids,
   // then read back the pixel under the mouse.
   //
   // Only pixels inside region are rendered, since picking needs one pixel and the rest of the
   // pass would be wasted. idTarget must have EntityIdFormat, and depthTarget the renderer's
   // depth format; both must be in the ColorAttachment and DepthAttachment states, and are
   // cleared. The view should be the one the visible image was rendered with, so that the
   // pixels line up.
   void RenderEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region, uint32_t inFlightIndex);

   // Like RenderEntityIds, over the whole target, but draws only the meshes of the given
   // entities (not their children: list those too if they should be included). Nothing else
   // hides them, so the result is the full silhouette of the entities, including any parts
   // behind other meshes. The editor outlines the selection with it.
   void RenderEntityMask(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& maskTarget, const RenderTarget& depthTarget, std::span<const Entity> entities, uint32_t inFlightIndex);

private:
   struct DrawItem;

   // The work shared by RenderEntityIds and RenderEntityMask. ids, if not empty, is sorted and
   // lists the entity ids (handles plus one) to draw; empty means draw everything.
   void DrawEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region, std::span<const uint32_t> ids, uint32_t inFlightIndex);

   // Collects one DrawItem per submesh of every MeshInstance into m_OpaqueItems and
   // m_BlendedItems, sorted for drawing, and returns the box around them all.
   std::optional<BoundingBox> GatherDraws(const Scene& scene, const rtm::vector4f& eye);

   // Draws the opaque and alpha-tested surfaces that pass isVisible into one shadow map.
   template<typename IsVisible>
   void DrawShadowCasters(CommandList& commandList, const RenderTarget& target, const DescriptorSet& passSet, bool isViewMirrored, const IsVisible& isVisible) const;

   GraphicsDevice& m_Device;

   std::optional<Environment> m_Environment;

   // Bound in place of textures a material does not have.
   Texture m_WhiteTexture;
   Sampler m_MaterialSampler;
   Sampler m_EnvironmentSampler;
   Sampler m_ShadowSampler;

   // The main pipelines (by blending and culling), the shadow pipelines (by alpha testing
   // and culling), and the skybox's.
   std::vector<Pipeline> m_Pipelines;
   std::vector<Pipeline> m_ShadowPipelines;
   // The entity id pipelines, by culling.
   std::vector<Pipeline> m_EntityIdPipelines;
   Pipeline m_SkyboxPipeline;

   // Uploaded models, and the materials and meshes they brought, which MeshHandles index.
   std::vector<RenderModel> m_Models;
   std::vector<GpuMaterial> m_Materials;
   std::vector<GpuMesh> m_Meshes;

   // One layer per cascade; one per spot light; one cube per point light.
   Texture m_CascadeShadowMap;
   Texture m_SpotShadowMaps;
   Texture m_PointShadowMaps;

   // Per frame in flight: the frame constants and the main pipelines' frame set, and the
   // constants and frame set of every shadow pass (cascades first, then local lights).
   std::vector<Buffer> m_FrameConstantBuffers;
   std::vector<DescriptorSet> m_FrameSets;
   std::vector<Buffer> m_ShadowPassBuffers;
   std::vector<DescriptorSet> m_ShadowPassSets;
   DescriptorSet m_SkyboxSet;
   // Per frame in flight: the entity id pass's constants (the camera's view-projection) and
   // its frame set.
   std::vector<Buffer> m_EntityIdPassBuffers;
   std::vector<DescriptorSet> m_EntityIdPassSets;

   // This frame's draws, kept between frames only to reuse their memory.
   std::vector<DrawItem> m_OpaqueItems;
   std::vector<DrawItem> m_BlendedItems;

   bool m_HasWarnedAboutLightCount = false;
   bool m_HasWarnedAboutSpotCone = false;
};

}
