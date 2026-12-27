#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Atmosphere.h"
#include "Pikzel/Renderer/EnvironmentMaps.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/LightSelection.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/matrix3x3f.h>
#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class Scene;
class SwapChain;
struct SkyLight;
struct Frame;
struct Frustum;
struct MeshInstance;
struct LightClusters;
struct LightClusterView;
class RenderTarget;
struct ScissorRect;

// Draws a Scene: every entity with a MeshInstance, lit by every entity with a Light and by
// the scene's SkyLight.
//
// The renderer reads the scene; it never changes it. Each Render call gathers what to draw
// from the scene's components (MeshInstance and WorldTransform, Light and WorldTransform),
// so whatever moved, appeared or disappeared since the last frame is simply drawn as it is
// now. There is no retained copy of the scene to keep in step.
//
// It also owns the GPU side of the assets the scene uses: meshes, their materials, the
// materials' textures, and environments (see PrepareEnvironment). A MeshInstance names its
// mesh by asset id; the first time the renderer meets an id it asks the AssetManager to load
// the mesh, which happens in the background, and goes on without it. Each Render then uploads whatever has finished
// loading (meshes, then the materials they name, then the textures those name), up to a
// small time budget so that a scene streaming in does not stall the frame rate, and draws a
// mesh once it and all its materials are on the GPU. LoadAssets does the same at once, for
// when a scene should appear complete. The renderer owns these resources, rather than a
// separate resource store, because a material's descriptor set is made for its pipelines.
//
// A frame has two parts. BeginFrame does the work every view of the frame shares, once:
//
//  0. uploads assets that have finished loading, prepares the scene's environment (and, for an
//     atmosphere, records the passes that make its sky for the frame; see Atmosphere), and skins
//     skinned meshes, posed by their skeletons (SkeletonPose), into the frame's skinned vertex
//     buffer, in a compute pass that every pass below then reads vertices from (see "Skinning"
//     in docs/Animation.md).
//
// Then each Render call draws one view of the scene (a game's camera, an editor's viewport, a
// camera preview), as many as are wanted:
//
//  1. cascaded shadow maps for the brightest directional light, fitted to the camera's view
//     of the scene's bounds (see ShadowCascades.h);
//  2. shadow maps for the spot lights (one perspective map each) and point lights (a cube of six
//     maps each) with the most effect on the view (see LightSelection.h);
//  3. opaque and alpha-tested surfaces in the camera's view, nearest first, into the view's
//     HDR target (see below);
//  4. the environment, as a skybox behind them (unless the SkyLight hides it);
//  5. the scene colour copy: the HDR target as it now is, copied with a chain of blurrier mip
//     levels for transmissive surfaces to read (see below), if the view has any;
//  6. transparent surfaces, back to front: blended ones, and transmissive ones, which refract
//     the copy;
//  7. the HDR target's histogram of luminance, if the view exposes automatically (see
//     AutoExposure.h), which chooses the exposure of the view's later frames;
//  8. bloom: the HDR target downsampled into a chain of ever smaller, blurrier images, and
//     back up again, summing them (see Bloom.slang), unless the view turns it off;
//  9. tone mapping, from the HDR target, with the bloom mixed in, into the caller's target;
// 10. skeletons, if the view asks for them, and the view's debug lines.
//
// HDR target
// ----------
// Steps 3 to 6 draw into a 16-bit float texture of the renderer's own, not into the caller's
// target. Light is unbounded: a lit white wall, a highlight and an emissive panel can differ
// by orders of magnitude, and an 8-bit sRGB target can only hold 0 to 1. So the scene is drawn
// in exposed values (radiance times the camera's exposure, which keeps them near 1, within
// half precision's range of about 65,000), and step 9 compresses them into the display's range
// once, at the end (ToneMap.slang). Blending then happens on light rather than on tone-mapped
// values, and the image the tone mapper reads is where bloom and other post-processing go.
// The debug lines are drawn after tone mapping, so their colors are shown as given.
//
// Each view has its own HDR texture, in its ViewResources, made the size of its target (and
// made again when that changes), and its own bloom texture, half that size with a mip chain.
// That means one of each per view per frame in flight, which costs more memory than one shared
// pair (8 bytes per pixel for the HDR texture, and about a third of that for the bloom chain),
// but needs no synchronisation between views or frames, and lets an editor's viewports differ
// in size. The caller's depth
// target is still the one drawn with, so it holds the scene's depth afterwards, for an
// editor's grid, say.
//
// Render scale
// ------------
// A view can be drawn smaller than its target (SceneView::renderScale). Steps 3 to 8 then work at
// the smaller size, and tone mapping enlarges the result, so lines, and a UI drawn afterwards,
// stay sharp. The caller's depth target, being of another size, is not written.
//
// Scene colour
// ------------
// A transmissive surface (glass, water: OpenPBR's transmission) shows what is behind it, bent
// and blurred. That needs the image behind it while it is being drawn, which the HDR target
// cannot provide, since a texture cannot be read where it is being rendered into. So the main
// pass is split in two: after the opaque surfaces and the skybox, the HDR target is copied into
// the view's scene colour texture, and the transparent surfaces (blended or transmissive) are
// drawn in a second pass with the copy bound in their frame set. Mip 0 is a full-size copy, so that clear glass is sharp; each
// further level is downsampled from the one before with Bloom.slang's 13-tap filter, so a rough
// surface can read a blurrier level (see CopySceneColor). Only the second pass may read it:
// during the opaque pass it is bound, but holds nothing yet.
//
// A transmissive surface is drawn in the second pass whatever its alpha mode, so that it comes
// after the copy. Unless it is also alpha blended, it is drawn there as an opaque surface,
// writing depth: its shader's output already includes what is seen through it, and writing
// depth keeps the nearest face of a double-sided glass in front of its far side.
//
// A view with no transmissive surfaces in sight skips the copy, the chain and the split, since
// nothing would read them, and draws any blended surfaces in the first pass. The copy is of opaque surfaces only: a transmissive surface does not see
// other transparent surfaces behind it, nor anything off screen. See docs/SceneRenderer.md.
//
// Multisampling
// -------------
// A view can ask for several samples per pixel (SceneView::sampleCount, 4 by default). Its
// main pass then draws into multisampled colour and depth targets of its own, and each pass
// resolves them as it ends: the colour, averaged, into the HDR target, and after the last pass
// the depth, one sample per pixel, into the caller's depth target. Everything after the main
// pass (the scene colour copy, bloom, tone mapping, and the caller's own passes that read the
// depth) sees ordinary single-sampled images, and is unchanged. Alpha-tested surfaces are
// drawn with alpha to coverage instead of discarding their holes, which softens their cut-out
// edges as multisampling softens triangles' (see docs/SceneRenderer.md).
//
// The multisampled targets cost sampleCount times the HDR target's 8 bytes and the depth's 4
// per pixel: about 100 MB at 4 samples for a 1920 x 1080 view, and each frame in flight's view
// has its own, like its HDR target. Sharing one pair between frames in flight would halve
// that, at the cost of barriers ordering each frame's main pass after the last one's. Shadow
// maps and the entity id passes stay single-sampled.
//
// Several views per frame
// -----------------------
// The constants a view is drawn with (its camera, its shadow cascades, its lines) are written
// by the CPU into buffers the GPU reads later, when it runs the frame's commands. A second view
// writing into the same buffers would overwrite the first's before the GPU had read them, and
// both would be drawn as the second. So each view takes buffers of its own: every frame in
// flight keeps a pool of per-view resources (ViewResources), and each Render takes the next one
// from it, making more the first time a frame needs them. The pool only grows to the most views
// a frame has used, a handful at most.
//
// Each view renders its own shadow maps, into the same textures: the cascades are fitted to
// the view's camera, so they differ from view to view. The barriers around each view's shadow
// passes order its writes after the previous view's reads. The spot and point lights' maps
// are rendered again too, as each view chooses for itself which lights have them.
//
// Surfaces are shaded with the OpenPBR Surface model (Pbr.slang), lit by the lights and by
// image-based lighting from the environment. See docs/SceneRenderer.md and
// docs/Lighting.md.
// The render targets a SceneRenderer draws into, which its pipelines are made for.
struct SceneRendererSettings {
   // The tone-mapped result is written into this. An sRGB format, so that the GPU encodes the
   // linear result for display. The scene itself is drawn into an HDR target of the
   // renderer's own (see "HDR target" above).
   Format colorFormat = Format::Unknown;
   // Required: the renderer depth tests.
   Format depthFormat = Format::D32Float;
   // How many frames the CPU records ahead of the GPU (SwapChain::GetFramesInFlight). The
   // renderer keeps per-frame data once per frame in flight.
   uint32_t framesInFlight = 2;
};

