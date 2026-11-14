#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/EnvironmentMaps.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <array>
#include <chrono>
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
struct Environment;
struct Frame;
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
   // Draw every posed skeleton over the scene: a line for each bone, and each joint's axes
   // (x red, y green, z blue) scaled by its length.
   bool isSkeletonViewEnabled = false;
   // Lines to draw over the scene (see DebugLine), which must outlive the Render call.
   std::span<const DebugLine> debugLines;
};

// Draws a Scene: every entity with a MeshInstance, lit by every entity with a Light and by
// the scene's Environment.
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
// Each frame it renders:
//
//  0. skinned meshes, posed by their skeletons (SkeletonPose), into the frame's skinned vertex buffer, in a
//     compute pass that every pass below then reads vertices from (see "Skinning" in
//     docs/Animation.md);
//  1. cascaded shadow maps for the brightest directional light, fitted to the camera's view
//     of the scene's bounds (see ShadowCascades.h);
//  2. shadow maps for the brightest spot lights (one perspective map each) and point lights
//     (a cube of six maps each);
//  3. opaque and alpha-tested surfaces, sorted to minimise state changes;
//  4. the environment, as a skybox behind them (unless the Environment hides it);
//  5. blended surfaces, back to front;
//  6. skeletons, if the view asks for them, and the view's debug lines.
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

   // Forgets the GPU copies of the given assets, so that they are loaded again when next
   // drawn: for after they have been recompiled. Materials using a forgotten texture are
   // forgotten too. Waits for the GPU to finish any frames in flight, which may be using
   // them. Call AssetManager::Invalidate as well, so that the new versions are read.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Forgets every asset's GPU copy, freeing the memory, for when the scene is replaced by
   // one that may use different assets. Waits for the GPU, as InvalidateAssets does.
   void ReleaseAssets();

   // The axis-aligned box, in world space, around every mesh in the scene, or nothing if no
   // entity has a visible mesh. Only meshes already on the GPU are included (see
   // LoadAssets). Uses WorldTransforms as they are: update them first.
   std::optional<BoundingBox> ComputeBounds(const Scene& scene) const;

   // Records the frame's rendering into frame.commandList, into its back buffer and depth
   // buffer. WorldTransforms must be up to date (Scene::UpdateWorldTransforms), and so must
   // skeletons' poses (AnimationSystem::Update). Call it at most once per frame: the frame's
   // skinned vertices are made here, into buffers that the frame's draws read later.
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
   // pixels line up. Skinned meshes are drawn as this frame's Render posed them, so call it
   // after Render, for the same inFlightIndex; without a Render in the frame they are drawn
   // as an earlier frame left them, or not at all.
   void RenderEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region, uint32_t inFlightIndex);

   // Like RenderEntityIds, over the whole target, but draws only the meshes of the given
   // entities (not their children: list those too if they should be included). Nothing else
   // hides them, so the result is the full silhouette of the entities, including any parts
   // behind other meshes. The editor outlines the selection with it.
   void RenderEntityMask(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& maskTarget, const RenderTarget& depthTarget, std::span<const Entity> entities, uint32_t inFlightIndex);

private:
   struct DrawItem;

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
   // resource. A failed asset is remembered, so it is not requested again every frame.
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

   // The maps to light the scene with for environment: its panorama's, once loaded and
   // prepared, or else the simple sky in its colors. Prepares whichever is needed and not
   // ready yet.
   const EnvironmentMaps& PrepareEnvironment(const Environment& environment);
   // Points the frame and skybox descriptor sets at maps, if they point elsewhere.
   void BindEnvironment(const EnvironmentMaps& maps);

   // Uploads assets that have finished loading, until timeBudget has passed (at least one
   // is always uploaded). Returns whether any asset is still waiting.
   bool UploadLoadedAssets(std::chrono::steady_clock::duration timeBudget);

   // The mesh with this id if it and all its materials are ready to draw, else null. A mesh
   // not seen before starts loading.
   const GpuMesh* FindDrawableMesh(AssetId id);
   // The material a submesh is drawn with: its own, or the default if it has none or it
   // failed to load. Only valid once FindDrawableMesh has accepted the submesh's mesh.
   const GpuMaterial& GetSubmeshMaterial(const GpuSubmesh& submesh) const;

   // The work shared by RenderEntityIds and RenderEntityMask. ids, if not empty, is sorted and
   // lists the entity ids (handles plus one) to draw; empty means draw everything.
   void DrawEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region, std::span<const uint32_t> ids, uint32_t inFlightIndex);

   // Skins every skinned mesh instance whose skeleton has a pose, into the frame's skinned
   // vertex buffer, and records where each went in m_SkinnedDraws.
   void SkinMeshes(const Scene& scene, CommandList& commandList, uint32_t inFlightIndex);

   // Collects one DrawItem per submesh of every MeshInstance into m_OpaqueItems and
   // m_BlendedItems, sorted for drawing, and returns the box around them all. Skinned meshes
   // are drawn as SkinMeshes left them for the frame.
   std::optional<BoundingBox> GatherDraws(const Scene& scene, const rtm::vector4f& eye, uint32_t inFlightIndex);

   // Draws every posed skeleton as lines, if the view asks for them (see
   // SceneView::isSkeletonViewEnabled), and the view's debug lines, inside the main pass.
   void DrawLines(const Scene& scene, const SceneView& view, const rtm::matrix4x4f& viewProjection, CommandList& commandList, uint32_t inFlightIndex);

   // Draws the opaque and alpha-tested surfaces that pass isVisible into one shadow map.
   template<typename IsVisible>
   void DrawShadowCasters(CommandList& commandList, const RenderTarget& target, const DescriptorSet& passSet, bool isViewMirrored, const IsVisible& isVisible) const;

   GraphicsDevice& m_Device;
   AssetManager& m_Assets;

   // Bound in place of textures a material does not have: white for every slot but the
   // normal map, which gets a flat normal (0.5, 0.5, 1). White would decode to the
   // tangent-space vector (1, 1, 1), whose x and y leave nothing for z to be rebuilt from.
   Texture m_WhiteTexture;
   Texture m_FlatNormalTexture;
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
   Pipeline m_SkinningPipeline;
   // For the skeleton view.
   Pipeline m_LinesPipeline;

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

   // The simple sky, for an Environment with no panorama (or one still loading), in the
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
   // Per frame in flight: the joint matrices of every skinned mesh instance, the skinned
   // vertices made from them, and where each instance's went. The buffers are made when
   // first needed, and replaced by bigger ones when the scene outgrows them. Whether the
   // skinned vertex buffer has been used, so the next frame knows what it must wait for.
   std::vector<std::optional<Buffer>> m_JointMatrixBuffers;
   std::vector<std::optional<Buffer>> m_SkinnedVertexBuffers;
   std::vector<bool> m_IsSkinnedVertexBufferUsed;
   std::vector<std::unordered_map<uint32_t, SkinnedDraw>> m_SkinnedDraws;
   // Per frame in flight: the skeleton view's lines.
   std::vector<std::optional<Buffer>> m_LineVertexBuffers;

   // This frame's draws, kept between frames only to reuse their memory.
   std::vector<DrawItem> m_OpaqueItems;
   std::vector<DrawItem> m_BlendedItems;

   bool m_HasWarnedAboutLightCount = false;
   bool m_HasWarnedAboutEnvironmentCount = false;
   bool m_HasWarnedAboutSpotCone = false;
   bool m_HasWarnedAboutSkinJoints = false;
};

}