class SceneRenderer {
public:
   // Meshes, materials and textures are loaded through assets, which must outlive the
   // renderer.
   SceneRenderer(GraphicsDevice& device, AssetManager& assets, const SceneRendererSettings& settings);

   // Renders straight into the swap chain's back buffers: pipelines are made for its color
   // and depth formats, so it must have a depth buffer.
   SceneRenderer(GraphicsDevice& device, AssetManager& assets, const SwapChain& swapChain);
   ~SceneRenderer();

   // The renderer's GPU resources refer to each other and to the device, so it stays put.
   SceneRenderer(const SceneRenderer&) = delete;
   SceneRenderer& operator=(const SceneRenderer&) = delete;
   SceneRenderer(SceneRenderer&&) = delete;
   SceneRenderer& operator=(SceneRenderer&&) = delete;

   // Loads and uploads every asset the scene's meshes and environment use, waiting until all
   // are on the GPU (or have failed to load), so that the next Render draws the scene
   // complete. For when a scene is opened; assets used later stream in by themselves.
   void LoadAssets(const Scene& scene);

   // The same, without waiting, for a program that draws something else meanwhile, such as the
   // player's loading screen: RequestAssets starts loading what the scene uses, and
   // ContinueLoadingAssets, called once a frame, uploads what has finished loading, for up to
   // timeBudget, and returns whether any of it is still loading. Once it returns false, the next
   // Render draws the scene complete, as after LoadAssets.
   void RequestAssets(const Scene& scene);
   bool ContinueLoadingAssets(std::chrono::steady_clock::duration timeBudget);

   // Starts loading materials that nothing in the scene is drawn with yet, but may be: a mesh given
   // a material that is not on the GPU is not drawn until it is. They count among what LoadAssets
   // and ContinueLoadingAssets load; otherwise, they stream in as Render is called.
   void RequestMaterials(std::span<const AssetId> materials);

   // Forgets the GPU copies of the given assets, so that they are loaded again when next
   // drawn: for after they have been recompiled. Materials using a forgotten texture are
   // forgotten too. Waits for the GPU to finish any frames in flight, which may be using
   // them. Call AssetManager::Invalidate as well, so that the new versions are read.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Updates the GPU copy of a material to material, if the renderer has one, so that an edit
   // shows on the next frame: for previewing a material while it is edited, before it is saved
   // and compiled. The copy is updated in place (see UpdateMaterial), so a preview every frame
   // of a drag costs no descriptor sets. Give the asset manager the same material (AssetManager::Add), so that a
   // later load of it gets the edited version too. Waits for the GPU, as InvalidateAssets does.
   // If the material names a texture that is not on the GPU yet, the material is forgotten
   // instead, and loaded afresh through the asset manager once the texture is.
   void ReplaceMaterial(AssetId id, const MaterialAsset& material);

   // Forgets every asset's GPU copy, freeing the memory, for when the scene is replaced by
   // one that may use different assets. Waits for the GPU, as InvalidateAssets does.
   void ReleaseAssets();

   // The axis-aligned box, in world space, around every mesh in the scene, or nothing if no
   // entity has a visible mesh. Only meshes already on the GPU are included (see
   // LoadAssets). Uses WorldTransforms as they are: update them first.
   std::optional<BoundingBox> ComputeBounds(const Scene& scene) const;
   // The same, around the entity's own mesh alone, without its descendants'.
   std::optional<BoundingBox> ComputeBounds(const Scene& scene, Entity entity) const;

   // Changes the width and height of each cascade of the directional light's shadow map, 2048 texels
   // to begin with. All views share the map, so this is the renderer's setting, not a view's. A
   // change makes the map again, waiting for the GPU to finish any frames in flight, so it is for
   // when the player changes a setting. Call it between frames: before the frame's commands
   // begin to be recorded. The same size again does nothing.
   void SetShadowMapSize(uint32_t size);

   // Changes the most lookups anisotropic filtering takes for each read of a material's texture, from
   // 1 (none) to 16, which it is to begin with. More keeps surfaces seen at a slant sharp. All views
   // share the materials. Like SetShadowMapSize, a change waits for the GPU, so call it between
   // frames, when the player changes a setting. The same value again does nothing.
   void SetTextureAnisotropy(uint32_t anisotropy);

   // Starts a frame: records the work every view of it shares (see above) into commandList.
   // Call it once per frame, before any Render, RenderEntityIds or RenderEntityMask of the
   // frame, with the frame's Frame::inFlightIndex. WorldTransforms must be up to date
   // (Scene::UpdateWorldTransforms), and so must skeletons' poses (AnimationSystem::Update).
   // Every view of the frame must be of this scene.
   void BeginFrame(const Scene& scene, CommandList& commandList, uint32_t inFlightIndex);

   // Records one view of the scene into frame.commandList, into its back buffer and depth
   // buffer. After BeginFrame.
   void Render(const Scene& scene, const SceneView& view, Frame& frame);

   // As above, but into any color and depth target of the formats the renderer was made
   // for, such as an off-screen texture that an editor shows in a viewport. The targets must
   // already be in the ColorAttachment and DepthAttachment states, and are left in them.
   void Render(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget);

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
   // pixels line up. After BeginFrame, which posed the skinned meshes it draws.
   void RenderEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region);

   // Like RenderEntityIds, over the whole target, but draws only the meshes of the given
   // entities (not their children: list those too if they should be included). Nothing else
   // hides them, so the result is the full silhouette of the entities, including any parts
   // behind other meshes. The editor outlines the selection with it.
   void RenderEntityMask(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& maskTarget, const RenderTarget& depthTarget, std::span<const Entity> entities);

private:
   struct DrawItem;
   // An opaque draw the camera can see, and how far its centre is from the camera.
   struct VisibleItem {
      const DrawItem* item = nullptr;
      float distance = 0.0f;
   };

   // What one Render call writes for the GPU to read when it runs the frame: the frame
   // constants and the main pipelines' frame set, the constants and frame set of every shadow
   // pass (cascades first, then local lights), the lines' vertices (made when first needed,
   // and replaced by a bigger buffer when outgrown), and the HDR target, bloom chain and scene
   // colour chain with the descriptor sets that read and write them (the textures are made the
   // size of the view's target, and made again when that changes; see "HDR target" and "Scene
   // colour" above).
   //
   // The bloom and scene colour passes' sets are made once, one for each pass the longest chain can have, and
   // pointed at the new textures when those are made again. New sets on every resize would have
   // to wait for the frames in flight to finish before the old ones could be reused (see
   // DescriptorSet), while rewriting these only needs the wait the textures need anyway.
   struct ViewResources {
      Buffer frameConstants;
      DescriptorSet frameSet;
      // The view's lights, its light clusters and their lists (see LightClusters.h). Like
      // lineVertices, made when first needed and replaced by bigger ones when outgrown.
      std::optional<Buffer> lights;
      std::optional<Buffer> lightClusters;
      std::optional<Buffer> lightIndices;
      std::vector<Buffer> shadowPassBuffers;
      std::vector<DescriptorSet> shadowPassSets;
      // The depth prepass's constants (the camera's view-projection) and frame set.
      Buffer depthPrepassConstants;
      DescriptorSet depthPrepassSet;
      std::optional<Buffer> lineVertices;
      std::optional<Texture> hdrTarget;
      // Depth for the main pass, when it is drawn at another size from the caller's depth target
      // (see "Render scale" above) with one sample per pixel.
      std::optional<Texture> scaledDepth;
      // The depth prepass's single-sampled depth (see "Depth prepass" in
      // docs/SceneRenderer.md).
      std::optional<Texture> prepassDepth;
      // With more than one sample (see "Multisampling" above), the main pass draws into these
      // instead, and resolves them into hdrTarget and the caller's depth target.
      std::optional<Texture> multisampledColor;
      std::optional<Texture> multisampledDepth;
      std::optional<Texture> bloomTexture;
      // Set i writes bloom mip i: from the HDR target for i = 0, else from mip i - 1.
      std::vector<DescriptorSet> bloomDownsampleSets;
      // Set i adds mip i + 1 into mip i.
      std::vector<DescriptorSet> bloomUpsampleSets;
      // The copy of the opaque scene that transmissive surfaces read, with its mip chain (see "Scene
      // colour" above). Set i writes mip i + 1 from mip i; mip 0 is copied, and needs none.
      std::optional<Texture> sceneColor;
      std::vector<DescriptorSet> sceneColorDownsampleSets;
      DescriptorSet toneMapSet;
      // Ambient occlusion (see RenderAmbientOcclusion): the linear view depth with its mip
      // chain, the horizon search's noisy result, and the denoised result. Depth set i writes
      // view depth mip i: from the prepass's depth for i = 0, else from mip i - 1.
      std::optional<Texture> viewDepth;
      std::optional<Texture> rawAmbientOcclusion;
      std::optional<Texture> ambientOcclusion;
      // At half resolution (see SceneView::isAmbientOcclusionHalfResolution), the noisy result is
      // half the size, the denoiser writes this, also half the size, and the upsampler enlarges it
      // into ambientOcclusion. Otherwise there is none.
      std::optional<Texture> halfAmbientOcclusion;
      std::vector<DescriptorSet> gtaoDepthSets;
      DescriptorSet gtaoHorizonSearchSet;
      DescriptorSet gtaoDenoiseSet;
      DescriptorSet gtaoUpsampleSet;
      // Automatic exposure's histogram of the HDR target (see MeasureExposure), and the set its
      // passes share.
      Texture exposureHistogram;
      DescriptorSet exposureHistogramSet;
   };

   // The pipelines that draw into a view's HDR target with one sample count: the surfaces'
   // (by SurfaceKind, then culling; see SceneRenderer.cpp) and the skybox's, for an environment
   // cube and for the atmosphere. The two skyboxes share a layout.
   struct ScenePipelines {
      std::vector<Pipeline> surfaces;
      // The same for plain surfaces (see GpuMaterial::isPlain), which are never cut-outs, so there
      // are none for SurfaceKind::AlphaToCoverage.
      std::vector<Pipeline> plainSurfaces;
      Pipeline skybox;
      Pipeline atmosphereSkybox;
   };

   static ScenePipelines CreateScenePipelines(GraphicsDevice& device, Format depthFormat, uint32_t sampleCount);
   const ScenePipelines& GetScenePipelines(uint32_t sampleCount);

   // The sample count a view asking for requested is drawn with (see SceneView::sampleCount).
   uint32_t ChooseSampleCount(uint32_t requested) const;

   // What one entity id pass writes: its constants (the camera's view-projection) and its
   // frame set.
   struct EntityIdResources {
      Buffer constants;
      DescriptorSet set;
   };

   // The next of this frame's view or entity id resources, made if the frame has used up those
   // made so far.
   ViewResources& AcquireViewResources();
   EntityIdResources& AcquireEntityIdResources();

   // A skinned mesh instance, as this frame's skinning pass left it.
   struct SkinnedDraw {
      // Where its vertices start in the frame's skinned vertex buffer.
      uint32_t firstVertex = 0;
      // Its vertices are in its skeleton's model space, the space of the entity the
      // skeleton hangs from (its SkeletonPose's); this places that in the world.
      rtm::matrix3x4f world = rtm::matrix_identity();
      // The box around its vertices, in the same space.
      BoundingBox bounds;
   };

   // The GPU side of one asset: while it loads, the handle to it; once uploaded, the
   // resource. An asset that fails to load or upload is remembered, so it is not requested again
   // every frame.
   template<typename Asset, typename Resource>
   struct GpuAssetSlot {
      AssetHandle<Asset> asset;
      std::optional<Resource> resource;
      bool isFailed = false;
   };

   using TextureSlot = GpuAssetSlot<TextureAsset, Texture>;
   using MaterialSlot = GpuAssetSlot<MaterialAsset, GpuMaterial>;
   using MeshSlot = GpuAssetSlot<MeshAsset, GpuMesh>;
   using EnvironmentSlot = GpuAssetSlot<EnvironmentAsset, EnvironmentMaps>;

   // Find an asset's slot, creating it and starting the asset's load if it has none.
   TextureSlot& RequestTexture(AssetId id);
   MaterialSlot& RequestMaterial(AssetId id);
   MeshSlot& RequestMesh(AssetId id);
   EnvironmentSlot& RequestEnvironment(AssetId id);

   // The maps to light the scene with from the sky light: the atmosphere's, its panorama's, once
   // loaded and prepared, or else the simple sky in its colors. Prepares whichever is needed
   // and not ready yet, except that the atmosphere's are filled by BeginFrame.
   const EnvironmentMaps& PrepareEnvironment(const SkyLight& skyLight);

   // Points the frame and skybox descriptor sets at maps, if they point elsewhere.
   void BindEnvironment(const EnvironmentMaps& maps);

   // Uploads assets that have finished loading, until timeBudget has passed (at least one
   // is always uploaded). Returns whether any asset is still waiting. An asset that cannot be
   // uploaded is logged and marked as failed. Throws DeviceLostError if the device is lost.
   bool UploadLoadedAssets(std::chrono::steady_clock::duration timeBudget);

   // The textures to bind for a material, if every texture it names is on the GPU (or failed to
   // load, and is replaced by a placeholder). Otherwise requests those that are not, and returns
   // nothing.
   std::optional<MaterialTextures> FindMaterialTextures(const MaterialAsset& material);

   // The instance's mesh if it and all the materials it is drawn with (its own, or the
   // instance's overrides) are ready to draw, else null. A mesh or material not seen before
   // starts loading.
   const GpuMesh* FindDrawableMesh(const MeshInstance& instance);

   // The material the instance draws a submesh, its index-th, with: the instance's override,
   // the mesh's own, or the default if it has neither or the one it has failed to load. Only
   // valid once FindDrawableMesh has accepted the instance.
   const GpuMaterial& GetSubmeshMaterial(const MeshInstance& instance, std::size_t index, const GpuSubmesh& submesh) const;

   // The work shared by RenderEntityIds and RenderEntityMask. ids, if not empty, is sorted and
   // lists the entity ids (handles plus one) to draw; empty means draw everything.
   void DrawEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region, std::span<const uint32_t> ids);

   // Skins every skinned mesh instance whose skeleton has a pose, into the frame's skinned
   // vertex buffer, and records where each went in m_SkinnedDraws.
   void SkinMeshes(const Scene& scene, CommandList& commandList);

   // Collects one DrawItem per submesh of every MeshInstance into m_OpaqueItems and
   // m_TransparentItems, sorted for drawing, and returns the box around them all. Skinned meshes
   // are drawn as SkinMeshes left them for the frame.
   std::optional<BoundingBox> GatherDraws(const Scene& scene, const rtm::vector4f& eye);

   // Fills m_VisibleOpaqueItems with the opaque draws inside the camera's frustum, nearest first,
   // so that the depth test rejects most hidden pixels before they are shaded: shading costs far
   // more than the extra mesh and material binds. Pipelines are still grouped, with alpha-tested
   // surfaces last, since a shader that can discard limits early depth testing.
   void SortVisibleOpaqueItems(const Frustum& frustum, const rtm::vector4f& eye);

   // Draws every posed skeleton as lines, if the view asks for them (see
   // SceneView::isSkeletonViewEnabled), and the view's debug lines, inside the tone mapping
   // pass.
   void DrawLines(const Scene& scene, const SceneView& view, const rtm::matrix4x4f& viewProjection, CommandList& commandList, std::optional<Buffer>& vertexBuffer);

   // Lists the lights that reach each cluster of the view, all but the first unboundedCount (see
   // BuildLightClusters), writes the lights and the lists for the GPU to read, and returns the lists.
   LightClusters WriteLights(ViewResources& resources, std::span<const LightSelection::Entry> lights, std::size_t unboundedCount, const LightClusterView& view);

   // Makes the view's HDR target, bloom chain and scene colour chain for a target of this size,
   // if it has none of that size yet, and points its descriptor sets at them. With more than
   // one sample, makes its multisampled targets too, else releases them. Makes them all again if
   // isAmbientOcclusionHalfResolution has changed, which is rare: it comes with a quality preset.
   void PrepareViewTargets(ViewResources& resources, uint32_t width, uint32_t height, uint32_t sampleCount, bool isScaled, bool isAmbientOcclusionHalfResolution);

   // Records the ambient occlusion passes (see Gtao.slang), from the depth prepass's depth (in
   // the ShaderResource state) into the view's ambient occlusion texture, which they leave in
   // the ShaderResource state.
   void RenderAmbientOcclusion(CommandList& commandList, const ViewResources& resources, const SceneView& view);

   // Records the bloom passes, from the HDR target (in the ShaderResource state) into the
   // view's bloom texture, which they leave in the ShaderResource state for tone mapping.
   void RenderBloom(CommandList& commandList, const ViewResources& resources);

   // Records the passes that measure the HDR target (in the ShaderResource state) for automatic
   // exposure: its histogram of luminance (see ExposureHistogram.slang), copied into
   // autoExposure's buffer for this frame in flight.
   void MeasureExposure(CommandList& commandList, const ViewResources& resources, const AutoExposure& autoExposure);

   // Records the copy of the HDR target (in the ColorAttachment state, and left in it) into the
   // view's scene colour texture, and the passes that build its mip chain, leaving every level
   // in the ShaderResource state for the transparent surfaces to read.
   void CopySceneColor(CommandList& commandList, const ViewResources& resources);

   // Draws the opaque and alpha-tested surfaces that pass isVisible into a depth target, with
   // pipelines (by alpha testing, then culling): one shadow map, or the depth prepass. chooseLod
   // gives the range of indices to draw for each.
   template<typename IsVisible, typename ChooseLod>
   void DrawDepthOnly(CommandList& commandList, std::span<const Pipeline> pipelines, const RenderTarget& target, const DescriptorSet& passSet, bool isViewMirrored, const IsVisible& isVisible, const ChooseLod& chooseLod) const;

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;

   // Bound in place of textures a material does not have: white for every slot but the
   // normal map, which gets a flat normal (0.5, 0.5, 1). White would decode to the
   // tangent-space vector (1, 1, 1), whose x and y leave nothing for z to be rebuilt from.
   Texture m_WhiteTexture;
   Texture m_FlatNormalTexture;
   // Before the sampler, which is made with it.
   uint32_t m_TextureAnisotropy = 16;
   Sampler m_MaterialSampler;
   Sampler m_EnvironmentSampler;
   Sampler m_ShadowSampler;
   // Bilinear and clamped, for the bloom chain: blurring at the edge of the image repeats its
   // edge rather than wrapping light in from the opposite side.
   Sampler m_BloomSampler;
   // Trilinear and clamped, for transmissive surfaces reading the scene colour chain: between levels
   // as well as texels, since the level comes from a roughness, and clamped so that a
   // refracted ray leaving the screen repeats its edge.
   Sampler m_SceneColorSampler;
   // Nearest and clamped, for ambient occlusion reading depth: filtering depths across an edge
   // would make depths no surface has.
   Sampler m_PointSampler;

   Format m_DepthFormat;
   // How the main pass's multisampled depth is resolved into the caller's depth target, and
   // the most samples a view can have: 1 if depth cannot be resolved.
   std::optional<DepthResolveOp> m_DepthResolveOp;
   uint32_t m_MaxSampleCount = 1;

   // The pipelines that draw into the HDR target, for each sample count: the single-sampled
   // ones, made up front, which descriptor sets for the main pass and the skybox are made
   // for (sets work with every pipeline of the same layout, whatever its sample count), and
   // those for 2, 4 and 8 samples, made when first used. Then the shadow and depth prepass
   // pipelines (by alpha testing and culling).
   ScenePipelines m_SingleSamplePipelines;
   std::array<std::optional<ScenePipelines>, 3> m_MultisamplePipelines;
   std::vector<Pipeline> m_ShadowPipelines;
   std::vector<Pipeline> m_DepthPrepassPipelines;
   // The entity id pipelines, by culling.
   std::vector<Pipeline> m_EntityIdPipelines;
   Pipeline m_SkinningPipeline;
   // For the skeleton view.
   Pipeline m_LinesPipeline;
   // The bloom passes (see Bloom.slang), which share one layout.
   Pipeline m_BloomDownsampleFirstPipeline;
   Pipeline m_BloomDownsamplePipeline;
   Pipeline m_BloomUpsamplePipeline;
   // The ambient occlusion passes (see GtaoDepth.slang and Gtao.slang). The two depth passes
   // share one layout.
   Pipeline m_GtaoLinearizeDepthPipeline;
   Pipeline m_GtaoDownsampleDepthPipeline;
   Pipeline m_GtaoHorizonSearchPipeline;
   Pipeline m_GtaoDenoisePipeline;
   Pipeline m_GtaoUpsamplePipeline;
   // From each view's HDR target to the caller's.
   Pipeline m_ToneMapPipeline;
   // Automatic exposure's histogram passes (see ExposureHistogram.slang), which share a layout.
   Pipeline m_ExposureHistogramClearPipeline;
   Pipeline m_ExposureHistogramPipeline;

   // The GPU side of assets, by id, and the ids still loading. The maps are node-based, so
   // a resource stays at the same address until it is erased, which only InvalidateAssets
   // and ReleaseAssets do, after waiting for the GPU.
   std::unordered_map<AssetId, TextureSlot> m_Textures;
   std::unordered_map<AssetId, MaterialSlot> m_Materials;
   std::unordered_map<AssetId, MeshSlot> m_Meshes;
   std::unordered_map<AssetId, EnvironmentSlot> m_Environments;
   std::vector<AssetId> m_LoadingTextures;
   std::vector<AssetId> m_LoadingMaterials;
   std::vector<AssetId> m_LoadingMeshes;
   // glTF's default material, for submeshes with none.
   std::optional<GpuMaterial> m_DefaultMaterial;
   // The skeletons the skeleton view has drawn, for their joints' parents and lengths.
   std::unordered_map<AssetId, AssetHandle<SkeletonAsset>> m_Skeletons;

   // The simple sky, for a SkyLight with no panorama (or one still loading), in the
   // colors it was made with. It is made again when they change.
   std::optional<EnvironmentMaps> m_Sky;
   std::array<float, 3> m_SkyColor = {};
   std::array<float, 3> m_GroundColor = {};
   // The maps the descriptor sets point at. Null when they point at nothing valid, after
   // the maps they pointed at were released, so the next Render binds some.
   const EnvironmentMaps* m_BoundEnvironment = nullptr;

   // One layer per cascade; one per spot light; one cube per point light.
   Texture m_CascadeShadowMap;
   Texture m_SpotShadowMaps;
   Texture m_PointShadowMaps;

   // The atmosphere's lookup tables, and the environment maps made from them, made again
   // whenever the sun moves while the sky light is an atmosphere. The maps are made the first
   // time a scene has an atmosphere, and kept.
   Atmosphere m_Atmosphere;
   std::optional<EnvironmentMaps> m_AtmosphereEnvironment;
   // For both skyboxes: the environment cube, and the atmosphere's tables.
   DescriptorSet m_SkyboxSet;
   // Per frame in flight: the pools of per-view and per-entity-id-pass resources (see "Several
   // views per frame" above). A frame's resources are reused once the swap chain has waited for
   // the GPU to finish the frame that last used its in-flight slot.
   std::vector<std::vector<ViewResources>> m_ViewResources;
   std::vector<std::vector<EntityIdResources>> m_EntityIdResources;
   // The frame BeginFrame started: its in-flight slot, and how many of its view and entity id
   // resources have been taken.
   uint32_t m_InFlightIndex = 0;
   std::size_t m_ViewCount = 0;
   std::size_t m_EntityIdPassCount = 0;
   bool m_HasBegunFrame = false;
   // The scene's environment as BeginFrame found it, for each view to draw with. The maps are
   // m_BoundEnvironment.
   rtm::matrix3x3f m_WorldToEnvironment = rtm::matrix_identity();
   float m_EnvironmentIntensity = 1.0f;
   bool m_IsBackgroundVisible = true;
   // Whether the sky is the atmosphere, and if so its sun: the unit direction towards it, its
   // illuminance above the atmosphere, the directional light it is (null for the default sun; see
   // FindSun in SceneRenderer.cpp), and the fraction of its light that reaches the viewer.
   bool m_IsAtmosphere = false;
   std::array<float, 3> m_SunDirection = {};
   std::array<float, 3> m_SunIlluminance = {};
   Entity m_SunEntity;
   std::array<float, 3> m_SunTransmittance = {1.0f, 1.0f, 1.0f};
   // Per frame in flight: the joint matrices of every skinned mesh instance, the skinned
   // vertices made from them, and where each instance's went. The buffers are made when
   // first needed, and replaced by bigger ones when the scene outgrows them. Whether the
   // skinned vertex buffer has been used, so the next frame knows what it must wait for.
   std::vector<std::optional<Buffer>> m_JointMatrixBuffers;
   std::vector<std::optional<Buffer>> m_SkinnedVertexBuffers;
   std::vector<bool> m_IsSkinnedVertexBufferUsed;
   std::vector<std::unordered_map<uint32_t, SkinnedDraw>> m_SkinnedDraws;

   // The current view's draws, kept between views only to reuse their memory.
   std::vector<DrawItem> m_OpaqueItems;
   // The main pass's share of m_OpaqueItems, which it points into (see SortVisibleOpaqueItems).
   std::vector<VisibleItem> m_VisibleOpaqueItems;
   // Blended and transmissive surfaces: drawn after the opaque ones, back to front.
   std::vector<DrawItem> m_TransparentItems;

   // The scene's lights, gathered afresh for each view to choose from. Kept to reuse its memory.
   std::vector<SceneLight> m_SceneLights;
   // What each view was last lit with, and when. Views have no names, so one is taken to be the same
   // as the last frame's in the same place in the order of Render calls. If it is not, the only harm is
   // that some shadows fade in or out that need not.
   struct ViewLightHistory {
      LightHistory history;
      std::chrono::steady_clock::time_point time;
   };
   std::vector<ViewLightHistory> m_LightHistories;

   bool m_HasWarnedAboutLightClusters = false;
   bool m_HasWarnedAboutSkyLightCount = false;
   bool m_HasWarnedAboutSpotCone = false;
   bool m_HasWarnedAboutSkinJoints = false;
};

}
