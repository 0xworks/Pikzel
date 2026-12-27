#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/Frustum.h"
#include "Pikzel/Renderer/GpuLight.h"
#include "Pikzel/Renderer/GpuProfiler.h"
#include "Pikzel/Renderer/LevelOfDetail.h"
#include "Pikzel/Renderer/LightClusters.h"
#include "Pikzel/Renderer/LightSelection.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Renderer/ShaderTypes.h"
#include "Pikzel/Renderer/ShadowCascades.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/matrix3x3f.h>
#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <format>
#include <limits>
#include <span>
#include <tuple>
#include <utility>

namespace Pikzel {

namespace {

constexpr float s_Pi = std::numbers::pi_v<float>;

// Mirrors DrawConstants in Model.slang: the push constants.
struct DrawConstants {
   Float4x4 model;
   Float3x4 normalMatrix;
   uint32_t isMirrored;
   uint32_t entityId;
   uint32_t isTransparent;
};

static_assert(offsetof(DrawConstants, model) == 0);
static_assert(offsetof(DrawConstants, normalMatrix) == 64);
static_assert(offsetof(DrawConstants, isMirrored) == 112);
static_assert(offsetof(DrawConstants, entityId) == 116);
static_assert(offsetof(DrawConstants, isTransparent) == 120);
static_assert(sizeof(DrawConstants) == 124);

// The number of shadow cascades. Must match CASCADE_COUNT in Model.slang, which keeps
// per-cascade values in float4s, so it is at most 4.
constexpr uint32_t s_CascadeCount = 4;

// Each cascade's shadow map width and height in texels, until SetShadowMapSize changes it. Four 2048 x 2048 cascades cost 64 MB
// of 32-bit depth, the same as one 4096 x 4096 map, but put far more of it near the camera.
constexpr uint32_t s_DefaultShadowMapSize = 2048;

// Further than any point in a scene, but small enough to do arithmetic with.
constexpr float s_UnreachableDistance = 1e30f;

// How the cascades' ranges are chosen, from uniform (0) to logarithmic (1). See
// ComputeCascadeSplits in ShadowCascades.h.
constexpr float s_CascadeLogarithmicWeight = 0.75f;

// The fraction of SceneView::maxShadowDistance, at its far end, over which shadows fade out.
constexpr float s_ShadowFadeFraction = 0.2f;

// How many of a cascade's texels a level of detail drawn into it may be out by. The surface being
// shaded is usually drawn in more detail than the one in the map, so where the latter stands proud,
// the surface shadows itself. The bias against that (see "Shadow acne" in Model.slang) allows for
// about a texel, and is needed for other things too. At half a texel, sunlight also came through
// buildings, where walls and window frames had moved apart.
constexpr float s_ShadowLodTexelError = 0.25f;

// How many spot and point lights can cast shadows (see LightSelection.h for which). Must match
// MAX_SPOT_SHADOWS in Model.slang, which keeps per-light values in float4s, so at most 4.
constexpr uint32_t s_MaxSpotShadows = 4;
constexpr uint32_t s_MaxPointShadows = 4;

// Every shadow pass a frame can render: one per cascade, one per spot light, and six (a
// cube) per point light.
constexpr uint32_t s_MaxShadowPasses = s_CascadeCount + s_MaxSpotShadows + 6 * s_MaxPointShadows;

// The width and height in texels of a spot light's shadow map, and of each face of a point
// light's cube. A cube face covers 90 degrees, a spot light's map its whole cone, so at
// these sizes their texels cover similar angles for a cone of about 90 degrees. Four of
// each cost 16 MB and 24 MB of 32-bit depth.
constexpr uint32_t s_SpotShadowMapSize = 1024;
constexpr uint32_t s_PointShadowMapSize = 512;

// The widest cone a spot light's shadow map covers, from the axis. A perspective projection
// spreads its texels ever more thinly towards 90 degrees, and cannot reach it. Beyond this
// angle a wider spot light casts no shadow.
constexpr float s_MaxSpotShadowAngle = 80.0f * s_Pi / 180.0f;

// How long each frame may spend uploading assets that have finished loading. A quarter of a
// 60 Hz frame: a scene streaming in costs some frame rate, but never freezes the program.
constexpr std::chrono::milliseconds s_UploadTimeBudget{4};

// Mirrors FrameConstants in Model.slang.
struct FrameConstants {
   Float4x4 viewProjection;
   std::array<Float4x4, s_CascadeCount> cascadeViewProjections;
   std::array<float, s_CascadeCount> cascadeEnds = {};
   std::array<float, s_CascadeCount> cascadeNormalOffsets = {};
   std::array<Float4x4, s_MaxSpotShadows> spotShadowViewProjections;
   std::array<float, s_MaxSpotShadows> spotShadowTexelScales = {};
   std::array<float, 3> cameraPosition = {};
   float exposure = 1.0f;
   std::array<float, 3> cameraForward = {};
   uint32_t unboundedLightCount = 0;
   uint32_t specularMipCount = 0;
   uint32_t shadowLightIndex = s_NoShadow;
   uint32_t isCascadeViewEnabled = 0;
   float pointShadowNear = 1.0f;
   Float3x4 worldToEnvironment;
   float environmentIntensity = 1.0f;
   uint32_t isAlphaToCoverageEnabled = 0;
   uint32_t isAmbientOcclusionEnabled = 0;
   float ambientOcclusionStrength = 0.0f;
   uint32_t isShadowFilterWide = 1;
   float shadowFadeStart = s_UnreachableDistance;
   float shadowFadeEnd = 2.0f * s_UnreachableDistance;
   uint32_t isLightClusterViewEnabled = 0;
   std::array<float, 2> lightClusterScale = {};
   float lightClusterSliceScale = 0.0f;
   float lightClusterSliceBias = 0.0f;
};

static_assert(offsetof(FrameConstants, cascadeViewProjections) == 64);
static_assert(offsetof(FrameConstants, cascadeEnds) == 320);
static_assert(offsetof(FrameConstants, cascadeNormalOffsets) == 336);
static_assert(offsetof(FrameConstants, spotShadowViewProjections) == 352);
static_assert(offsetof(FrameConstants, spotShadowTexelScales) == 608);
static_assert(offsetof(FrameConstants, cameraPosition) == 624);
static_assert(offsetof(FrameConstants, exposure) == 636);
static_assert(offsetof(FrameConstants, cameraForward) == 640);
static_assert(offsetof(FrameConstants, unboundedLightCount) == 652);
static_assert(offsetof(FrameConstants, specularMipCount) == 656);
static_assert(offsetof(FrameConstants, shadowLightIndex) == 660);
static_assert(offsetof(FrameConstants, isCascadeViewEnabled) == 664);
static_assert(offsetof(FrameConstants, pointShadowNear) == 668);
static_assert(offsetof(FrameConstants, worldToEnvironment) == 672);
static_assert(offsetof(FrameConstants, environmentIntensity) == 720);
static_assert(offsetof(FrameConstants, isAlphaToCoverageEnabled) == 724);
static_assert(offsetof(FrameConstants, isAmbientOcclusionEnabled) == 728);
static_assert(offsetof(FrameConstants, ambientOcclusionStrength) == 732);
static_assert(offsetof(FrameConstants, isShadowFilterWide) == 736);
static_assert(offsetof(FrameConstants, shadowFadeStart) == 740);
static_assert(offsetof(FrameConstants, shadowFadeEnd) == 744);
static_assert(offsetof(FrameConstants, isLightClusterViewEnabled) == 748);
static_assert(offsetof(FrameConstants, lightClusterScale) == 752);
static_assert(offsetof(FrameConstants, lightClusterSliceScale) == 760);
static_assert(offsetof(FrameConstants, lightClusterSliceBias) == 764);
static_assert(sizeof(FrameConstants) == 768);

// Mirrors ShadowPassConstants in Model.slang: what the shadow pass needs to render one
// shadow map (a cascade, a spot light's map, or a face of a point light's cube).
struct ShadowPassConstants {
   Float4x4 viewProjection;
};

static_assert(sizeof(ShadowPassConstants) == 64);

// Positions of the frame descriptor set's ranges (see CreatePipeline).
enum FrameBinding : uint32_t {
   FrameBindingConstants,
   FrameBindingIrradiance,
   FrameBindingSpecular,
   FrameBindingBrdfLookupTable,
   FrameBindingShadowMap,
   FrameBindingSpotShadowMaps,
   FrameBindingPointShadowMaps,
   FrameBindingSampler,
   FrameBindingShadowSampler,
   FrameBindingSceneColor,
   FrameBindingSceneColorSampler,
   FrameBindingAmbientOcclusion,
   FrameBindingLights,
   FrameBindingLightClusters,
   FrameBindingLightIndices,
};

// Mirrors SkyboxConstants in Skybox.slang: the skybox pipelines' push constants.
struct SkyboxConstants {
   Float4x4 inverseViewProjection;
   std::array<float, 3> sunDirection = {};
   float scale = 1.0f;
   std::array<float, 3> sunIlluminance = {};
};

static_assert(offsetof(SkyboxConstants, sunDirection) == 64);
static_assert(offsetof(SkyboxConstants, scale) == 76);
static_assert(offsetof(SkyboxConstants, sunIlluminance) == 80);
static_assert(sizeof(SkyboxConstants) == 92);

// Positions of the skybox descriptor set's ranges (see CreateSkyboxPipeline).
enum SkyboxBinding : uint32_t {
   SkyboxBindingEnvironment,
   SkyboxBindingSampler,
   SkyboxBindingSkyView,
   SkyboxBindingTransmittance,
};

// Mirrors JointMatrix in Skinning.slang: an affine transform (3x4, row-major, 48 bytes),
// stored as the transpose of RTM's row-vector matrix, so that each row gives one component
// of the transformed point.
struct JointMatrix {
   std::array<float, 4> x;
   std::array<float, 4> y;
   std::array<float, 4> z;
};

static_assert(offsetof(JointMatrix, x) == 0);
static_assert(offsetof(JointMatrix, y) == 16);
static_assert(offsetof(JointMatrix, z) == 32);
static_assert(sizeof(JointMatrix) == 48);

// Mirrors SkinningConstants in Skinning.slang: the skinning pass's push constants.
struct SkinningConstants {
   uint32_t vertexCount = 0;
   uint32_t firstJoint = 0;
   uint32_t firstSkinnedVertex = 0;
   uint32_t padding = 0;
};

static_assert(sizeof(SkinningConstants) == 16);

// Skinning.slang reads MeshVertex as twelve floats, and SkinVertex as two uints of joint
// pairs and four floats.
static_assert(sizeof(MeshVertex) == 48);
static_assert(offsetof(MeshVertex, normal) == 12);
static_assert(offsetof(MeshVertex, uv) == 24);
static_assert(offsetof(MeshVertex, tangent) == 32);
static_assert(sizeof(SkinVertex) == 24);
static_assert(offsetof(SkinVertex, weights) == 8);

// Positions of the skinning pipeline's root descriptors.
enum SkinningBinding : uint32_t {
   SkinningBindingVertices,
   SkinningBindingSkinVertices,
   SkinningBindingJointMatrices,
   SkinningBindingSkinnedVertices,
};

// Must match [numthreads] in Skinning.slang.
constexpr uint32_t s_SkinningGroupSize = 64;

// Mirrors VertexInput in Lines.slang.
struct LineVertex {
   std::array<float, 3> position;
   std::array<float, 4> color;
};

static_assert(sizeof(LineVertex) == 28);

// Mirrors LinesConstants in Lines.slang.
struct LinesConstants {
   Float4x4 viewProjection;
};

// The skeleton view's colors, linear: bones, then each joint's x, y and z axes.
constexpr std::array<float, 4> s_BoneColor = {1.0f, 0.6f, 0.05f, 1.0f};
constexpr std::array<std::array<float, 4>, 3> s_AxisColors = {{
   {1.0f, 0.05f, 0.05f, 1.0f},
   {0.05f, 1.0f, 0.05f, 1.0f},
   {0.1f, 0.2f, 1.0f, 1.0f},
}};

// How long the skeleton view draws each joint's axes, as a fraction of its length.
constexpr float s_JointAxisScale = 0.25f;

// The format of each view's HDR target, which the main pass and the skybox draw into (see
// "HDR target" in SceneRenderer.h). Half floats reach about 65,000 with 11 bits of precision,
// plenty for exposed values. R11G11B10 floats would halve the memory, at the cost of alpha,
// precision and a format of its own; that can wait until bandwidth matters.
constexpr Format s_HdrFormat = Format::RGBA16Float;

// The bloom chain (see Bloom.slang): mip 0 is half the HDR target's size, and each level halves
// the one before. Six levels blur the widest over about 2^6 = 64 pixels of the full image,
// enough for a soft, wide glow. The chain stops early for small targets, before a level gets
// smaller than s_MinBloomMipSize texels across, where the filters' taps would mostly fall
// beyond its edges and the level would add only a blurred average of the whole image.
constexpr uint32_t s_MaxBloomMipCount = 6;
constexpr uint32_t s_MinBloomMipSize = 8;
// Bloom.slang declares a group size of 8x8 threads.
constexpr uint32_t s_BloomGroupSize = 8;

// The copy of the opaque scene that transmissive surfaces read (see "Scene colour" in
// SceneRenderer.h). Mip 0 is the HDR target's full size, so that smooth refraction, which
// samples it, is as sharp as the scene behind it; half size would blur every clear pane of
// glass, which is the commonest case, and the copy is cheap next to the main pass. Each
// further level halves the one before, blurred by Bloom.slang's 13-tap downsample, for rough
// refraction to sample by roughness. Eight levels blur over about 2^7 = 128 pixels, as wide
// as frosted glass needs; smaller levels would add little but a smear of the whole screen.
// Like bloom's, the chain stops before a level is smaller than s_MinSceneColorMipSize across.
constexpr uint32_t s_MaxSceneColorMipCount = 8;
constexpr uint32_t s_MinSceneColorMipSize = 8;

// Positions of the ranges in the bloom passes' descriptor set, as in Bloom.slang.
enum BloomBinding : uint32_t {
   BloomBindingOutput,
   BloomBindingInput,
   BloomBindingSampler,
};

// Positions of the ranges in the tone mapping pass's descriptor set, as in ToneMap.slang.
enum ToneMapBinding : uint32_t {
   ToneMapBindingScene,
   ToneMapBindingBloom,
   ToneMapBindingAmbientOcclusion,
   ToneMapBindingSampler,
};

// Mirrors ToneMapConstants in ToneMap.slang.
struct ToneMapConstants {
   std::array<float, 2> targetSize = {};
   float bloomStrength = 0.0f;
   float bloomScale = 0.0f;
   uint32_t isAmbientOcclusionViewEnabled = 0;
   uint32_t isScaled = 0;
   uint32_t isBloomFilterWide = 0;
};

static_assert(offsetof(ToneMapConstants, bloomStrength) == 8);
static_assert(offsetof(ToneMapConstants, isAmbientOcclusionViewEnabled) == 16);
static_assert(offsetof(ToneMapConstants, isScaled) == 20);
static_assert(offsetof(ToneMapConstants, isBloomFilterWide) == 24);
static_assert(sizeof(ToneMapConstants) == 28);

// Positions of the ranges in the exposure histogram passes' descriptor set, as in
// ExposureHistogram.slang.
enum ExposureHistogramBinding : uint32_t {
   ExposureHistogramBindingHistogram,
   ExposureHistogramBindingScene,
};

// Mirrors HistogramConstants in ExposureHistogram.slang.
struct ExposureHistogramConstants {
   float minLog2 = ExposureHistogramMinLog2;
   float binsPerLog2 = static_cast<float>(ExposureHistogramBinCount) / (ExposureHistogramMaxLog2 - ExposureHistogramMinLog2);
};

static_assert(sizeof(ExposureHistogramConstants) == 8);

// ExposureHistogram.slang's Accumulate declares 16x16 thread groups, one thread per bin, and
// Clear one group of a thread per bin.
constexpr uint32_t s_ExposureHistogramGroupSize = 16;
static_assert(s_ExposureHistogramGroupSize * s_ExposureHistogramGroupSize == ExposureHistogramBinCount);

// Ambient occlusion (see Gtao.slang). The view depth has a short mip chain, for distant horizon
// samples: four levels reach 8 times coarser than the image, which covers the longest steps a
// search takes at useful radii. Both shaders declare 8x8 thread groups.
constexpr uint32_t s_MaxViewDepthMipCount = 4;
constexpr uint32_t s_GtaoGroupSize = 8;

// Positions of the ranges in the GTAO depth passes' descriptor set, as in GtaoDepth.slang.
enum GtaoDepthBinding : uint32_t {
   GtaoDepthBindingOutput,
   GtaoDepthBindingInput,
};

// Positions of the ranges in the horizon search's, the denoiser's and the upsampler's descriptor
// sets, as in Gtao.slang. They differ only in the third: the horizon search's point sampler, the
// others' AO to filter.
enum GtaoBinding : uint32_t {
   GtaoBindingOutput,
   GtaoBindingViewDepth,
   GtaoBindingSampler = 2,
   GtaoBindingInputAmbientOcclusion = 2,
};

// Mirrors DepthConstants in GtaoDepth.slang.
struct GtaoDepthConstants {
   float nearDistance = 0.0f;
   float radius = 0.0f;
};

static_assert(sizeof(GtaoDepthConstants) == 8);

// Mirrors GtaoConstants in Gtao.slang.
struct GtaoConstants {
   std::array<float, 2> viewScale = {};
   float radius = 0.0f;
   float pixelsPerMetre = 0.0f;
   uint32_t depthLevel = 0;
};

static_assert(offsetof(GtaoConstants, radius) == 8);
static_assert(offsetof(GtaoConstants, pixelsPerMetre) == 12);
static_assert(offsetof(GtaoConstants, depthLevel) == 16);
static_assert(sizeof(GtaoConstants) == 20);

// Positions of the descriptor sets in the pipeline layout (see CreatePipeline). The shadow
// pipelines use the same positions.
constexpr uint32_t s_FrameSetIndex = 0;
constexpr uint32_t s_MaterialSetIndex = 1;

// Which way triangles are culled. Index into the pipeline tables.
enum class Culling : uint8_t {
   Back,
   Front,
   None,
};

constexpr std::size_t s_CullingCount = 3;

constexpr CullMode s_CullModes[s_CullingCount] = {CullMode::Back, CullMode::Front, CullMode::None};


// The layout of MeshVertex, in the order of the shader's vertex input locations.
const std::vector<VertexAttribute> s_VertexAttributes = {
   {.location = 0, .semanticName = "POSITION", .format = Format::RGB32Float, .offset = offsetof(MeshVertex, position)},
   {.location = 1, .semanticName = "NORMAL", .format = Format::RGB32Float, .offset = offsetof(MeshVertex, normal)},
   {.location = 2, .semanticName = "TEXCOORD", .semanticIndex = 0, .format = Format::RG32Float, .offset = offsetof(MeshVertex, uv)},
   {.location = 3, .semanticName = "TANGENT", .format = Format::RGBA32Float, .offset = offsetof(MeshVertex, tangent)},
};


// How a surface is drawn into the HDR target. Index into the pipeline tables, with Culling.
enum class SurfaceKind : uint8_t {
   Opaque,
   Blended,
   // Alpha-tested (cut-out) surfaces in a multisampled view, whose coverage comes from their
   // alpha (see "Alpha to coverage" in docs/SceneRenderer.md). With one sample they are drawn
   // as Opaque, discarding their holes in the shader.
   AlphaToCoverage,
};


Pipeline
CreatePipeline(GraphicsDevice& device, const Format colorFormat, const Format depthFormat, const uint32_t sampleCount, const Shader& vertexShader, const Shader& fragmentShader, const SurfaceKind kind, const Culling culling) {
   const bool isBlended = kind == SurfaceKind::Blended;
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .vertexAttributes = s_VertexAttributes,
         .vertexStride = sizeof(MeshVertex),
         .descriptorSets = {
            // s_FrameSetIndex: per-frame constants b0, the environment maps t0-t2, the shadow
            // maps t3-t5 (cascades, spot lights, point lights), the environment sampler s0,
            // the shadow maps' comparison sampler s1, the copy of the opaque scene t6 with its
            // sampler s2 (see "Scene colour" in SceneRenderer.h), the ambient occlusion t7, and the
            // lights, their clusters and the clusters' lists t8-t10, in space1, in the order of
            // FrameBinding.
            {
               .registerSpace = 1,
               .ranges = {
                  {.type = DescriptorType::ConstantBuffer, .baseRegister = 0},
                  {.type = DescriptorType::Texture, .baseRegister = 0},
                  {.type = DescriptorType::Texture, .baseRegister = 1},
                  {.type = DescriptorType::Texture, .baseRegister = 2},
                  {.type = DescriptorType::Texture, .baseRegister = 3},
                  {.type = DescriptorType::Texture, .baseRegister = 4},
                  {.type = DescriptorType::Texture, .baseRegister = 5},
                  {.type = DescriptorType::Sampler, .baseRegister = 0},
                  {.type = DescriptorType::Sampler, .baseRegister = 1},
                  {.type = DescriptorType::Texture, .baseRegister = 6},
                  {.type = DescriptorType::Sampler, .baseRegister = 2},
                  {.type = DescriptorType::Texture, .baseRegister = 7},
                  {.type = DescriptorType::StructuredBuffer, .baseRegister = 8},
                  {.type = DescriptorType::StructuredBuffer, .baseRegister = 9},
                  {.type = DescriptorType::StructuredBuffer, .baseRegister = 10},
               },
            },
            GetMaterialSetLayout(),
         },
         .pushConstantsSize = sizeof(DrawConstants),
         .cullMode = s_CullModes[static_cast<std::size_t>(culling)],
         .blendMode = isBlended ? BlendMode::Alpha : BlendMode::Opaque,
         .colorFormat = colorFormat,
         .depthFormat = depthFormat,
         // Blended surfaces are tested against the depth buffer, so opaque surfaces hide
         // them, but do not write to it: a blended surface must not hide what is behind it.
         .isDepthWriteEnabled = !isBlended,
         .sampleCount = sampleCount,
         .isAlphaToCoverageEnabled = kind == SurfaceKind::AlphaToCoverage,
      }
   );
}


// A depth-only pipeline: for one shadow map (a cascade, or a local light's map or cube face),
// from the light, or for the depth prepass, from the camera. Alpha-tested materials need a
// fragment shader to discard their holes; everything else needs none (see the shadow pass in
// Model.slang).
//
// Its frame set holds only the pass's ShadowPassConstants (b1), not the frame constants or
// the shadow maps: a texture cannot be rendered into and read in the same pass. The
// material set is the main pipelines' own, so materials need no second descriptor set.
Pipeline
CreateDepthOnlyPipeline(GraphicsDevice& device, const Shader& vertexShader, const Shader* fragmentShader, const Culling culling, const DepthBias& depthBias) {
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = fragmentShader,
         // Position and texture coordinates, which is all ShadowVertexInput declares. The
         // stride is still the whole vertex.
         .vertexAttributes = {s_VertexAttributes[0], s_VertexAttributes[2]},
         .vertexStride = sizeof(MeshVertex),
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = DescriptorType::ConstantBuffer, .baseRegister = 1}}},
            GetMaterialSetLayout(),
         },
         .pushConstantsSize = sizeof(DrawConstants),
         // The same culling as the main pass. Culling front faces instead, so that only
         // back faces reach the shadow map, is an old trick against acne on lit surfaces,
         // but it fails for open meshes and moves the acne to the shadowed side.
         .cullMode = s_CullModes[static_cast<std::size_t>(culling)],
         .depthFormat = Format::D32Float,
         .depthBias = depthBias,
      }
   );
}


// A pipeline for the entity id pass (see RenderEntityIds): the shadow pass's vertex shader
// and layout, so that the pass's frame set holds only its view-projection, with a fragment
// shader that writes each draw's entity id. Every material binds its material set, for the
// cut-out test.
Pipeline
CreateEntityIdPipeline(GraphicsDevice& device, const Format depthFormat, const Shader& vertexShader, const Shader& fragmentShader, const Culling culling) {
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .vertexAttributes = {s_VertexAttributes[0], s_VertexAttributes[2]},
         .vertexStride = sizeof(MeshVertex),
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = DescriptorType::ConstantBuffer, .baseRegister = 1}}},
            GetMaterialSetLayout(),
         },
         .pushConstantsSize = sizeof(DrawConstants),
         .cullMode = s_CullModes[static_cast<std::size_t>(culling)],
         .colorFormat = SceneRenderer::EntityIdFormat,
         .depthFormat = depthFormat,
      }
   );
}


// The skybox: a full-screen triangle at the far plane, drawn after opaque geometry where
// nothing else has been drawn (see Skybox.slang). fragmentEntryPoint draws an environment cube
// (FragmentMain) or the atmosphere (AtmosphereFragmentMain); both have the same layout, in the
// order of SkyboxBinding.
Pipeline
CreateSkyboxPipeline(GraphicsDevice& device, const char* fragmentEntryPoint, const Format colorFormat, const Format depthFormat, const uint32_t sampleCount) {
   const Shader vertexShader(device, "Skybox", "VertexMain");
   const Shader fragmentShader(device, "Skybox", fragmentEntryPoint);
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = DescriptorType::Texture, .baseRegister = 0}, {.type = DescriptorType::Sampler, .baseRegister = 0}, {.type = DescriptorType::Texture, .baseRegister = 1}, {.type = DescriptorType::Texture, .baseRegister = 2}}},
         },
         .pushConstantsSize = sizeof(SkyboxConstants),
         .cullMode = CullMode::None,
         .colorFormat = colorFormat,
         .depthFormat = depthFormat,
         // The depth buffer is cleared to 0, the far plane in reversed-Z. Only pixels still at
         // 0, where no geometry was drawn, pass "greater or equal" against the triangle's 0.
         .depthCompareOp = CompareOp::GreaterEqual,
         .isDepthWriteEnabled = false,
         .sampleCount = sampleCount,
      }
   );
}


// The skinning pass (see Skinning.slang). Everything it reads and writes changes with each
// mesh, so it is all bound directly to the pipeline rather than through descriptor sets, in
// the order of SkinningBinding.
Pipeline
CreateSkinningPipeline(GraphicsDevice& device) {
   const Shader computeShader(device, "Skinning", "ComputeMain");
   return Pipeline(
      device,
      ComputePipelineSettings{
         .computeShader = &computeShader,
         .pushConstantsSize = sizeof(SkinningConstants),
         .rootDescriptors = {
            {.type = DescriptorType::StructuredBuffer, .baseRegister = 0},
            {.type = DescriptorType::StructuredBuffer, .baseRegister = 1},
            {.type = DescriptorType::StructuredBuffer, .baseRegister = 2},
            {.type = DescriptorType::StorageStructuredBuffer, .baseRegister = 0},
         },
      }
   );
}


// Coloured lines, drawn over everything (see Lines.slang), in the tone mapping pass, which has
// no depth target.
Pipeline
CreateLinesPipeline(GraphicsDevice& device, const Format colorFormat) {
   const Shader vertexShader(device, "Lines", "VertexMain");
   const Shader fragmentShader(device, "Lines", "FragmentMain");
   return Pipeline(
      device,
      GraphicsPipelineSettings{
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .vertexAttributes = {
            {.location = 0, .semanticName = "POSITION", .format = Format::RGB32Float, .offset = offsetof(LineVertex, position)},
            {.location = 1, .semanticName = "COLOR", .format = Format::RGBA32Float, .offset = offsetof(LineVertex, color)},
         },
         .vertexStride = sizeof(LineVertex),
         .pushConstantsSize = sizeof(LinesConstants),
         .topology = PrimitiveTopology::LineList,
         .cullMode = CullMode::None,
         .blendMode = BlendMode::Alpha,
         .colorFormat = colorFormat,
      }
   );
}


// Tone mapping: a full-screen triangle that reads each view's HDR target and bloom texture and
// writes display values into the caller's target (see ToneMap.slang). No depth target. The
// sampler is for the bloom texture, in the order of ToneMapBinding.
Pipeline
CreateToneMapPipeline(GraphicsDevice& device, const Format colorFormat) {
   const Shader vertexShader(device, "ToneMap", "VertexMain");
   const Shader fragmentShader(device, "ToneMap", "FragmentMain");
   return Pipeline(
      device,
      GraphicsPipelineSettings{
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .descriptorSets = {
            {.registerSpace = 1,
             .ranges = {
                {.type = DescriptorType::Texture, .baseRegister = 0},
                {.type = DescriptorType::Texture, .baseRegister = 1},
                {.type = DescriptorType::Texture, .baseRegister = 2},
                {.type = DescriptorType::Sampler, .baseRegister = 0},
             }},
         },
         .pushConstantsSize = sizeof(ToneMapConstants),
         .cullMode = CullMode::None,
         .colorFormat = colorFormat,
      }
   );
}


// One of the bloom passes, the compute shader entryPoint of Bloom.slang. They share a layout:
// the mip level written u0, the image read t0 and its sampler s0, in space1, in the order of
// BloomBinding. So a set made for one works with all of them.
Pipeline
CreateBloomPipeline(GraphicsDevice& device, const char* entryPoint) {
   const Shader computeShader(device, "Bloom", entryPoint);
   return Pipeline(
      device,
      ComputePipelineSettings{
         .computeShader = &computeShader,
         .descriptorSets = {
            {.registerSpace = 1,
             .ranges = {
                {.type = DescriptorType::StorageTexture, .baseRegister = 0},
                {.type = DescriptorType::Texture, .baseRegister = 0},
                {.type = DescriptorType::Sampler, .baseRegister = 0},
             }},
         },
      }
   );
}


// One of the exposure histogram passes, the compute shader entryPoint of ExposureHistogram.slang.
// They share a layout: the histogram written u0 and the HDR image read t0, in space1, in the
// order of ExposureHistogramBinding, with the histogram's range as push constants.
Pipeline
CreateExposureHistogramPipeline(GraphicsDevice& device, const char* entryPoint) {
   const Shader computeShader(device, "ExposureHistogram", entryPoint);
   return Pipeline(
      device,
      ComputePipelineSettings{
         .computeShader = &computeShader,
         .descriptorSets = {
            {.registerSpace = 1,
             .ranges = {
                {.type = DescriptorType::StorageTexture, .baseRegister = 0},
                {.type = DescriptorType::Texture, .baseRegister = 0},
             }},
         },
         .pushConstantsSize = sizeof(ExposureHistogramConstants),
      }
   );
}


uint32_t
BloomGroupCount(const uint32_t size) {
   return (size + s_BloomGroupSize - 1) / s_BloomGroupSize;
}


// One of the GTAO depth passes, the compute shader entryPoint of GtaoDepth.slang: the mip level
// written u0 and the depth read t0, in space1, in the order of GtaoDepthBinding.
Pipeline
CreateGtaoDepthPipeline(GraphicsDevice& device, const char* entryPoint) {
   const Shader computeShader(device, "GtaoDepth", entryPoint);
   return Pipeline(
      device,
      ComputePipelineSettings{
         .computeShader = &computeShader,
         .descriptorSets = {
            {.registerSpace = 1,
             .ranges = {
                {.type = DescriptorType::StorageTexture, .baseRegister = 0},
                {.type = DescriptorType::Texture, .baseRegister = 0},
             }},
         },
         .pushConstantsSize = sizeof(GtaoDepthConstants),
      }
   );
}


// The horizon search, the denoiser or the upsampler, the compute shader entryPoint of Gtao.slang:
// the AO written u0 and the view depth t0, then third, in space1, in the order of GtaoBinding. The
// horizon search's third is a sampler (s0), the others' the AO they filter (t1).
Pipeline
CreateGtaoPipeline(GraphicsDevice& device, const char* entryPoint, const DescriptorRange& third) {
   const Shader computeShader(device, "Gtao", entryPoint);
   return Pipeline(
      device,
      ComputePipelineSettings{
         .computeShader = &computeShader,
         .descriptorSets = {
            {.registerSpace = 1,
             .ranges = {
                {.type = DescriptorType::StorageTexture, .baseRegister = 0},
                {.type = DescriptorType::Texture, .baseRegister = 0},
                third,
             }},
         },
         .pushConstantsSize = sizeof(GtaoConstants),
      }
   );
}


uint32_t
GtaoGroupCount(const uint32_t size) {
   return (size + s_GtaoGroupSize - 1) / s_GtaoGroupSize;
}


Texture
CreateShadowMapTexture(GraphicsDevice& device, const uint32_t size, const uint32_t layerCount, const bool isCube) {
   return Texture(device, {.width = size, .height = size, .format = Format::D32Float, .usage = TextureUsage::DepthAttachment | TextureUsage::ShaderResource, .layerCount = layerCount, .isArray = true, .isCube = isCube});
}


// The axis-aligned box, in world space, around a box in local space. Each corner is
// transformed, since a rotated box is no longer axis-aligned.
BoundingBox
TransformBounds(const BoundingBox& bounds, const rtm::matrix3x4f& world) {
   auto worldMin = rtm::vector_set(std::numeric_limits<float>::max());
   auto worldMax = rtm::vector_set(std::numeric_limits<float>::lowest());
   for (int corner = 0; corner < 8; ++corner) {
      const auto point = rtm::vector_set(
         corner & 1 ? rtm::vector_get_x(bounds.max) : rtm::vector_get_x(bounds.min),
         corner & 2 ? rtm::vector_get_y(bounds.max) : rtm::vector_get_y(bounds.min),
         corner & 4 ? rtm::vector_get_z(bounds.max) : rtm::vector_get_z(bounds.min)
      );
      const auto worldPoint = rtm::matrix_mul_point3(point, world);
      worldMin = rtm::vector_min(worldMin, worldPoint);
      worldMax = rtm::vector_max(worldMax, worldPoint);
   }
   return {worldMin, worldMax};
}


void
GrowBounds(std::optional<BoundingBox>& bounds, const BoundingBox& box) {
   if (!bounds) {
      bounds = box;
   } else {
      bounds->min = rtm::vector_min(bounds->min, box.min);
      bounds->max = rtm::vector_max(bounds->max, box.max);
   }
}


// The 3x3 part of a world transform: its rotation, scale and shear.
rtm::matrix3x3f
GetLinearPart(const rtm::matrix3x4f& world) {
   return rtm::matrix_set(world.x_axis, world.y_axis, world.z_axis);
}


// Takes world directions into an environment's own space, given its entity's world
// transform. Transforms have no shear (see Transform.h), so removing the scale from the 3x3
// part leaves the rotation, whose inverse is its transpose. With RTM's row vectors, d_world =
// d_environment * R, so d_environment = d_world * transpose(R).
rtm::matrix3x3f
ComputeWorldToEnvironment(const rtm::matrix3x4f& world) {
   return rtm::matrix_transpose(rtm::matrix_remove_scale(GetLinearPart(world)));
}


// The atmosphere's sun.
struct Sun {
   // The unit direction towards it, in world space.
   std::array<float, 3> direction = {};
   // Its illuminance above the atmosphere, lux in each channel.
   std::array<float, 3> illuminance = {};
   // The directional light it is, or null for the default sun.
   Entity entity;
};


// The sun that lights the atmosphere: the scene's brightest directional light, the one that
// casts cascaded shadows (see ChooseShadowLight), whose intensity is taken as its illuminance
// above the atmosphere. A directional light shines along its entity's -Z axis, so the sun lies
// along +Z.
//
// A scene with no directional light still gets a sky: a 100,000 lux sun 30 degrees above the
// horizon, ahead (-Z). It lights nothing but the sky, as the SkyLight's defaults suit a sun
// whether or not the scene has one.
//
// Render picks the shadow light by the same test on the GPU lights, but after the sun's has been
// dimmed by the atmosphere (see BeginFrame), so at sunset a second, weaker directional light can
// take the shadows from it.
Sun
FindSun(const Scene& scene) {
   Sun sun = {.direction = {0.0f, 0.5f, -0.8660254f}, .illuminance = {100000.0f, 100000.0f, 100000.0f}};
   bool isFound = false;
   float brightest = 0.0f;
   scene.Each<const Light, const WorldTransform>([&](const Entity entity, const Light& light, const WorldTransform& world) {
      if (light.Type != LightType::Directional) {
         return;
      }
      const float brightness = light.Intensity * std::ranges::max(light.Color);
      if (isFound && brightness <= brightest) {
         return;
      }
      isFound = true;
      brightest = brightness;
      sun.entity = entity;
      rtm::vector_store3(rtm::vector_normalize3(world.Matrix.z_axis), sun.direction.data());
      for (std::size_t i = 0; i < 3; ++i) {
         sun.illuminance[i] = light.Color[i] * light.Intensity;
      }
   });
   return sun;
}


// The determinant of the 3x3 part says how a transform changes volumes: zero means it
// flattens the mesh (glTF uses a zero scale to hide nodes), and negative means it mirrors
// it.
bool
IsFlattening(const float determinant) {
   return std::abs(determinant) < std::numeric_limits<float>::min();
}


JointMatrix
ToJointMatrix(const rtm::matrix3x4f& matrix) {
   // The matrix's rows are its axes and translation; JointMatrix's rows are its columns.
   std::array<std::array<float, 4>, 4> rows = {};
   rtm::vector_store(matrix.x_axis, rows[0].data());
   rtm::vector_store(matrix.y_axis, rows[1].data());
   rtm::vector_store(matrix.z_axis, rows[2].data());
   rtm::vector_store(matrix.w_axis, rows[3].data());
   return {
      .x = {rows[0][0], rows[1][0], rows[2][0], rows[3][0]},
      .y = {rows[0][1], rows[1][1], rows[2][1], rows[3][1]},
      .z = {rows[0][2], rows[1][2], rows[2][2], rows[3][2]},
   };
}


// The SkeletonPose that poses a skinned mesh on entity bound to skeleton: the nearest one at
// or above the entity that holds a pose of that skeleton. Null if there is none, or it has no
// pose yet. Its entity is the space the pose is in.
std::pair<Entity, const SkeletonPose*>
FindSkeletonPose(const Scene& scene, const Entity entity, const AssetId skeleton) {
   for (Entity current = entity; !current.IsNull(); current = scene.GetParent(current)) {
      const SkeletonPose* pose = scene.TryGet<SkeletonPose>(current);
      if (pose != nullptr && pose->PoseSkeleton == skeleton && !pose->ModelPose.empty()) {
         return {current, pose};
      }
   }
   return {Entity(), nullptr};
}


// Whether pose has every joint skin refers to. A skin's skeleton is the skeleton its pose
// was made for, so it always should; this guards against assets that disagree.
bool
CanPose(const GpuSkin& skin, const std::span<const rtm::vqvf> pose) {
   return std::ranges::all_of(skin.joints, [&](const uint16_t joint) {
      return joint < pose.size();
   });
}


// The box around a skinned mesh posed by pose, in the pose's space: each joint's box (see
// GpuSkin::jointBounds) moved with its joint.
std::optional<BoundingBox>
ComputeSkinnedBounds(const GpuSkin& skin, const std::span<const rtm::vqvf> pose) {
   std::optional<BoundingBox> bounds;
   for (std::size_t i = 0; i < skin.joints.size(); ++i) {
      if (skin.jointBounds[i]) {
         GrowBounds(bounds, TransformBounds(*skin.jointBounds[i], rtm::matrix_from_vqv(pose[skin.joints[i]])));
      }
   }
   return bounds;
}


// Makes buffer at least size bytes, replacing it if it is smaller with one half as big again,
// so that a scene growing a little at a time does not replace it every frame. Returns
// whether it was replaced.
//
// Each frame in flight has buffers of its own, which only it uses, and the GPU has finished
// with a frame's buffers by the time the CPU records that frame again (see SwapChain), so
// the old buffer can go straight away.
bool
ReserveBuffer(GraphicsDevice& device, std::optional<Buffer>& buffer, const uint64_t size, BufferSettings settings) {
   if (buffer && buffer->GetSize() >= size) {
      return false;
   }
   settings.size = size + size / 2;
   if (settings.structureStride > 0) {
      // A whole number of structures.
      settings.size -= settings.size % settings.structureStride;
   }
   buffer.reset();
   buffer.emplace(device, settings);
   return true;
}


// Writes elements into a structured buffer of a view's, made or replaced as they need, and bound at
// binding of the view's frame set. The GPU must have finished with both, as it has with a view's
// resources when they come to be used again.
template<typename T>
void
WriteStructuredBuffer(GraphicsDevice& device, std::optional<Buffer>& buffer, DescriptorSet& frameSet, const FrameBinding binding, const std::vector<T>& elements) {
   // There is room for one even if there are none, as a buffer cannot be empty and one must be bound.
   if (ReserveBuffer(device, buffer, std::max(elements.size(), std::size_t{1}) * sizeof(T), {.usage = BufferUsage::ShaderResource, .structureStride = sizeof(T), .isHostWritable = true})) {
      frameSet.SetStructuredBuffer(binding, *buffer);
   }
   if (!elements.empty()) {
      buffer->Write(std::as_bytes(std::span(elements)));
   }
}


// One depth-only pass that renders a spot light's shadow map, or one face of a point light's
// cube.
struct LocalShadowPassData {
   rtm::matrix4x4f viewProjection;
   // The light's reach, for skipping casters too far away to matter.
   rtm::vector4f lightPosition = rtm::vector_zero();
   float range = std::numeric_limits<float>::infinity();
   // The layer rendered into: the spot light's layer, or 6 * cube + face for a point light.
   uint32_t layer = 0;
   bool isPointLight = false;
   // Cube faces are rendered through a mirroring view (see CreateCubeFaceViewMatrix), which
   // reverses the winding of every triangle.
   bool isMirrored = false;
};

struct LocalShadows {
   std::vector<LocalShadowPassData> passes;
   uint32_t spotCount = 0;
   uint32_t pointCount = 0;
};


// Chooses the light that casts cascaded shadows, the brightest directional light, and returns its
// index. Without a directional light, returns s_NoShadow.
uint32_t
ChooseShadowLight(const std::span<const LightSelection::Entry> lights) {
   uint32_t shadowLightIndex = s_NoShadow;
   float brightest = 0.0f;
   for (uint32_t i = 0; i < lights.size(); ++i) {
      const GpuLight& light = lights[i].light;
      if (light.type == GpuLightType::Directional && std::ranges::max(light.intensity) > brightest) {
         shadowLightIndex = i;
         brightest = std::ranges::max(light.intensity);
      }
   }
   return shadowLightIndex;
}


// Works out the passes that render the shadow maps of the spot and point lights chosen to have
// them (see LightSelection.h), at most s_MaxSpotShadows and s_MaxPointShadows. Records each chosen
// light's shadowIndex, and the shaders' shadow parameters in the frame constants.
//
// A spot light sees the scene through a perspective projection along its axis, wide enough
// for its outer cone. A point light shines everywhere, so it needs six: a cube of 90 degree
// views, one along each axis, sampled in the shader by the direction from the light.
//
// Both use the engine's reversed-Z perspective projection with its far plane at infinity,
// so stored depth is near / distance along the view axis. For a cube that axis is whichever
// of x, y and z is largest in the direction from the light, so the shader can recompute
// the depth to compare against from the direction alone, without the faces' matrices. The
// near plane is scaled with the scene; anything nearer the light than that casts no
// shadow.
LocalShadows
SetUpLocalShadows(FrameConstants& frameConstants, const std::span<LightSelection::Entry> lights, const float sceneRadius, bool& hasWarnedAboutSpotCone) {
   const float nearDistance = sceneRadius * 1e-3f;
   frameConstants.pointShadowNear = nearDistance;

   LocalShadows shadows;
   for (LightSelection::Entry& entry : lights) {
      if (!entry.hasShadow) {
         continue;
      }
      GpuLight& light = entry.light;
      const rtm::vector4f position = rtm::vector_load3(light.position.data());
      const float range = light.inverseRange > 0.0f ? 1.0f / light.inverseRange : std::numeric_limits<float>::infinity();

      if (light.type == GpuLightType::Spot) {
         const float outerAngle = GetSpotOuterAngle(light);
         if (outerAngle > s_MaxSpotShadowAngle && !hasWarnedAboutSpotCone) {
            PKZL_LOG_WARN("A spot light's cone is {:.0f} degrees wide; its shadows cover only the middle {:.0f}", 2.0f * outerAngle * 180.0f / s_Pi, 2.0f * s_MaxSpotShadowAngle * 180.0f / s_Pi);
            hasWarnedAboutSpotCone = true;
         }
         const float halfAngle = std::min(outerAngle, s_MaxSpotShadowAngle);

         const rtm::vector4f direction = rtm::vector_load3(light.direction.data());
         const rtm::vector4f up = std::abs(rtm::vector_get_y(direction)) < 0.99f ? rtm::vector_set(0.0f, 1.0f, 0.0f) : rtm::vector_set(0.0f, 0.0f, 1.0f);
         const rtm::matrix4x4f view = CreateLookAtMatrix(position, rtm::vector_add(position, direction), up);
         const rtm::matrix4x4f projection = CreatePerspectiveMatrix(2.0f * halfAngle, 1.0f, nearDistance);
         const rtm::matrix4x4f viewProjection = rtm::matrix_mul(view, projection);

         const uint32_t index = shadows.spotCount++;
         light.shadowIndex = index;
         frameConstants.spotShadowViewProjections[index] = ToFloat4x4(viewProjection);
         // At distance 1 the map is 2 * tan(halfAngle) across, spread over its texels.
         frameConstants.spotShadowTexelScales[index] = 2.0f * std::tan(halfAngle) / static_cast<float>(s_SpotShadowMapSize);
         shadows.passes.push_back({.viewProjection = viewProjection, .lightPosition = position, .range = range, .layer = index});
      } else {
         const uint32_t index = shadows.pointCount++;
         light.shadowIndex = index;
         const rtm::matrix4x4f projection = CreatePerspectiveMatrix(s_Pi / 2.0f, 1.0f, nearDistance);
         for (uint32_t face = 0; face < 6; ++face) {
            const rtm::matrix4x4f viewProjection = rtm::matrix_mul(CreateCubeFaceViewMatrix(position, face), projection);
            shadows.passes.push_back({.viewProjection = viewProjection, .lightPosition = position, .range = range, .layer = 6 * index + face, .isPointLight = true, .isMirrored = true});
         }
      }
   }
   return shadows;
}


// Fits the shadow cascades of a directional light to the camera's current view, filling in the
// cascade fields of the frame constants, and returns them for culling the shadow pass's draws. See
// ShadowCascades.h for how a cascade is fitted.
//
// Only the part of the view that the scene can occupy needs shadows: from where its bounding
// box begins along the view direction to where it ends. The cascades split that range, not
// a fixed shadow distance, which gives the most resolution whether the camera is inside
// the scene or looking at it from afar. The box is used rather than the bounding sphere
// because it is much tighter around flat or long scenes: looking down on a building, the
// sphere would reach far above the roof and give the nearest cascades empty air.
//
// A game would more often use a fixed distance, beyond which shadows fade out, since its
// world is much larger than the part of it worth shadowing. Tighter still is to read the
// nearest and farthest depths actually visible back from the depth buffer ("sample
// distribution shadow maps").
//
// Shadows can also be cast by anything in the scene, so the caster sphere is the scene's
// bounding sphere.
std::array<ShadowCascade, s_CascadeCount>
FitShadowCascades(FrameConstants& frameConstants, const GpuLight& light, const SceneView& view, const float aspectRatio, const BoundingBox& bounds, const float radius, const uint32_t cascadeCount, const uint32_t mapSize) {
   // How far the box extends along the view direction either side of its centre: the sum of
   // its half-extents, each weighted by how closely the view direction follows that axis.
   const rtm::vector4f center = rtm::vector_mul(rtm::vector_add(bounds.min, bounds.max), 0.5f);
   const rtm::vector4f halfExtent = rtm::vector_mul(rtm::vector_sub(bounds.max, bounds.min), 0.5f);
   const float extentAlongView = rtm::vector_dot3(rtm::vector_abs(view.forward), halfExtent);
   const float centerDistance = rtm::vector_dot3(rtm::vector_sub(center, view.position), view.forward);
   const float shadowNear = std::max(centerDistance - extentAlongView, view.nearDistance);
   float shadowFar = std::max(centerDistance + extentAlongView, shadowNear * 2.0f);
   // A scene further away than the limit has no shadows at all, but the cascades still need a range.
   if (view.maxShadowDistance > 0.0f && view.maxShadowDistance < shadowFar) {
      shadowFar = std::max(view.maxShadowDistance, shadowNear * 2.0f);
      frameConstants.shadowFadeStart = (1.0f - s_ShadowFadeFraction) * view.maxShadowDistance;
      frameConstants.shadowFadeEnd = view.maxShadowDistance;
   }
   const std::vector<float> splits = ComputeCascadeSplits(shadowNear, shadowFar, cascadeCount, s_CascadeLogarithmicWeight);

   std::array<ShadowCascade, s_CascadeCount> cascades;
   for (uint32_t i = 0; i < cascadeCount; ++i) {
      const ShadowCascade& cascade = cascades[i] = FitShadowCascade({
         .cameraPosition = view.position,
         .cameraForward = view.forward,
         .verticalFov = view.verticalFov,
         .aspectRatio = aspectRatio,
         .nearDistance = splits[i],
         .farDistance = splits[i + 1],
         .lightDirection = rtm::vector_load3(light.direction.data()),
         .casterCenter = center,
         .casterRadius = radius,
         .mapSize = mapSize,
      });
      frameConstants.cascadeViewProjections[i] = ToFloat4x4(cascade.viewProjection);
      frameConstants.cascadeEnds[i] = splits[i + 1];
      // About one and a half texels, which in testing removes acne without visibly moving
      // shadows. See SampleShadow in Model.slang.
      frameConstants.cascadeNormalOffsets[i] = 1.5f * cascade.texelSize;
   }
   // The shader always chooses among s_CascadeCount cascades. With fewer, the last one ends too far
   // away for any point to be past it, or in the band where it would fade into the next.
   for (uint32_t i = cascadeCount - 1; i + 1 < s_CascadeCount; ++i) {
      frameConstants.cascadeEnds[i] = s_UnreachableDistance;
   }
   return cascades;
}


// Clears each layer of a depth texture, which must be in the DepthAttachment state, to the far
// plane.
void
ClearDepthLayers(CommandList& commandList, const Texture& texture, const uint32_t layerCount) {
   for (uint32_t layer = 0; layer < layerCount; ++layer) {
      const RenderTarget target = texture.GetRenderTarget(layer);
      commandList.BeginRendering({.depthTarget = &target, .clearDepth = 0.0f});
      commandList.EndRendering();
   }
}

}


// One submesh to draw, at one place in the scene.
struct SceneRenderer::DrawItem {
   DrawConstants constants;
   // Valid for the frame the item was gathered in.
   const GpuMesh* mesh = nullptr;
   // The mesh's own vertices, or for a skinned mesh, the frame's skinned vertices, of which
   // the mesh's start at firstVertex.
   const Buffer* vertexBuffer = nullptr;
   uint32_t firstVertex = 0;
   const GpuSubmesh* submesh = nullptr;
   const GpuMaterial* material = nullptr;
   // Drawn with front and back faces swapped, because its transform is a mirror image.
   bool isMirrored = false;
   // A sphere around the submesh's bounds in world space: its centre sorts blended draws,
   // and the whole sphere decides which shadow maps it is drawn into.
   // Kept as plain floats, not an rtm::vector4f, whose 16-byte alignment would pad the
   // struct.
   std::array<float, 3> center = {};
   float radius = 0.0f;
   // Half the size of the bounds' box, whose centre is the sphere's.
   std::array<float, 3> halfExtent = {};
   // The most the transform stretches any of the mesh's axes, for turning errors in its levels of
   // detail into world units.
   float scale = 1.0f;

   rtm::vector4f GetCenter() const {
      return rtm::vector_load3(center.data());
   }

   // From a point to the nearest point of the bounds' box; 0 inside it.
   float GetDistance(const rtm::vector4f point) const {
      const rtm::vector4f offset = rtm::vector_abs(rtm::vector_sub(point, GetCenter()));
      return rtm::vector_length3(rtm::vector_max(rtm::vector_sub(offset, rtm::vector_load3(halfExtent.data())), rtm::vector_zero()));
   }

   // The range of indices to draw for one of the submesh's chains of levels, given the largest error
   // allowed, in world units.
   MeshLod ChooseLod(const std::vector<MeshLod>& lods, const float maxError) const {
      const MeshLod* lod = SelectLod(lods, maxError / scale);
      return lod != nullptr ? *lod : GetFullDetail();
   }

   MeshLod GetFullDetail() const {
      return {.firstIndex = submesh->firstIndex, .indexCount = submesh->indexCount};
   }
};


namespace {

// The one sampler every material texture is read with. Anisotropic filtering takes several lookups
// along the direction a surface is squashed on screen, up to the number given, so that textures on
// floors and walls seen at a slant stay sharp.
Sampler
CreateMaterialSampler(GraphicsDevice& device, const uint32_t anisotropy) {
   return Sampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::Repeat, .maxAnisotropy = anisotropy});
}

}


SceneRenderer::SceneRenderer(GraphicsDevice& device, AssetManager& assets, const SwapChain& swapChain)
: SceneRenderer(device, assets, SceneRendererSettings{.colorFormat = swapChain.GetFormat(), .depthFormat = swapChain.GetDepthFormat(), .framesInFlight = swapChain.GetFramesInFlight()}) {}


// The simple sky is not made here: the first Render makes it in the colors the scene asks
// for (see PrepareEnvironment).
//
// The samplers: materials' textures repeat, with anisotropic filtering. The environment is
// clamped, so that the BRDF lookup table's edges are not blended with the opposite edges.
// The shadow maps are read with a comparison sampler: linear filtering makes each lookup
// compare the four nearest texels and blend the results (hardware PCF), and outside the map
// the border's depth of 0 (the far plane under reversed-Z) leaves everything lit.
//
// The spot and point lights' shadow maps are allocated for the most lights that can cast
// shadows, so that the number doing so can change from frame to frame.
SceneRenderer::SceneRenderer(GraphicsDevice& device, AssetManager& assets, const SceneRendererSettings& settings)
: m_Device(device)
, m_Assets(assets)
, m_WhiteTexture(device, {.width = 1, .height = 1, .format = Format::RGBA8Srgb}, std::array{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}})
, m_FlatNormalTexture(device, {.width = 1, .height = 1, .format = Format::RGBA8Unorm}, std::array{std::byte{128}, std::byte{128}, std::byte{255}, std::byte{255}})
, m_MaterialSampler(CreateMaterialSampler(device, m_TextureAnisotropy))
, m_EnvironmentSampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::ClampToEdge})
, m_ShadowSampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::ClampToBorder, .borderColor = BorderColor::OpaqueBlack, .compareOp = CompareOp::GreaterEqual})
, m_BloomSampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::ClampToEdge})
, m_SceneColorSampler(device, {.filter = Filter::Linear, .addressMode = AddressMode::ClampToEdge})
, m_PointSampler(device, {.filter = Filter::Nearest, .addressMode = AddressMode::ClampToEdge})
, m_DepthFormat(settings.depthFormat)
, m_DepthResolveOp(device.GetDepthResolveOp())
, m_SingleSamplePipelines(CreateScenePipelines(device, settings.depthFormat, 1))
, m_SkinningPipeline(CreateSkinningPipeline(device))
, m_LinesPipeline(CreateLinesPipeline(device, settings.colorFormat))
, m_BloomDownsampleFirstPipeline(CreateBloomPipeline(device, "DownsampleFirst"))
, m_BloomDownsamplePipeline(CreateBloomPipeline(device, "Downsample"))
, m_BloomUpsamplePipeline(CreateBloomPipeline(device, "Upsample"))
, m_GtaoLinearizeDepthPipeline(CreateGtaoDepthPipeline(device, "LinearizeDepth"))
, m_GtaoDownsampleDepthPipeline(CreateGtaoDepthPipeline(device, "DownsampleDepth"))
, m_GtaoHorizonSearchPipeline(CreateGtaoPipeline(device, "HorizonSearch", {.type = DescriptorType::Sampler, .baseRegister = 0}))
, m_GtaoDenoisePipeline(CreateGtaoPipeline(device, "Denoise", {.type = DescriptorType::Texture, .baseRegister = 1}))
, m_GtaoUpsamplePipeline(CreateGtaoPipeline(device, "Upsample", {.type = DescriptorType::Texture, .baseRegister = 1}))
, m_ToneMapPipeline(CreateToneMapPipeline(device, settings.colorFormat))
, m_ExposureHistogramClearPipeline(CreateExposureHistogramPipeline(device, "Clear"))
, m_ExposureHistogramPipeline(CreateExposureHistogramPipeline(device, "Accumulate"))
, m_CascadeShadowMap(CreateShadowMapTexture(device, s_DefaultShadowMapSize, s_CascadeCount, false))
, m_SpotShadowMaps(CreateShadowMapTexture(device, s_SpotShadowMapSize, s_MaxSpotShadows, false))
, m_PointShadowMaps(CreateShadowMapTexture(device, s_PointShadowMapSize, s_MaxPointShadows, true))
, m_Atmosphere(device)
, m_SkyboxSet(device, m_SingleSamplePipelines.skybox, 0) {
   // The largest sample count both the HDR and the depth format support, if multisampled depth
   // can be resolved at all. Devices that support a count support the smaller ones too.
   if (m_DepthResolveOp) {
      for (const uint32_t sampleCount : {8u, 4u, 2u}) {
         if (device.IsSampleCountSupported(s_HdrFormat, sampleCount) && device.IsSampleCountSupported(settings.depthFormat, sampleCount)) {
            m_MaxSampleCount = sampleCount;
            break;
         }
      }
   }
   if (m_MaxSampleCount == 1) {
      PKZL_LOG_WARN("The graphics device cannot multisample and resolve the scene's targets: views are drawn with one sample, without alpha to coverage.");
   }

   // The shadow pipelines, for opaque and alpha-tested materials and each culling mode.
   // Blended surfaces cast no shadow: a partly transparent surface would need to let part
   // of the light through, which a depth map cannot express.
   //
   // Shadow maps push depths away from the light, in proportion to how steeply the surface's
   // depth changes across a texel, against shadow acne (see DepthBias and Model.slang). The
   // constant term is left at 0: with a float depth buffer its unit, the smallest representable
   // step, is far too small to matter at the depths an orthographic projection produces.
   //
   // The depth prepass draws the same surfaces from the camera, with the same shaders, but
   // without a bias: its depth must be where the surfaces are.
   const Shader shadowVertexShader(device, "Model", "ShadowVertexMain");
   const Shader shadowFragmentShader(device, "Model", "ShadowFragmentMain");
   for (const bool isAlphaTested : {false, true}) {
      for (const Culling culling : {Culling::Back, Culling::Front, Culling::None}) {
         const Shader* fragmentShader = isAlphaTested ? &shadowFragmentShader : nullptr;
         m_ShadowPipelines.push_back(CreateDepthOnlyPipeline(device, shadowVertexShader, fragmentShader, culling, {.slope = -2.0f}));
         m_DepthPrepassPipelines.push_back(CreateDepthOnlyPipeline(device, shadowVertexShader, fragmentShader, culling, {}));
      }
   }

   const Shader entityIdFragmentShader(device, "Model", "PickFragmentMain");
   for (const Culling culling : {Culling::Back, Culling::Front, Culling::None}) {
      m_EntityIdPipelines.push_back(CreateEntityIdPipeline(device, settings.depthFormat, shadowVertexShader, entityIdFragmentShader, culling));
   }

   // The per-view resources are made as frames need them (see AcquireViewResources).
   m_ViewResources.resize(settings.framesInFlight);
   m_EntityIdResources.resize(settings.framesInFlight);
   m_SkyboxSet.SetSampler(SkyboxBindingSampler, m_EnvironmentSampler);
   m_SkyboxSet.SetTexture(SkyboxBindingSkyView, m_Atmosphere.GetSkyViewLut());
   m_SkyboxSet.SetTexture(SkyboxBindingTransmittance, m_Atmosphere.GetTransmittanceLut());
   m_JointMatrixBuffers.resize(settings.framesInFlight);
   m_SkinnedVertexBuffers.resize(settings.framesInFlight);
   m_IsSkinnedVertexBufferUsed.resize(settings.framesInFlight, false);
   m_SkinnedDraws.resize(settings.framesInFlight);

   m_DefaultMaterial.emplace(CreateMaterial(device, m_SingleSamplePipelines.surfaces.front(), s_MaterialSetIndex, GetGltfDefaultMaterial(), {m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_FlatNormalTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_FlatNormalTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture, m_WhiteTexture}, m_MaterialSampler));

   // Every layer of every shadow map is cleared before anything else happens. The main pass
   // has them all bound, including layers no light uses this frame, and D3D12 does not
   // allow a depth texture to be used at all before it has been cleared (or discarded, or
   // copied into): its memory may hold anything, including compression metadata that the
   // hardware would misread. A cleared map holds depth 0, the far plane, which reads as
   // unshadowed. It also leaves every shadow map in the ShaderResource state, so each
   // frame's shadow passes can always transition from there.
   device.RunCommands([&](CommandList& commandList) {
      for (const Texture* texture : {&m_CascadeShadowMap, &m_SpotShadowMaps, &m_PointShadowMaps}) {
         commandList.TransitionTexture(*texture, TextureState::Undefined, TextureState::DepthAttachment);
      }
      ClearDepthLayers(commandList, m_CascadeShadowMap, s_CascadeCount);
      ClearDepthLayers(commandList, m_SpotShadowMaps, s_MaxSpotShadows);
      ClearDepthLayers(commandList, m_PointShadowMaps, 6 * s_MaxPointShadows);
      for (const Texture* texture : {&m_CascadeShadowMap, &m_SpotShadowMaps, &m_PointShadowMaps}) {
         commandList.TransitionTexture(*texture, TextureState::DepthAttachment, TextureState::ShaderResource);
      }
   });
}


SceneRenderer::~SceneRenderer() = default;


void
SceneRenderer::SetShadowMapSize(const uint32_t size) {
   PKZL_CORE_ASSERT(size > 0, "A shadow map needs at least one texel");
   if (size == m_CascadeShadowMap.GetWidth()) {
      return;
   }
   // Frames in flight may still be reading the old map, through the sets changed below.
   m_Device.WaitIdle();
   m_CascadeShadowMap = CreateShadowMapTexture(m_Device, size, s_CascadeCount, false);
   m_Device.RunCommands([&](CommandList& commandList) {
      commandList.TransitionTexture(m_CascadeShadowMap, TextureState::Undefined, TextureState::DepthAttachment);
      ClearDepthLayers(commandList, m_CascadeShadowMap, s_CascadeCount);
      commandList.TransitionTexture(m_CascadeShadowMap, TextureState::DepthAttachment, TextureState::ShaderResource);
   });
   for (std::vector<ViewResources>& frameViews : m_ViewResources) {
      for (ViewResources& view : frameViews) {
         view.frameSet.SetTexture(FrameBindingShadowMap, m_CascadeShadowMap);
      }
   }
}


void
SceneRenderer::SetTextureAnisotropy(const uint32_t anisotropy) {
   PKZL_CORE_ASSERT(anisotropy > 0, "An anisotropy of 1 is the least: ordinary filtering");
   if (anisotropy == m_TextureAnisotropy) {
      return;
   }
   // Frames in flight may still be using the old sampler, through the sets changed below.
   m_Device.WaitIdle();
   m_TextureAnisotropy = anisotropy;
   m_MaterialSampler = CreateMaterialSampler(m_Device, anisotropy);
   m_DefaultMaterial->descriptorSet.SetSampler(MaterialBindingSampler, m_MaterialSampler);
   for (auto& [id, slot] : m_Materials) {
      if (slot.resource) {
         slot.resource->descriptorSet.SetSampler(MaterialBindingSampler, m_MaterialSampler);
      }
   }
}


// One surface pipeline for each kind and culling a draw can need, then the skybox's. With one
// sample there is no alpha to coverage, so its pipelines are left out. The surface pipelines
// share a layout, so descriptor sets made for one work with all of them, whatever their
// sample count.
SceneRenderer::ScenePipelines
SceneRenderer::CreateScenePipelines(GraphicsDevice& device, const Format depthFormat, const uint32_t sampleCount) {
   const Shader vertexShader(device, "Model", "VertexMain");
   const Shader fragmentShader(device, "Model", "FragmentMain");
   const Shader plainFragmentShader(device, "Model", "PlainFragmentMain");
   std::vector<Pipeline> surfaces;
   std::vector<Pipeline> plainSurfaces;
   for (const SurfaceKind kind : {SurfaceKind::Opaque, SurfaceKind::Blended, SurfaceKind::AlphaToCoverage}) {
      if (kind == SurfaceKind::AlphaToCoverage && sampleCount == 1) {
         break;
      }
      for (const Culling culling : {Culling::Back, Culling::Front, Culling::None}) {
         surfaces.push_back(CreatePipeline(device, s_HdrFormat, depthFormat, sampleCount, vertexShader, fragmentShader, kind, culling));
         if (kind != SurfaceKind::AlphaToCoverage) {
            plainSurfaces.push_back(CreatePipeline(device, s_HdrFormat, depthFormat, sampleCount, vertexShader, plainFragmentShader, kind, culling));
         }
      }
   }
   return {
      .surfaces = std::move(surfaces),
      .plainSurfaces = std::move(plainSurfaces),
      .skybox = CreateSkyboxPipeline(device, "FragmentMain", s_HdrFormat, depthFormat, sampleCount),
      .atmosphereSkybox = CreateSkyboxPipeline(device, "AtmosphereFragmentMain", s_HdrFormat, depthFormat, sampleCount),
   };
}


// The multisampled pipelines are made the first time a view asks for their sample count:
// pipelines are slow to create, and most programs only ever use one count.
const SceneRenderer::ScenePipelines&
SceneRenderer::GetScenePipelines(const uint32_t sampleCount) {
   if (sampleCount == 1) {
      return m_SingleSamplePipelines;
   }
   std::optional<ScenePipelines>& pipelines = m_MultisamplePipelines[std::bit_width(sampleCount) - 2];
   if (!pipelines) {
      pipelines.emplace(CreateScenePipelines(m_Device, m_DepthFormat, sampleCount));
   }
   return *pipelines;
}


// Down to a power of two, 8 at most, and no more than the device supports.
uint32_t
SceneRenderer::ChooseSampleCount(const uint32_t requested) const {
   return std::min(std::bit_floor(std::clamp(requested, 1u, 8u)), m_MaxSampleCount);
}


SceneRenderer::TextureSlot&
SceneRenderer::RequestTexture(const AssetId id) {
   const auto [slot, isNew] = m_Textures.try_emplace(id);
   if (isNew) {
      slot->second.asset = m_Assets.Load<TextureAsset>(id);
      m_LoadingTextures.push_back(id);
   }
   return slot->second;
}


SceneRenderer::MaterialSlot&
SceneRenderer::RequestMaterial(const AssetId id) {
   const auto [slot, isNew] = m_Materials.try_emplace(id);
   if (isNew) {
      slot->second.asset = m_Assets.Load<MaterialAsset>(id);
      m_LoadingMaterials.push_back(id);
   }
   return slot->second;
}


SceneRenderer::MeshSlot&
SceneRenderer::RequestMesh(const AssetId id) {
   const auto [slot, isNew] = m_Meshes.try_emplace(id);
   if (isNew) {
      slot->second.asset = m_Assets.Load<MeshAsset>(id);
      m_LoadingMeshes.push_back(id);
   }
   return slot->second;
}


// Environments are not streamed through UploadLoadedAssets: a scene uses one at a time, so
// PrepareEnvironment checks the one it needs each frame instead.
SceneRenderer::EnvironmentSlot&
SceneRenderer::RequestEnvironment(const AssetId id) {
   const auto [slot, isNew] = m_Environments.try_emplace(id);
   if (isNew) {
      slot->second.asset = m_Assets.Load<EnvironmentAsset>(id);
   }
   return slot->second;
}


std::optional<MaterialTextures>
SceneRenderer::FindMaterialTextures(const MaterialAsset& material) {
   bool areTexturesReady = true;
   for (const std::optional<AssetId>& texture : GetMaterialTextureIds(material)) {
      if (texture) {
         const TextureSlot& textureSlot = RequestTexture(*texture);
         areTexturesReady = areTexturesReady && (textureSlot.resource || textureSlot.isFailed);
      }
   }
   if (!areTexturesReady) {
      return std::nullopt;
   }
   // A texture that failed to load or upload is replaced by a placeholder, as a missing one is.
   const auto textureOr = [&](const std::optional<AssetId>& texture, const Texture& placeholder) -> const Texture& {
      if (texture) {
         if (const TextureSlot& textureSlot = m_Textures.at(*texture); textureSlot.resource) {
            return *textureSlot.resource;
         }
      }
      return placeholder;
   };
   // The optional layers' textures are taken from GetMaterialTextureIds, which leaves out those
   // of layers the material does not use.
   const auto ids = GetMaterialTextureIds(material);
   const auto slot = [&ids](const MaterialBinding binding) -> const std::optional<AssetId>& {
      return ids[binding - MaterialBindingBaseColor];
   };
   return MaterialTextures{
      .baseColor = textureOr(material.baseColorTexture, m_WhiteTexture),
      .metalnessRoughness = textureOr(material.metalnessRoughnessTexture, m_WhiteTexture),
      .occlusion = textureOr(material.occlusionTexture, m_WhiteTexture),
      .emissionColor = textureOr(material.emissionColorTexture, m_WhiteTexture),
      .normal = textureOr(material.normalTexture, m_FlatNormalTexture),
      .specularWeight = textureOr(material.specularWeightTexture, m_WhiteTexture),
      .specularColor = textureOr(material.specularColorTexture, m_WhiteTexture),
      .coatWeight = textureOr(slot(MaterialBindingCoatWeight), m_WhiteTexture),
      .coatRoughness = textureOr(slot(MaterialBindingCoatRoughness), m_WhiteTexture),
      .coatNormal = textureOr(slot(MaterialBindingCoatNormal), m_FlatNormalTexture),
      .fuzzColor = textureOr(slot(MaterialBindingFuzzColor), m_WhiteTexture),
      .fuzzRoughness = textureOr(slot(MaterialBindingFuzzRoughness), m_WhiteTexture),
      .specularAnisotropy = textureOr(slot(MaterialBindingSpecularAnisotropy), m_WhiteTexture),
      .thinFilmWeight = textureOr(slot(MaterialBindingThinFilmWeight), m_WhiteTexture),
      .thinFilmThickness = textureOr(slot(MaterialBindingThinFilmThickness), m_WhiteTexture),
      .transmissionWeight = textureOr(slot(MaterialBindingTransmissionWeight), m_WhiteTexture),
      .transmissionThickness = textureOr(slot(MaterialBindingTransmissionThickness), m_WhiteTexture),
   };
}


// Assets go through three stages, each feeding the next: an uploaded mesh requests its
// materials, and a loaded material requests its textures and is created once they are all
// uploaded. A stage only sees what earlier stages requested on an earlier call, so a model
// takes a few frames to appear even when everything is already loaded; LoadAssets simply
// calls this until nothing is waiting.
//
// Uploading blocks until the GPU has the data (GraphicsDevice::RunCommands), so the budget
// is checked between uploads, and one large texture can still exceed it. Copying through a
// staging ring on a transfer queue, without waiting, is the full solution, for when
// streaming large worlds needs it.
bool
SceneRenderer::UploadLoadedAssets(const std::chrono::steady_clock::duration timeBudget) {
   PKZL_PROFILE_FUNCTION();
   const auto start = std::chrono::steady_clock::now();
   bool hasUploaded = false;
   const auto isOverBudget = [&] {
      return hasUploaded && std::chrono::steady_clock::now() - start >= timeBudget;
   };

   // Handles the ids in loading whose assets have finished loading, removing each from
   // loading once it is dealt with. process returns false to leave an id waiting.
   //
   // An asset whose upload fails (its data is not valid, or memory or the descriptor pool has
   // run out) is marked as failed, as one that did not load is, and the rest carry on. A lost
   // device is not the asset's fault, and nothing after it can succeed, so that is passed on.
   const auto processLoaded = [&](const std::string_view type, std::vector<AssetId>& loading, auto& slots, auto&& process) {
      std::erase_if(loading, [&](const AssetId id) {
         if (isOverBudget()) {
            return false;
         }
         auto& slot = slots.at(id);
         if (slot.asset.IsFailed()) {
            // The asset manager has already logged why.
            slot.isFailed = true;
            slot.asset = {};
            return true;
         }
         if (!slot.asset.IsReady()) {
            return false;
         }
         try {
            return process(slot);
         } catch (const DeviceLostError&) {
            throw;
         } catch (const std::exception& e) {
            PKZL_CORE_LOG_ERROR("Failed to upload {} '{}' ({}) to the GPU: {}", type, slot.asset.Get()->name, id, e.what());
            // Nothing has been drawn with the resource, if it was made before the failure, so no
            // frame in flight is using it.
            slot.resource.reset();
            slot.isFailed = true;
            slot.asset = {};
            // Failing takes time too, so it counts towards the budget.
            hasUploaded = true;
            return true;
         }
      });
   };

   processLoaded("mesh", m_LoadingMeshes, m_Meshes, [&](MeshSlot& slot) {
      slot.resource.emplace(UploadMesh(m_Device, *slot.asset.Get()));
      hasUploaded = true;
      for (const GpuSubmesh& submesh : slot.resource->submeshes) {
         if (submesh.material) {
            RequestMaterial(*submesh.material);
         }
      }
      slot.asset = {};
      return true;
   });

   processLoaded("material", m_LoadingMaterials, m_Materials, [&](MaterialSlot& slot) {
      const MaterialAsset& material = *slot.asset.Get();
      const std::optional<MaterialTextures> textures = FindMaterialTextures(material);
      if (!textures) {
         return false;
      }
      slot.resource.emplace(CreateMaterial(m_Device, m_SingleSamplePipelines.surfaces.front(), s_MaterialSetIndex, material, *textures, m_MaterialSampler));
      slot.asset = {};
      hasUploaded = true;
      return true;
   });

   processLoaded("texture", m_LoadingTextures, m_Textures, [&](TextureSlot& slot) {
      slot.resource.emplace(UploadTexture(m_Device, *slot.asset.Get()));
      slot.asset = {};
      hasUploaded = true;
      return true;
   });

   return !m_LoadingMeshes.empty() || !m_LoadingMaterials.empty() || !m_LoadingTextures.empty();
}


void
SceneRenderer::RequestAssets(const Scene& scene) {
   // Materials are requested by the meshes that use them once those are uploaded, but an
   // instance's overrides are not part of its mesh, so they are requested here.
   scene.Each<const MeshInstance>([&](Entity, const MeshInstance& instance) {
      if (!instance.Mesh.IsNull()) {
         RequestMesh(instance.Mesh);
      }
      for (const MaterialOverride& material : instance.Materials) {
         if (!material.Material.IsNull()) {
            RequestMaterial(material.Material);
         }
      }
   });

   // The sky light's panorama is only loaded; the next Render prepares it, which is GPU work
   // that a frame would do anyway.
   scene.Each<const SkyLight>([&](Entity, const SkyLight& skyLight) {
      if (!skyLight.Panorama.IsNull()) {
         RequestEnvironment(skyLight.Panorama);
      }
   });
}


void
SceneRenderer::RequestMaterials(const std::span<const AssetId> materials) {
   for (const AssetId id : materials) {
      RequestMaterial(id);
   }
}


bool
SceneRenderer::ContinueLoadingAssets(const std::chrono::steady_clock::duration timeBudget) {
   const bool isUploadWaiting = UploadLoadedAssets(timeBudget);
   // An environment's slot holds its asset only until it is prepared or has failed.
   const bool isEnvironmentLoading = std::ranges::any_of(m_Environments, [](const auto& entry) {
      const AssetHandle<EnvironmentAsset>& asset = entry.second.asset;
      return !asset.IsNull() && !asset.IsReady() && !asset.IsFailed();
   });
   return isUploadWaiting || isEnvironmentLoading;
}


void
SceneRenderer::LoadAssets(const Scene& scene) {
   RequestAssets(scene);

   scene.Each<const SkyLight>([&](Entity, const SkyLight& skyLight) {
      if (!skyLight.Panorama.IsNull()) {
         // Once prepared (or failed), the slot lets go of the asset, which leaves nothing to
         // wait for: this is called every frame by panels that want their scene complete.
         EnvironmentSlot& slot = RequestEnvironment(skyLight.Panorama);
         if (slot.resource || slot.isFailed) {
            return;
         }
         try {
            slot.asset.Wait();
         } catch (const std::exception&) {
            // Logged by the asset manager. Render falls back to the simple sky.
         }
      }
   });

   // Waits for each stage's loads on the asset manager's threads, then uploads them, which
   // requests the next stage's assets, until nothing is left.
   const auto waitFor = [](const std::vector<AssetId>& loading, const auto& slots) {
      for (const AssetId id : loading) {
         try {
            slots.at(id).asset.Wait();
         } catch (const std::exception&) {
            // A failed load is dealt with, and was logged, like any other.
         }
      }
   };
   do {
      waitFor(m_LoadingMeshes, m_Meshes);
      waitFor(m_LoadingMaterials, m_Materials);
      waitFor(m_LoadingTextures, m_Textures);
   } while (UploadLoadedAssets(std::chrono::steady_clock::duration::max()));
}


void
SceneRenderer::InvalidateAssets(const std::span<const AssetId> ids) {
   m_Device.WaitIdle();
   const auto forget = [](auto& slots, std::vector<AssetId>& loading, const AssetId id) {
      if (slots.erase(id) > 0) {
         std::erase(loading, id);
      }
   };
   for (const AssetId id : ids) {
      m_Skeletons.erase(id);
      forget(m_Meshes, m_LoadingMeshes, id);
      forget(m_Materials, m_LoadingMaterials, id);
      forget(m_Textures, m_LoadingTextures, id);
      if (const auto environment = m_Environments.find(id); environment != m_Environments.end()) {
         if (environment->second.resource && &*environment->second.resource == m_BoundEnvironment) {
            m_BoundEnvironment = nullptr;
         }
         m_Environments.erase(environment);
      }
   }
   // A material's descriptor set points at its textures, so materials using a forgotten
   // texture are forgotten too, to be rebuilt with the new texture.
   std::erase_if(m_Materials, [&](const auto& entry) {
      const MaterialSlot& slot = entry.second;
      return slot.resource && std::ranges::any_of(slot.resource->textures, [&](const AssetId texture) {
                return !m_Textures.contains(texture);
             });
   });
}


void
SceneRenderer::ReplaceMaterial(const AssetId id, const MaterialAsset& material) {
   const auto slot = m_Materials.find(id);
   if (slot == m_Materials.end()) {
      // Not drawn yet: it is loaded through the asset manager when it is.
      return;
   }
   if (!slot->second.resource) {
      // Still loading the version before the edit, or failed to: start again.
      m_Materials.erase(slot);
      std::erase(m_LoadingMaterials, id);
      return;
   }
   const std::optional<MaterialTextures> textures = FindMaterialTextures(material);
   if (!textures) {
      // A texture it now names is loading: wait for it, as any material loading does.
      m_Device.WaitIdle();
      m_Materials.erase(slot);
      return;
   }
   m_Device.WaitIdle();
   UpdateMaterial(m_Device, *slot->second.resource, material, *textures, m_MaterialSampler);
}


void
SceneRenderer::ReleaseAssets() {
   m_Device.WaitIdle();
   m_Meshes.clear();
   m_Materials.clear();
   m_Textures.clear();
   m_Environments.clear();
   m_Skeletons.clear();
   const bool isBoundToSky = m_Sky && m_BoundEnvironment == &*m_Sky;
   const bool isBoundToAtmosphere = m_AtmosphereEnvironment && m_BoundEnvironment == &*m_AtmosphereEnvironment;
   if (m_BoundEnvironment != nullptr && !isBoundToSky && !isBoundToAtmosphere) {
      m_BoundEnvironment = nullptr;
   }
   m_LoadingMeshes.clear();
   m_LoadingMaterials.clear();
   m_LoadingTextures.clear();
}


namespace {

// The material an instance draws a submesh with, before falling back to the default: its
// override, or the mesh's own, or nothing if it has neither.
std::optional<AssetId>
FindSubmeshMaterial(const MeshInstance& instance, const std::size_t index, const GpuSubmesh& submesh) {
   if (const std::optional<AssetId> material = FindMaterialOverride(instance, index)) {
      return material;
   }
   return submesh.material;
}

}


const GpuMesh*
SceneRenderer::FindDrawableMesh(const MeshInstance& instance) {
   const MeshSlot& slot = RequestMesh(instance.Mesh);
   if (!slot.resource) {
      return nullptr;
   }
   // Drawn only once every material is ready (or has failed, and is replaced by the
   // default), so that a model does not first appear in the wrong colours.
   for (std::size_t i = 0; i < slot.resource->submeshes.size(); ++i) {
      if (const std::optional<AssetId> id = FindSubmeshMaterial(instance, i, slot.resource->submeshes[i])) {
         const MaterialSlot& material = RequestMaterial(*id);
         if (!material.resource && !material.isFailed) {
            return nullptr;
         }
      }
   }
   return &*slot.resource;
}


const GpuMaterial&
SceneRenderer::GetSubmeshMaterial(const MeshInstance& instance, const std::size_t index, const GpuSubmesh& submesh) const {
   if (const std::optional<AssetId> id = FindSubmeshMaterial(instance, index, submesh)) {
      if (const MaterialSlot& slot = m_Materials.at(*id); slot.resource) {
         return *slot.resource;
      }
   }
   return *m_DefaultMaterial;
}


// Preparing maps takes a few milliseconds of GPU time (see EnvironmentMaps), so it is done
// only when the environment changes: once per panorama, kept until the assets are released,
// and for the sky, whenever its colors are edited. Turning or brightening an environment
// costs nothing here, since Render applies both as it draws.
//
// A panorama still loading, or one that failed to load or be prepared, is replaced by the sky, so
// the scene is always lit by something. As in UploadLoadedAssets, a lost device is passed on.
const EnvironmentMaps&
SceneRenderer::PrepareEnvironment(const SkyLight& skyLight) {
   PKZL_PROFILE_FUNCTION();
   if (skyLight.Panorama.IsNull() && skyLight.Type == SkyType::Atmosphere) {
      if (!m_AtmosphereEnvironment) {
         m_AtmosphereEnvironment.emplace(m_Device, m_Atmosphere);
      }
      return *m_AtmosphereEnvironment;
   }
   if (!skyLight.Panorama.IsNull()) {
      EnvironmentSlot& slot = RequestEnvironment(skyLight.Panorama);
      if (!slot.resource && !slot.isFailed) {
         if (slot.asset.IsFailed()) {
            // The asset manager has already logged why.
            slot.isFailed = true;
            slot.asset = {};
         } else if (slot.asset.IsReady()) {
            try {
               slot.resource.emplace(m_Device, slot.asset.Get()->panorama);
            } catch (const DeviceLostError&) {
               throw;
            } catch (const std::exception& e) {
               PKZL_CORE_LOG_ERROR("Failed to upload environment '{}' ({}) to the GPU: {}", slot.asset.Get()->name, skyLight.Panorama, e.what());
               slot.isFailed = true;
            }
            slot.asset = {};
         }
      }
      if (slot.resource) {
         return *slot.resource;
      }
   }

   if (!m_Sky || skyLight.SkyColor != m_SkyColor || skyLight.GroundColor != m_GroundColor) {
      // The old sky's textures may be bound and in use by frames in flight.
      if (m_Sky) {
         m_Device.WaitIdle();
         if (m_BoundEnvironment == &*m_Sky) {
            m_BoundEnvironment = nullptr;
         }
         m_Sky.reset();
      }
      m_Sky.emplace(m_Device, skyLight.SkyColor, skyLight.GroundColor);
      m_SkyColor = skyLight.SkyColor;
      m_GroundColor = skyLight.GroundColor;
   }
   return *m_Sky;
}


void
SceneRenderer::BindEnvironment(const EnvironmentMaps& maps) {
   if (&maps == m_BoundEnvironment) {
      return;
   }
   // Descriptor sets must not be changed while the GPU may still be reading them. Switching
   // environments is rare (a panorama finishing loading, another being chosen), so waiting
   // is simpler than keeping a set per environment.
   m_Device.WaitIdle();
   for (std::vector<ViewResources>& frameViews : m_ViewResources) {
      for (ViewResources& view : frameViews) {
         view.frameSet.SetTexture(FrameBindingIrradiance, maps.GetIrradianceCube());
         view.frameSet.SetTexture(FrameBindingSpecular, maps.GetSpecularCube());
         view.frameSet.SetTexture(FrameBindingBrdfLookupTable, maps.GetBrdfLookupTable());
      }
   }
   m_SkyboxSet.SetTexture(SkyboxBindingEnvironment, maps.GetEnvironmentCube());
   m_BoundEnvironment = &maps;
}


std::optional<BoundingBox>
SceneRenderer::ComputeBounds(const Scene& scene) const {
   std::optional<BoundingBox> bounds;
   scene.Each<const MeshInstance>([&](const Entity entity, const MeshInstance&) {
      if (const std::optional<BoundingBox> meshBounds = ComputeBounds(scene, entity)) {
         GrowBounds(bounds, *meshBounds);
      }
   });
   return bounds;
}


std::optional<BoundingBox>
SceneRenderer::ComputeBounds(const Scene& scene, const Entity entity) const {
   const MeshInstance* instance = scene.TryGet<MeshInstance>(entity);
   if (instance == nullptr) {
      return std::nullopt;
   }
   const auto slot = m_Meshes.find(instance->Mesh);
   if (slot == m_Meshes.end() || !slot->second.resource) {
      return std::nullopt;
   }
   const GpuMesh& mesh = *slot->second.resource;

   // A skinned mesh is where its skeleton's pose puts it.
   if (mesh.skin) {
      const auto [poseEntity, pose] = FindSkeletonPose(scene, entity, mesh.skin->skeleton);
      if (pose == nullptr || !CanPose(*mesh.skin, pose->ModelPose)) {
         return std::nullopt;
      }
      const rtm::matrix3x4f& poseWorld = scene.Get<WorldTransform>(poseEntity).Matrix;
      if (IsFlattening(rtm::scalar_cast(rtm::matrix_determinant(GetLinearPart(poseWorld))))) {
         return std::nullopt;
      }
      const std::optional<BoundingBox> skinnedBounds = ComputeSkinnedBounds(*mesh.skin, pose->ModelPose);
      return skinnedBounds ? std::optional(TransformBounds(*skinnedBounds, poseWorld)) : std::nullopt;
   }

   const rtm::matrix3x4f& world = scene.Get<WorldTransform>(entity).Matrix;
   if (IsFlattening(rtm::scalar_cast(rtm::matrix_determinant(GetLinearPart(world))))) {
      return std::nullopt;
   }
   std::optional<BoundingBox> bounds;
   for (const GpuSubmesh& submesh : mesh.submeshes) {
      GrowBounds(bounds, TransformBounds(submesh.bounds, world));
   }
   return bounds;
}


void
SceneRenderer::SkinMeshes(const Scene& scene, CommandList& commandList) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "Skinning");
   const uint32_t inFlightIndex = m_InFlightIndex;
   std::unordered_map<uint32_t, SkinnedDraw>& skinnedDraws = m_SkinnedDraws[inFlightIndex];
   skinnedDraws.clear();

   // Each instance's joint matrices (inverse bind x the joint's transform in the pose, which
   // together take the mesh's space to the skeleton's model space) go one after another into one
   // buffer, and its skinned vertices likewise into another, so that every instance is
   // skinned with one set of bindings.
   struct SkinningDispatch {
      const GpuMesh* mesh = nullptr;
      SkinningConstants constants;
   };
   std::vector<SkinningDispatch> dispatches;
   std::vector<JointMatrix> jointMatrices;
   uint32_t skinnedVertexCount = 0;
   scene.Each<const MeshInstance>([&](const Entity entity, const MeshInstance& instance) {
      if (instance.Mesh.IsNull()) {
         return;
      }
      const GpuMesh* mesh = FindDrawableMesh(instance);
      if (mesh == nullptr || !mesh->skin) {
         return;
      }
      const GpuSkin& skin = *mesh->skin;
      const auto [poseEntity, skeletonPose] = FindSkeletonPose(scene, entity, skin.skeleton);
      if (skeletonPose == nullptr) {
         return;
      }
      const std::span<const rtm::vqvf> pose = skeletonPose->ModelPose;
      if (!CanPose(skin, pose)) {
         if (!m_HasWarnedAboutSkinJoints) {
            PKZL_LOG_WARN("A skinned mesh refers to joints its skeleton does not have, so it is not drawn");
            m_HasWarnedAboutSkinJoints = true;
         }
         return;
      }
      const std::optional<BoundingBox> skinnedBounds = ComputeSkinnedBounds(skin, pose);
      if (!skinnedBounds) {
         return;
      }

      const uint32_t firstJoint = static_cast<uint32_t>(jointMatrices.size());
      for (std::size_t i = 0; i < skin.joints.size(); ++i) {
         jointMatrices.push_back(ToJointMatrix(rtm::matrix_mul(skin.inverseBindMatrices[i], rtm::matrix_from_vqv(pose[skin.joints[i]]))));
      }
      skinnedDraws[entity.GetHandle()] = {
         .firstVertex = skinnedVertexCount,
         .world = scene.Get<WorldTransform>(poseEntity).Matrix,
         .bounds = *skinnedBounds,
      };
      dispatches.push_back({.mesh = mesh, .constants = {.vertexCount = skin.vertexCount, .firstJoint = firstJoint, .firstSkinnedVertex = skinnedVertexCount}});
      skinnedVertexCount += skin.vertexCount;
   });
   if (dispatches.empty()) {
      return;
   }

   std::optional<Buffer>& jointBuffer = m_JointMatrixBuffers[inFlightIndex];
   ReserveBuffer(m_Device, jointBuffer, jointMatrices.size() * sizeof(JointMatrix), {.usage = BufferUsage::ShaderResource, .structureStride = sizeof(JointMatrix), .isHostWritable = true});
   jointBuffer->Write(std::as_bytes(std::span(jointMatrices)));

   // The skinned vertex buffer was last read as vertices by this frame slot's previous
   // frame, which the GPU has finished, but a barrier is still needed to order the writes
   // after those reads. A new buffer has nothing to wait for.
   std::optional<Buffer>& skinnedBuffer = m_SkinnedVertexBuffers[inFlightIndex];
   if (ReserveBuffer(m_Device, skinnedBuffer, static_cast<uint64_t>(skinnedVertexCount) * sizeof(MeshVertex), {.usage = BufferUsage::Vertex | BufferUsage::Storage, .structureStride = sizeof(MeshVertex)})) {
      m_IsSkinnedVertexBufferUsed[inFlightIndex] = false;
   }
   commandList.TransitionBuffer(*skinnedBuffer, m_IsSkinnedVertexBufferUsed[inFlightIndex] ? BufferState::VertexBuffer : BufferState::Undefined, BufferState::Storage);

   commandList.BindPipeline(m_SkinningPipeline);
   commandList.SetRootDescriptor(SkinningBindingJointMatrices, *jointBuffer);
   commandList.SetRootDescriptor(SkinningBindingSkinnedVertices, *skinnedBuffer);
   // Each dispatch writes a range of its own, so strictly they need no barriers between them.
   // But the skinned buffer is bound whole, so Vulkan's synchronization validation cannot
   // see that the ranges are disjoint, and reports each dispatch after the first as a
   // write-after-write hazard (which NRI's validation treats as fatal). A storage-to-storage
   // barrier between dispatches satisfies it, at the cost of letting one mesh's skinning
   // overlap the next's no longer. Skinning every instance in one dispatch would remove both.
   bool isFirstDispatch = true;
   for (const SkinningDispatch& dispatch : dispatches) {
      if (!isFirstDispatch) {
         commandList.TransitionBuffer(*skinnedBuffer, BufferState::Storage, BufferState::Storage);
      }
      isFirstDispatch = false;
      commandList.SetRootDescriptor(SkinningBindingVertices, dispatch.mesh->vertexBuffer);
      commandList.SetRootDescriptor(SkinningBindingSkinVertices, dispatch.mesh->skin->vertexBuffer);
      commandList.PushConstants(dispatch.constants);
      commandList.Dispatch((dispatch.constants.vertexCount + s_SkinningGroupSize - 1) / s_SkinningGroupSize);
   }

   commandList.TransitionBuffer(*skinnedBuffer, BufferState::Storage, BufferState::VertexBuffer);
   m_IsSkinnedVertexBufferUsed[inFlightIndex] = true;
}


std::optional<BoundingBox>
SceneRenderer::GatherDraws(const Scene& scene, const rtm::vector4f& eye) {
   PKZL_PROFILE_FUNCTION();
   const uint32_t inFlightIndex = m_InFlightIndex;
   m_OpaqueItems.clear();
   m_TransparentItems.clear();
   std::optional<BoundingBox> bounds;
   const std::unordered_map<uint32_t, SkinnedDraw>& skinnedDraws = m_SkinnedDraws[inFlightIndex];

   scene.Each<const MeshInstance, const WorldTransform>([&](const Entity entity, const MeshInstance& instance, const WorldTransform& worldTransform) {
      // No mesh, or one that is still loading.
      if (instance.Mesh.IsNull()) {
         return;
      }
      const GpuMesh* mesh = FindDrawableMesh(instance);
      if (mesh == nullptr) {
         return;
      }

      // A skinned mesh is drawn from the frame's skinned vertices, which are in its
      // skeleton's model space, if it was skinned this frame. Its own transform plays no
      // part: its joints place every vertex.
      const SkinnedDraw* skinned = nullptr;
      if (mesh->skin) {
         const auto found = skinnedDraws.find(entity.GetHandle());
         if (found == skinnedDraws.end()) {
            return;
         }
         skinned = &found->second;
      }
      const rtm::matrix3x4f& world = skinned != nullptr ? skinned->world : worldTransform.Matrix;

      // A mirror image reverses the winding of every triangle, so front faces appear
      // clockwise on screen and the culling must be swapped.
      const rtm::matrix3x3f linear = GetLinearPart(world);
      const float determinant = rtm::scalar_cast(rtm::matrix_determinant(linear));
      if (IsFlattening(determinant)) {
         return;
      }

      // Normals must be transformed by the inverse transpose of the linear part, which
      // equals the linear part itself only for rotations and uniform scales.
      const rtm::matrix3x3f normalMatrix = rtm::matrix_transpose(rtm::matrix_inverse(linear));

      const float scale = std::max({rtm::vector_length3(linear.x_axis), rtm::vector_length3(linear.y_axis), rtm::vector_length3(linear.z_axis)});
      const bool isMirrored = determinant < 0.0f;
      const DrawConstants constants = {
         .model = ToFloat4x4(rtm::matrix_cast(world)),
         .normalMatrix = ToFloat3x4(normalMatrix),
         .isMirrored = isMirrored ? 1u : 0u,
         .entityId = entity.GetHandle() + 1,
      };

      // A skinned mesh's submeshes all take its bounds, which are known only as a whole.
      for (std::size_t i = 0; i < mesh->submeshes.size(); ++i) {
         const GpuSubmesh& submesh = mesh->submeshes[i];
         const BoundingBox submeshBounds = TransformBounds(skinned != nullptr ? skinned->bounds : submesh.bounds, world);
         GrowBounds(bounds, submeshBounds);
         const GpuMaterial& material = GetSubmeshMaterial(instance, i, submesh);
         const bool isTransparent = material.isBlended || material.isTransmissive;
         std::vector<DrawItem>& items = isTransparent ? m_TransparentItems : m_OpaqueItems;
         DrawConstants itemConstants = constants;
         itemConstants.isTransparent = isTransparent ? 1u : 0u;
         DrawItem& item = items.emplace_back(DrawItem{
            .constants = itemConstants,
            .mesh = mesh,
            .vertexBuffer = skinned != nullptr ? &*m_SkinnedVertexBuffers[inFlightIndex] : &mesh->vertexBuffer,
            .firstVertex = skinned != nullptr ? skinned->firstVertex : 0,
            .submesh = &submesh,
            .material = &material,
            .isMirrored = isMirrored,
            .radius = 0.5f * rtm::vector_length3(rtm::vector_sub(submeshBounds.max, submeshBounds.min)),
            .scale = scale,
         });
         rtm::vector_store3(rtm::vector_mul(rtm::vector_sub(submeshBounds.max, submeshBounds.min), 0.5f), item.halfExtent.data());
         rtm::vector_store3(rtm::vector_mul(rtm::vector_add(submeshBounds.min, submeshBounds.max), 0.5f), item.center.data());
      }
   });

   // Opaque draws are sorted by pipeline (cut-outs have their own), mesh and material, so that each is bound as few
   // times as possible; the depth buffer takes care of visibility. Meshes and materials are
   // grouped by address, which serves as well as any other order for grouping. This is the order
   // the depth-only passes use; the main pass has its own (see SortVisibleOpaqueItems).
   std::ranges::sort(m_OpaqueItems, [&](const DrawItem& a, const DrawItem& b) {
      const auto key = [&](const DrawItem& item) {
         return std::tuple(item.material->isAlphaTested, item.material->isDoubleSided, item.isMirrored, item.mesh, item.material);
      };
      return key(a) < key(b);
   });

   // "Over" blending is order dependent: each blended surface must be drawn after everything
   // behind it. Transmissive surfaces are sorted with them, so that one in front of a blended
   // surface covers it, and one behind is covered. Sorting whole submeshes by their centres is the usual approximation; it
   // fails where blended surfaces intersect or enclose each other.
   std::ranges::sort(m_TransparentItems, [&](const DrawItem& a, const DrawItem& b) {
      return rtm::vector_distance3(a.GetCenter(), eye) > rtm::vector_distance3(b.GetCenter(), eye);
   });

   return bounds;
}


void
SceneRenderer::SortVisibleOpaqueItems(const Frustum& frustum, const rtm::vector4f& eye) {
   m_VisibleOpaqueItems.clear();
   for (const DrawItem& item : m_OpaqueItems) {
      const rtm::vector4f center = item.GetCenter();
      if (IsSphereInFrustum(frustum, center, item.radius)) {
         m_VisibleOpaqueItems.push_back({.item = &item, .distance = rtm::vector_distance3(center, eye)});
      }
   }
   std::ranges::sort(m_VisibleOpaqueItems, [](const VisibleItem& a, const VisibleItem& b) {
      const auto key = [](const VisibleItem& visible) {
         const DrawItem& item = *visible.item;
         return std::tuple(item.material->isAlphaTested, !item.material->isPlain, item.material->isDoubleSided, item.isMirrored, visible.distance);
      };
      return key(a) < key(b);
   });
}


template<typename IsVisible, typename ChooseLod>
void
SceneRenderer::DrawDepthOnly(CommandList& commandList, const std::span<const Pipeline> pipelines, const RenderTarget& target, const DescriptorSet& passSet, const bool isViewMirrored, const IsVisible& isVisible, const ChooseLod& chooseLod) const {
   commandList.BeginRendering({.depthTarget = &target, .clearDepth = 0.0f});
   const Pipeline* boundPipeline = nullptr;
   const GpuMesh* boundMesh = nullptr;
   const GpuMaterial* boundMaterial = nullptr;
   for (const DrawItem& item : m_OpaqueItems) {
      if (!isVisible(item)) {
         continue;
      }
      const GpuMaterial& material = *item.material;
      // Through a mirroring view (a cube face) every triangle's winding is reversed, so the
      // culled side swaps, as it does for mirrored entities.
      const Culling culling = material.isDoubleSided ? Culling::None : (item.isMirrored != isViewMirrored ? Culling::Front : Culling::Back);
      const Pipeline& pipeline = pipelines[(material.isAlphaTested ? s_CullingCount : 0) + static_cast<std::size_t>(culling)];
      if (&pipeline != boundPipeline) {
         commandList.BindPipeline(pipeline);
         commandList.BindDescriptorSet(s_FrameSetIndex, passSet);
         boundPipeline = &pipeline;
         boundMesh = nullptr;
         boundMaterial = nullptr;
      }
      if (boundMesh != item.mesh) {
         commandList.BindVertexBuffer(*item.vertexBuffer);
         commandList.BindIndexBuffer(item.mesh->indexBuffer, IndexType::UInt32);
         boundMesh = item.mesh;
      }
      // Only alpha-tested materials read their material set here.
      if (material.isAlphaTested && boundMaterial != item.material) {
         commandList.BindDescriptorSet(s_MaterialSetIndex, material.descriptorSet);
         boundMaterial = item.material;
      }
      commandList.PushConstants(item.constants);
      const MeshLod range = chooseLod(item);
      commandList.DrawIndexed(range.indexCount, 1, range.firstIndex, static_cast<int32_t>(item.submesh->baseVertex + item.firstVertex));
   }
   commandList.EndRendering();
}


SceneRenderer::ViewResources&
SceneRenderer::AcquireViewResources() {
   std::vector<ViewResources>& frameViews = m_ViewResources[m_InFlightIndex];
   if (m_ViewCount == frameViews.size()) {
      ViewResources view = {
         .frameConstants = Buffer(m_Device, BufferSettings{.size = sizeof(FrameConstants), .usage = BufferUsage::Constant, .isHostWritable = true}),
         .frameSet = DescriptorSet(m_Device, m_SingleSamplePipelines.surfaces.front(), s_FrameSetIndex),
         .depthPrepassConstants = Buffer(m_Device, BufferSettings{.size = sizeof(ShadowPassConstants), .usage = BufferUsage::Constant, .isHostWritable = true}),
         .depthPrepassSet = DescriptorSet(m_Device, m_DepthPrepassPipelines.front(), s_FrameSetIndex),
         .toneMapSet = DescriptorSet(m_Device, m_ToneMapPipeline, 0),
         .gtaoHorizonSearchSet = DescriptorSet(m_Device, m_GtaoHorizonSearchPipeline, 0),
         .gtaoDenoiseSet = DescriptorSet(m_Device, m_GtaoDenoisePipeline, 0),
         .gtaoUpsampleSet = DescriptorSet(m_Device, m_GtaoUpsamplePipeline, 0),
         .exposureHistogram = Texture(m_Device, TextureSettings{.width = ExposureHistogramBinCount, .height = 1, .format = Format::R32Uint, .usage = TextureUsage::Storage}),
         .exposureHistogramSet = DescriptorSet(m_Device, m_ExposureHistogramPipeline, 0),
      };
      view.exposureHistogramSet.SetStorageTexture(ExposureHistogramBindingHistogram, view.exposureHistogram, 0);
      view.frameSet.SetConstantBuffer(FrameBindingConstants, view.frameConstants);
      view.frameSet.SetTexture(FrameBindingShadowMap, m_CascadeShadowMap);
      view.frameSet.SetTexture(FrameBindingSpotShadowMaps, m_SpotShadowMaps);
      view.frameSet.SetTexture(FrameBindingPointShadowMaps, m_PointShadowMaps);
      view.frameSet.SetSampler(FrameBindingSampler, m_EnvironmentSampler);
      view.frameSet.SetSampler(FrameBindingShadowSampler, m_ShadowSampler);
      // BeginFrame has bound an environment by now. Later changes reach this set through
      // BindEnvironment, like every other view's.
      if (m_BoundEnvironment != nullptr) {
         view.frameSet.SetTexture(FrameBindingIrradiance, m_BoundEnvironment->GetIrradianceCube());
         view.frameSet.SetTexture(FrameBindingSpecular, m_BoundEnvironment->GetSpecularCube());
         view.frameSet.SetTexture(FrameBindingBrdfLookupTable, m_BoundEnvironment->GetBrdfLookupTable());
      }
      // The depth prepass uses the shadow passes' layout, with the camera's view-projection.
      view.depthPrepassSet.SetConstantBuffer(0, view.depthPrepassConstants);
      for (uint32_t pass = 0; pass < s_MaxShadowPasses; ++pass) {
         const Buffer& passBuffer = view.shadowPassBuffers.emplace_back(m_Device, BufferSettings{.size = sizeof(ShadowPassConstants), .usage = BufferUsage::Constant, .isHostWritable = true});
         view.shadowPassSets.emplace_back(m_Device, m_ShadowPipelines.front(), s_FrameSetIndex).SetConstantBuffer(0, passBuffer);
      }
      // The textures come later, from PrepareViewTargets, once the target's size is known.
      for (uint32_t mip = 0; mip < s_MaxBloomMipCount; ++mip) {
         view.bloomDownsampleSets.emplace_back(m_Device, m_BloomDownsamplePipeline, 0).SetSampler(BloomBindingSampler, m_BloomSampler);
         if (mip + 1 < s_MaxBloomMipCount) {
            view.bloomUpsampleSets.emplace_back(m_Device, m_BloomUpsamplePipeline, 0).SetSampler(BloomBindingSampler, m_BloomSampler);
         }
      }
      // Level 0 of the scene colour chain is copied, not downsampled, so it needs no set.
      for (uint32_t mip = 1; mip < s_MaxSceneColorMipCount; ++mip) {
         view.sceneColorDownsampleSets.emplace_back(m_Device, m_BloomDownsamplePipeline, 0).SetSampler(BloomBindingSampler, m_BloomSampler);
      }
      view.frameSet.SetSampler(FrameBindingSceneColorSampler, m_SceneColorSampler);
      view.toneMapSet.SetSampler(ToneMapBindingSampler, m_BloomSampler);
      for (uint32_t mip = 0; mip < s_MaxViewDepthMipCount; ++mip) {
         view.gtaoDepthSets.emplace_back(m_Device, mip == 0 ? m_GtaoLinearizeDepthPipeline : m_GtaoDownsampleDepthPipeline, 0);
      }
      view.gtaoHorizonSearchSet.SetSampler(GtaoBindingSampler, m_PointSampler);
      frameViews.push_back(std::move(view));
   }
   return frameViews[m_ViewCount++];
}


SceneRenderer::EntityIdResources&
SceneRenderer::AcquireEntityIdResources() {
   std::vector<EntityIdResources>& frameResources = m_EntityIdResources[m_InFlightIndex];
   if (m_EntityIdPassCount == frameResources.size()) {
      EntityIdResources resources = {
         .constants = Buffer(m_Device, BufferSettings{.size = sizeof(ShadowPassConstants), .usage = BufferUsage::Constant, .isHostWritable = true}),
         .set = DescriptorSet(m_Device, m_EntityIdPipelines.front(), s_FrameSetIndex),
      };
      resources.set.SetConstantBuffer(0, resources.constants);
      frameResources.push_back(std::move(resources));
   }
   return frameResources[m_EntityIdPassCount++];
}


void
SceneRenderer::BeginFrame(const Scene& scene, CommandList& commandList, const uint32_t inFlightIndex) {
   PKZL_PROFILE_FUNCTION();
   PKZL_CORE_ASSERT(inFlightIndex < m_ViewResources.size(), "inFlightIndex is beyond the frames in flight the renderer was made for");
   m_InFlightIndex = inFlightIndex;
   m_ViewCount = 0;
   m_EntityIdPassCount = 0;
   m_HasBegunFrame = true;

   // Assets that have finished loading since the last frame are uploaded first, so that
   // they are drawn this frame.
   UploadLoadedAssets(s_UploadTimeBudget);

   // The scene's environment: the first SkyLight found, or the defaults if there is none.
   // Several is a mistake (a scene has one sky), reported once; which one is used then
   // depends on the order the scene stores them in.
   static const SkyLight s_DefaultSkyLight;
   const SkyLight* skyLight = &s_DefaultSkyLight;
   m_WorldToEnvironment = rtm::matrix_identity();
   std::size_t skyLightCount = 0;
   scene.Each<const SkyLight, const WorldTransform>([&](Entity, const SkyLight& sceneSkyLight, const WorldTransform& world) {
      if (skyLightCount++ == 0) {
         skyLight = &sceneSkyLight;
         m_WorldToEnvironment = ComputeWorldToEnvironment(world.Matrix);
      }
   });
   if (skyLightCount > 1 && !m_HasWarnedAboutSkyLightCount) {
      PKZL_LOG_WARN("The scene has {} entities with a SkyLight. Only one is used.", skyLightCount);
      m_HasWarnedAboutSkyLightCount = true;
   }
   m_IsAtmosphere = skyLight->Panorama.IsNull() && skyLight->Type == SkyType::Atmosphere;
   m_EnvironmentIntensity = skyLight->Intensity;
   m_IsBackgroundVisible = skyLight->IsBackgroundVisible;
   if (m_IsAtmosphere) {
      // The atmosphere's maps are in cd/m^2 and world space already: it is lit by its sun, and
      // turns with it rather than with its entity.
      m_EnvironmentIntensity = 1.0f;
      m_WorldToEnvironment = rtm::matrix_identity();
   }
   BindEnvironment(PrepareEnvironment(*skyLight));

   // The atmosphere's sky depends on the sun, which may move at any time. Its tables, and the
   // environment maps made from them, are made again whenever it has (see Atmosphere), before any
   // view reads them.
   if (m_IsAtmosphere) {
      const Sun sun = FindSun(scene);
      m_SunDirection = sun.direction;
      m_SunIlluminance = sun.illuminance;
      m_SunEntity = sun.entity;
      const AtmosphereSettings settings = {.groundAlbedo = skyLight->GroundColor, .airDensity = skyLight->AirDensity, .haze = skyLight->Haze};
      if (m_Atmosphere.Update(commandList, settings, m_SunDirection, m_SunIlluminance)) {
         m_AtmosphereEnvironment->Update(commandList, m_SunDirection);
      }
      m_SunTransmittance = ComputeSunTransmittance(settings, m_SunDirection);
   }

   // Skinned meshes, since every view's passes read their vertices.
   SkinMeshes(scene, commandList);
}


void
SceneRenderer::Render(const Scene& scene, const SceneView& view, Frame& frame) {
   PKZL_CORE_ASSERT(frame.depthBuffer, "SceneRenderer needs a swap chain with a depth buffer");
   PKZL_CORE_ASSERT(frame.inFlightIndex == m_InFlightIndex, "Render needs the frame BeginFrame started");
   Render(scene, view, frame.commandList, frame.backBuffer, *frame.depthBuffer);
}


void
SceneRenderer::Render(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget) {
   PKZL_PROFILE_FUNCTION();
   PKZL_CORE_ASSERT(m_HasBegunFrame && m_BoundEnvironment != nullptr, "Call BeginFrame before Render");
   ViewResources& resources = AcquireViewResources();
   const EnvironmentMaps& environmentMaps = *m_BoundEnvironment;
   const rtm::matrix3x3f& worldToEnvironment = m_WorldToEnvironment;

   // What to draw, and the box around it. With nothing to draw, a unit box around the origin
   // stands in, so the shadow setup below still has something to work with.
   const BoundingBox bounds = GatherDraws(scene, view.position).value_or(BoundingBox{rtm::vector_set(-1.0f), rtm::vector_set(1.0f)});
   const float radius = std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(bounds.max, bounds.min))), 1e-3f);

   const float aspectRatio = static_cast<float>(colorTarget.GetWidth()) / static_cast<float>(colorTarget.GetHeight());
   const rtm::matrix4x4f projection = CreatePerspectiveMatrix(view.verticalFov, aspectRatio, view.nearDistance);
   const rtm::matrix4x4f viewProjection = rtm::matrix_mul(view.viewMatrix, projection);

   // The lights: all that reach what this view sees, in order of their effect on it.
   //
   // The atmosphere's sun is given above the atmosphere, and reaches the scene through it, dimmed
   // and reddened by the air it crosses (see ComputeSunTransmittance), as its disc in the sky is.
   m_SceneLights.clear();
   scene.Each<const Light, const WorldTransform>([&](const Entity entity, const Light& light, const WorldTransform& world) {
      GpuLight& gpuLight = m_SceneLights.emplace_back(SceneLight{.id = entity.GetHandle(), .light = ToGpuLight(light, world.Matrix)}).light;
      if (m_IsAtmosphere && entity == m_SunEntity) {
         for (std::size_t i = 0; i < 3; ++i) {
            gpuLight.intensity[i] *= m_SunTransmittance[i];
         }
      }
   });
   // AcquireViewResources has counted this view, so it is the last of those so far.
   m_LightHistories.resize(std::max(m_LightHistories.size(), m_ViewCount));
   const Frustum frustum = CreateFrustum(viewProjection);
   ViewLightHistory& lightHistory = m_LightHistories[m_ViewCount - 1];
   if (view.isCameraCut) {
      lightHistory.history = {};
   }
   // After a long frame, or for a view not drawn for a while, the fades have simply finished.
   const auto now = std::chrono::steady_clock::now();
   const float elapsedTime = std::chrono::duration<float>(now - lightHistory.time).count();
   lightHistory.time = now;
   LightSelection lightSelection = SelectLights(m_SceneLights, frustum, view.position, {.spotCount = s_MaxSpotShadows, .pointCount = s_MaxPointShadows}, elapsedTime, lightHistory.history);
   // Those that every pixel is lit by go first, and the rest are listed in clusters, below.
   const auto clusteredLights = std::ranges::stable_partition(lightSelection.lights, [&](const LightSelection::Entry& entry) {
      return IsUnboundedLight(entry.light) || !view.isLightClusteringEnabled;
   });
   FrameConstants frameConstants = {};
   frameConstants.unboundedLightCount = static_cast<uint32_t>(lightSelection.lights.size() - clusteredLights.size());

   // With automatic exposure, the exposure comes from frames already rendered (see
   // AutoExposure.h), and this one is measured below, once its surfaces are drawn.
   AutoExposure* autoExposure = view.isAutoExposureEnabled ? view.autoExposure : nullptr;
   const float ev100 = autoExposure != nullptr ? autoExposure->BeginView(m_InFlightIndex, view.autoExposureSettings, view.ev100) : view.ev100;
   frameConstants.exposure = ComputeExposure(ev100);
   frameConstants.specularMipCount = environmentMaps.GetSpecularCube().GetMipCount();
   frameConstants.worldToEnvironment = ToFloat3x4(worldToEnvironment);
   frameConstants.environmentIntensity = m_EnvironmentIntensity;
   frameConstants.isCascadeViewEnabled = view.isCascadeViewEnabled ? 1 : 0;
   frameConstants.isLightClusterViewEnabled = view.isLightClusterViewEnabled ? 1 : 0;
   const uint32_t sampleCount = ChooseSampleCount(view.sampleCount);
   const bool isMultisampled = sampleCount > 1;
   // The size the scene is drawn at (see "Render scale" in SceneRenderer.h).
   PKZL_CORE_ASSERT(view.renderScale > 0.0f && view.renderScale <= 1.0f, "SceneView::renderScale must be above 0 and at most 1");
   const float renderScale = GetRenderScale(view, colorTarget.GetHeight());
   const auto scale = [renderScale](const uint32_t size) {
      return std::max(static_cast<uint32_t>(std::lround(static_cast<float>(size) * renderScale)), 1u);
   };
   const uint32_t width = scale(colorTarget.GetWidth());
   const uint32_t height = scale(colorTarget.GetHeight());
   const bool isScaled = width != colorTarget.GetWidth() || height != colorTarget.GetHeight();
   frameConstants.isAlphaToCoverageEnabled = isMultisampled ? 1 : 0;
   frameConstants.isAmbientOcclusionEnabled = view.isAmbientOcclusionEnabled ? 1 : 0;
   frameConstants.ambientOcclusionStrength = std::clamp(view.ambientOcclusionStrength, 0.0f, 1.0f);
   frameConstants.isShadowFilterWide = view.isShadowFilterWide ? 1 : 0;
   frameConstants.shadowLightIndex = ChooseShadowLight(lightSelection.lights);
   const LocalShadows localShadows = SetUpLocalShadows(frameConstants, lightSelection.lights, radius, m_HasWarnedAboutSpotCone);
   const LightClusters lightClusters = WriteLights(resources, lightSelection.lights, frameConstants.unboundedLightCount, {.viewMatrix = view.viewMatrix, .verticalFov = view.verticalFov, .aspectRatio = aspectRatio, .nearDistance = view.nearDistance});
   frameConstants.lightClusterScale = {static_cast<float>(s_LightClusterColumnCount) / static_cast<float>(width), static_cast<float>(s_LightClusterRowCount) / static_cast<float>(height)};
   frameConstants.lightClusterSliceScale = lightClusters.sliceScale;
   frameConstants.lightClusterSliceBias = lightClusters.sliceBias;

   frameConstants.viewProjection = ToFloat4x4(viewProjection);
   rtm::vector_store3(view.position, frameConstants.cameraPosition.data());
   rtm::vector_store3(view.forward, frameConstants.cameraForward.data());

   // The level of detail the camera sees of each object, the same in every pass drawn from it.
   const bool areLodsEnabled = view.lodPixelError > 0.0f;
   const float maxErrorPerDistance = view.lodPixelError * GetPixelSize(view.verticalFov, height);
   const auto chooseViewLod = [&](const DrawItem& item) {
      return areLodsEnabled ? item.ChooseLod(item.submesh->lods, maxErrorPerDistance * item.GetDistance(view.position)) : item.GetFullDetail();
   };

   const bool hasCascades = frameConstants.shadowLightIndex != s_NoShadow;
   const uint32_t cascadeCount = std::clamp(view.shadowCascadeCount, 1u, s_CascadeCount);
   std::array<ShadowCascade, s_CascadeCount> cascades;
   if (hasCascades) {
      cascades = FitShadowCascades(frameConstants, lightSelection.lights[frameConstants.shadowLightIndex].light, view, aspectRatio, bounds, radius, cascadeCount, m_CascadeShadowMap.GetWidth());
   }

   // Each shadow pass's constants go in its own buffer: the cascades in the first
   // s_CascadeCount, then the local lights' passes.
   const auto writeShadowPass = [&](const uint32_t pass, const Float4x4& passViewProjection) {
      const ShadowPassConstants constants = {.viewProjection = passViewProjection};
      resources.shadowPassBuffers[pass].Write(std::as_bytes(std::span(&constants, 1)));
   };
   if (hasCascades) {
      for (uint32_t cascade = 0; cascade < cascadeCount; ++cascade) {
         writeShadowPass(cascade, frameConstants.cascadeViewProjections[cascade]);
      }
   }
   for (std::size_t i = 0; i < localShadows.passes.size(); ++i) {
      writeShadowPass(s_CascadeCount + static_cast<uint32_t>(i), ToFloat4x4(localShadows.passes[i].viewProjection));
   }
   resources.frameConstants.Write(std::as_bytes(std::span(&frameConstants, 1)));

   // The cascades: each cascade's map is rendered into its own layer of the shadow map, in a
   // depth-only pass of its own. The cascades follow the camera, so they must be rendered
   // again whenever it moves. Each cascade draws only the casters that can shadow something
   // inside it (see "Culling casters" in ShadowCascades.h).
   //
   // The first transition must name ShaderResource, not Undefined, even though the maps are
   // about to be cleared: it is what makes these depth writes wait for the previous frame's
   // fragment shaders to finish reading them, and the previous view's, if this frame has
   // several. The transitions cover every layer.
   if (hasCascades) {
      PKZL_PROFILE_SCOPE("Cascade shadows");
      PKZL_PROFILE_GPU_SCOPE(commandList, "Cascade shadows");
      commandList.TransitionTexture(m_CascadeShadowMap, TextureState::ShaderResource, TextureState::DepthAttachment);
      for (uint32_t cascade = 0; cascade < cascadeCount; ++cascade) {
         const auto isVisible = [&](const DrawItem& item) {
            return IsSphereInShadowCascade(cascades[cascade], item.GetCenter(), item.radius);
         };
         const auto chooseLod = [&](const DrawItem& item) {
            // A cut-out's holes come from its texture, which shadowLods do not keep.
            const std::vector<MeshLod>& lods = item.material->isAlphaTested ? item.submesh->lods : item.submesh->shadowLods;
            return areLodsEnabled ? item.ChooseLod(lods, s_ShadowLodTexelError * cascades[cascade].texelSize) : item.GetFullDetail();
         };
         DrawDepthOnly(commandList, m_ShadowPipelines, m_CascadeShadowMap.GetRenderTarget(cascade), resources.shadowPassSets[cascade], false, isVisible, chooseLod);
      }
      commandList.TransitionTexture(m_CascadeShadowMap, TextureState::DepthAttachment, TextureState::ShaderResource);
   }

   // The spot and point lights' maps. Like the cascades, they are rendered every frame, so
   // that lights and objects are free to move. A caster is skipped if it is outside the
   // pass's view, or entirely beyond the light's range, where the light does not reach.
   // Layers no light uses this frame are left as they are: no light's shadowIndex refers to
   // them.
   {
      PKZL_PROFILE_SCOPE("Local shadows");
      PKZL_PROFILE_GPU_SCOPE(commandList, "Local shadows");
      if (localShadows.spotCount > 0) {
         commandList.TransitionTexture(m_SpotShadowMaps, TextureState::ShaderResource, TextureState::DepthAttachment);
      }
      if (localShadows.pointCount > 0) {
         commandList.TransitionTexture(m_PointShadowMaps, TextureState::ShaderResource, TextureState::DepthAttachment);
      }
      for (std::size_t i = 0; i < localShadows.passes.size(); ++i) {
         const LocalShadowPassData& pass = localShadows.passes[i];
         const RenderTarget target = (pass.isPointLight ? m_PointShadowMaps : m_SpotShadowMaps).GetRenderTarget(pass.layer);
         const Frustum passFrustum = CreateFrustum(pass.viewProjection);
         const auto isVisible = [&](const DrawItem& item) {
            const rtm::vector4f center = item.GetCenter();
            return rtm::vector_distance3(center, pass.lightPosition) - item.radius <= pass.range && IsSphereInFrustum(passFrustum, center, item.radius);
         };
         // Few objects are in reach of a local light, and those are mostly near it.
         const auto chooseLod = [](const DrawItem& item) {
            return item.GetFullDetail();
         };
         DrawDepthOnly(commandList, m_ShadowPipelines, target, resources.shadowPassSets[s_CascadeCount + i], pass.isMirrored, isVisible, chooseLod);
      }
      if (localShadows.spotCount > 0) {
         commandList.TransitionTexture(m_SpotShadowMaps, TextureState::DepthAttachment, TextureState::ShaderResource);
      }
      if (localShadows.pointCount > 0) {
         commandList.TransitionTexture(m_PointShadowMaps, TextureState::DepthAttachment, TextureState::ShaderResource);
      }
   }

   const ScenePipelines& pipelines = GetScenePipelines(sampleCount);
   PrepareViewTargets(resources, width, height, sampleCount, isScaled, view.isAmbientOcclusionHalfResolution);

   // The depth prepass: the opaque surfaces' depth, from the camera, before the main pass, for
   // the screen-space passes that need the scene's depth before it is shaded (see "Depth
   // prepass" in docs/SceneRenderer.md). It draws into a single-sampled depth texture of the
   // view's own; the main pass still clears and tests its own depth, so nothing has to match
   // exactly between the two. Draws outside the camera's frustum are skipped. Ambient occlusion
   // is all that reads it so far, so it is skipped with it.
   //
   // Undefined: the pass clears it, and its last readers belong to a frame the GPU has
   // finished (it is one of this frame-in-flight slot's resources).
   //
   // With ambient occlusion off, its texture is still bound for tone mapping's debug view and in
   // the main pass's frame set, and both APIs expect a bound texture to be in the layout its view
   // was made for, so it is moved there anyway. Neither reads it then (the frame constants say
   // it is off), so its contents do not matter.
   const bool isAmbientOcclusionEnabled = view.isAmbientOcclusionEnabled;
   if (!isAmbientOcclusionEnabled) {
      commandList.TransitionTexture(*resources.ambientOcclusion, TextureState::Undefined, TextureState::ShaderResource);
   } else {
      PKZL_PROFILE_SCOPE("Depth prepass");
      PKZL_PROFILE_GPU_SCOPE(commandList, "Depth prepass");
      const ShadowPassConstants prepassConstants = {.viewProjection = frameConstants.viewProjection};
      resources.depthPrepassConstants.Write(std::as_bytes(std::span(&prepassConstants, 1)));
      const Texture& prepassDepth = *resources.prepassDepth;
      commandList.TransitionTexture(prepassDepth, TextureState::Undefined, TextureState::DepthAttachment);
      const auto isVisible = [&](const DrawItem& item) {
         return IsSphereInFrustum(frustum, item.GetCenter(), item.radius);
      };
      DrawDepthOnly(commandList, m_DepthPrepassPipelines, prepassDepth.GetRenderTarget(), resources.depthPrepassSet, false, isVisible, chooseViewLod);
      commandList.TransitionTexture(prepassDepth, TextureState::DepthAttachment, TextureState::ShaderResource);
      RenderAmbientOcclusion(commandList, resources, view);
   }

   const Texture& hdrTexture = *resources.hdrTarget;
   const RenderTarget hdrTarget = hdrTexture.GetRenderTarget();

   // Undefined: last frame's contents are cleared anyway, and the tone mapping that read them
   // belongs to a frame the GPU has finished. With multisampling, the HDR target is only
   // written by resolves, which overwrite all of it.
   commandList.TransitionTexture(hdrTexture, TextureState::Undefined, TextureState::ColorAttachment);

   // The targets the main pass draws into: the HDR target and the caller's depth, or with
   // multisampling the view's own multisampled pair, resolved into those (see "Multisampling"
   // in SceneRenderer.h). The caller's depth target is then only written by the resolve.
   std::optional<RenderTarget> multisampledColorTarget;
   std::optional<RenderTarget> multisampledDepthTarget;
   if (isMultisampled) {
      commandList.TransitionTexture(*resources.multisampledColor, TextureState::Undefined, TextureState::ColorAttachment);
      commandList.TransitionTexture(*resources.multisampledDepth, TextureState::Undefined, TextureState::DepthAttachment);
      multisampledColorTarget = resources.multisampledColor->GetRenderTarget();
      multisampledDepthTarget = resources.multisampledDepth->GetRenderTarget();
   }
   const RenderTarget& sceneColorTarget = isMultisampled ? *multisampledColorTarget : hdrTarget;
   // Drawn at another size, the scene cannot use the caller's depth, and nothing reads its own
   // afterwards, so with multisampling it is not resolved either.
   std::optional<RenderTarget> scaledDepthTarget;
   if (resources.scaledDepth) {
      commandList.TransitionTexture(*resources.scaledDepth, TextureState::Undefined, TextureState::DepthAttachment);
      scaledDepthTarget = resources.scaledDepth->GetRenderTarget();
   }
   const RenderTarget& sceneDepthTarget = isMultisampled ? *multisampledDepthTarget : (isScaled ? *scaledDepthTarget : depthTarget);
   // Each main pass resolves its colour as it ends, so that the HDR target holds what has been
   // drawn so far, for the scene colour copy or for bloom and tone mapping. Depth is resolved
   // only by the last, since nothing reads it in between.
   const auto addResolves = [&](RenderPassSettings settings, const bool isLastPass) {
      if (isMultisampled) {
         settings.colorResolveTarget = &hdrTarget;
         if (isLastPass && !isScaled) {
            settings.depthResolveTarget = &depthTarget;
            settings.depthResolveOp = *m_DepthResolveOp;
         }
      }
      return settings;
   };

   // The scene colour texture is bound in the frame set, which every draw of the main pass
   // binds, the opaque ones included, and both APIs expect a bound texture to be in the layout
   // its view was made for, even where no shader reads it. So it is moved to ShaderResource
   // before the opaque surfaces are drawn, whether or not this view copies into it later.
   // Undefined: what it held is not wanted, as only the copy below gives it meaning, and its
   // last readers belong to a frame the GPU has finished. Until the copy, its contents are
   // undefined, so opaque surfaces must never sample it.
   const Texture& sceneColorTexture = *resources.sceneColor;
   commandList.TransitionTexture(sceneColorTexture, TextureState::Undefined, TextureState::ShaderResource);

   // What the main pass draws: only what the camera can see. The shadow passes, above, cull
   // against their own views, since what is out of the camera's sight can still cast a shadow
   // into it. Erasing keeps the transparent draws' back to front order.
   SortVisibleOpaqueItems(frustum, view.position);
   std::erase_if(m_TransparentItems, [&](const DrawItem& item) {
      return !IsSphereInFrustum(frustum, item.GetCenter(), item.radius);
   });

   // Only transmissive surfaces read the scene colour copy. Merely blended ones, such as plain
   // glass, leave what is behind them to the blending hardware, and need neither the copy nor
   // the split in the pass that making it takes.
   const bool needsSceneColor = std::ranges::any_of(m_TransparentItems, [](const DrawItem& item) {
      return item.material->isTransmissive;
   });
   commandList.BeginRendering(addResolves(
      {
         .colorTarget = &sceneColorTarget,
         .clearColor = Color{0.0f, 0.0f, 0.0f, 1.0f}, // the skybox covers it, if it is shown
         .depthTarget = &sceneDepthTarget,
         .clearDepth = 0.0f, // reversed-Z: 0 is infinitely far away
      },
      !needsSceneColor
   ));

   // The plain surfaces' shader leaves out spot and point light shadows and the views of the cascades
   // and light clusters, so a view with any of them draws everything with the full one.
   const bool canDrawPlain = localShadows.passes.empty() && !view.isCascadeViewEnabled && !view.isLightClusterViewEnabled;

   // Binding a pipeline unbinds the descriptor sets, so they are bound again whenever the
   // pipeline changes.
   const Pipeline* boundPipeline = nullptr;
   const GpuMesh* boundMesh = nullptr;
   const GpuMaterial* boundMaterial = nullptr;
   const auto draw = [&](const DrawItem& item) {
      const GpuMaterial& material = *item.material;
      const Culling culling = material.isDoubleSided ? Culling::None : (item.isMirrored ? Culling::Front : Culling::Back);
      SurfaceKind kind = SurfaceKind::Opaque;
      if (material.isBlended) {
         kind = SurfaceKind::Blended;
      } else if (material.isAlphaTested && isMultisampled) {
         kind = SurfaceKind::AlphaToCoverage;
      }
      const std::vector<Pipeline>& surfacePipelines = canDrawPlain && material.isPlain ? pipelines.plainSurfaces : pipelines.surfaces;
      const Pipeline& pipeline = surfacePipelines[static_cast<std::size_t>(kind) * s_CullingCount + static_cast<std::size_t>(culling)];
      if (&pipeline != boundPipeline) {
         commandList.BindPipeline(pipeline);
         commandList.BindDescriptorSet(s_FrameSetIndex, resources.frameSet);
         boundPipeline = &pipeline;
         boundMesh = nullptr;
         boundMaterial = nullptr;
      }
      if (boundMesh != item.mesh) {
         commandList.BindVertexBuffer(*item.vertexBuffer);
         commandList.BindIndexBuffer(item.mesh->indexBuffer, IndexType::UInt32);
         boundMesh = item.mesh;
      }
      if (boundMaterial != item.material) {
         commandList.BindDescriptorSet(s_MaterialSetIndex, material.descriptorSet);
         boundMaterial = item.material;
      }
      commandList.PushConstants(item.constants);
      const MeshLod range = chooseViewLod(item);
      commandList.DrawIndexed(range.indexCount, 1, range.firstIndex, static_cast<int32_t>(item.submesh->baseVertex + item.firstVertex));
   };

   {
      PKZL_PROFILE_SCOPE("Opaque pass");
      PKZL_PROFILE_GPU_SCOPE(commandList, "Opaque pass");
      for (const VisibleItem& visible : m_VisibleOpaqueItems) {
         draw(*visible.item);
      }

      // The skybox, after opaque geometry so that the depth test skips the pixels it covers,
      // and before transparent surfaces, which must be drawn over it. The view's translation is
      // left out: the environment is infinitely far away. Clip space goes back to a world
      // direction through the inverse view-projection, then into the environment's space; with
      // row vectors the matrix applied first is on the left.
      //
      // The atmosphere is not turned with its entity, so its directions stay in world space. Its
      // tables are in cd/m^2 already, so only the exposure scales them.
      if (m_IsBackgroundVisible) {
         const rtm::matrix4x4f& viewMatrix = view.viewMatrix;
         const rtm::vector4f noTranslation = rtm::vector_set(0.0f, 0.0f, 0.0f, 1.0f);
         const rtm::matrix4x4f viewRotation = rtm::matrix_set(viewMatrix.x_axis, viewMatrix.y_axis, viewMatrix.z_axis, noTranslation);
         const rtm::matrix4x4f inverseViewProjection = rtm::matrix_inverse(rtm::matrix_mul(viewRotation, projection));
         SkyboxConstants skyboxConstants;
         if (m_IsAtmosphere) {
            skyboxConstants = {
               .inverseViewProjection = ToFloat4x4(inverseViewProjection),
               .sunDirection = m_SunDirection,
               .scale = frameConstants.exposure,
               .sunIlluminance = m_SunIlluminance,
            };
         } else {
            const rtm::matrix4x4f toEnvironment = rtm::matrix_set(rtm::vector_set_w(worldToEnvironment.x_axis, 0.0f), rtm::vector_set_w(worldToEnvironment.y_axis, 0.0f), rtm::vector_set_w(worldToEnvironment.z_axis, 0.0f), noTranslation);
            skyboxConstants = {
               .inverseViewProjection = ToFloat4x4(rtm::matrix_mul(inverseViewProjection, toEnvironment)),
               .scale = m_EnvironmentIntensity * frameConstants.exposure,
            };
         }
         commandList.BindPipeline(m_IsAtmosphere ? pipelines.atmosphereSkybox : pipelines.skybox);
         commandList.BindDescriptorSet(0, m_SkyboxSet);
         commandList.PushConstants(skyboxConstants);
         commandList.Draw(3);
         boundPipeline = nullptr;
      }
   }

   // Transparent surfaces (blended or transmissive). If any is transmissive, they are drawn in a
   // second pass over the same targets, after the opaque scene has been copied for them to read
   // (see "Scene colour" in SceneRenderer.h). The pass has to be split there: a texture cannot be
   // copied while it is being rendered into. Neither target is cleared, so the second pass
   // carries on from what the first left. Transmissive surfaces that are not blended use the
   // opaque pipelines, which write depth (see draw).
   //
   // Otherwise they are drawn in the same pass as the opaque surfaces: nothing would read the
   // copy, and the copy and its chain cost about as much as a full-screen pass.
   if (!m_TransparentItems.empty()) {
      PKZL_PROFILE_SCOPE("Transparent pass");
      PKZL_PROFILE_GPU_SCOPE(commandList, "Transparent pass");
      if (needsSceneColor) {
         commandList.EndRendering();
         CopySceneColor(commandList, resources);
         commandList.BeginRendering(addResolves({.colorTarget = &sceneColorTarget, .depthTarget = &sceneDepthTarget}, true));
         boundPipeline = nullptr;
      }
      for (const DrawItem& item : m_TransparentItems) {
         draw(item);
      }
   }

   commandList.EndRendering();
   commandList.TransitionTexture(hdrTexture, TextureState::ColorAttachment, TextureState::ShaderResource);

   // Measured before bloom, which would blur the sun's light into the pixels around it.
   if (autoExposure != nullptr) {
      MeasureExposure(commandList, resources, *autoExposure);
   }

   // Bloom, from the HDR target into the bloom texture. With bloom off, the tone mapper does not
   // read the bloom texture, but its descriptor still refers to it, and both APIs expect a
   // bound texture to be in the layout its view was made for, so it is moved there anyway.
   const Texture& bloomTexture = *resources.bloomTexture;
   const bool isBloomEnabled = view.bloomStrength > 0.0f;
   if (isBloomEnabled) {
      RenderBloom(commandList, resources);
   } else {
      commandList.TransitionTexture(bloomTexture, TextureState::Undefined, TextureState::ShaderResource);
   }

   // Tone mapping, into the caller's target. The full-screen triangle writes every pixel, so
   // the target needs no clear. The lines go on top, unaffected by the tone mapper.
   const ToneMapConstants toneMapConstants = {
      .targetSize = {static_cast<float>(colorTarget.GetWidth()), static_cast<float>(colorTarget.GetHeight())},
      .bloomStrength = isBloomEnabled ? std::min(view.bloomStrength, 1.0f) : 0.0f,
      .bloomScale = 1.0f / static_cast<float>(bloomTexture.GetMipCount()),
      .isAmbientOcclusionViewEnabled = isAmbientOcclusionEnabled && view.isAmbientOcclusionViewEnabled ? 1u : 0u,
      .isScaled = isScaled ? 1u : 0u,
      .isBloomFilterWide = view.isBloomFilterWide ? 1u : 0u,
   };
   {
      PKZL_PROFILE_SCOPE("Tone map");
      PKZL_PROFILE_GPU_SCOPE(commandList, "Tone map");
      commandList.BeginRendering({.colorTarget = &colorTarget});
      commandList.BindPipeline(m_ToneMapPipeline);
      commandList.BindDescriptorSet(0, resources.toneMapSet);
      commandList.PushConstants(toneMapConstants);
      commandList.Draw(3);

      if (view.isSkeletonViewEnabled || !view.debugLines.empty()) {
         DrawLines(scene, view, rtm::matrix_mul(view.viewMatrix, projection), commandList, resources.lineVertices);
      }

      commandList.EndRendering();
   }
}


LightClusters
SceneRenderer::WriteLights(ViewResources& resources, const std::span<const LightSelection::Entry> lights, const std::size_t unboundedCount, const LightClusterView& view) {
   PKZL_PROFILE_SCOPE("Light clusters");
   std::vector<GpuLight> gpuLights;
   gpuLights.reserve(lights.size());
   for (const LightSelection::Entry& entry : lights) {
      gpuLights.push_back(entry.light);
   }
   LightClusters clusters = BuildLightClusters(view, gpuLights, unboundedCount);
   if (clusters.droppedLightCount > 0 && !m_HasWarnedAboutLightClusters) {
      PKZL_LOG_WARN("The view's light clusters are full: {} of the {} lights that reach what the camera sees are not drawn, those with the least effect. Give lights shorter ranges.", clusters.droppedLightCount, lights.size());
      m_HasWarnedAboutLightClusters = true;
   }
   WriteStructuredBuffer(m_Device, resources.lights, resources.frameSet, FrameBindingLights, gpuLights);
   WriteStructuredBuffer(m_Device, resources.lightClusters, resources.frameSet, FrameBindingLightClusters, clusters.clusters);
   WriteStructuredBuffer(m_Device, resources.lightIndices, resources.frameSet, FrameBindingLightIndices, clusters.lightIndices);
   return clusters;
}


// A texture made earlier for a target of another size is replaced: this frame-in-flight slot's
// resources are only reused once the GPU has finished the frame that last used them, so nothing
// still reads it.
void
SceneRenderer::PrepareViewTargets(ViewResources& resources, const uint32_t width, const uint32_t height, const uint32_t sampleCount, const bool isScaled, const bool isAmbientOcclusionHalfResolution) {
   // Attachments only: they are drawn into and resolved, never sampled (see "Multisampling" in
   // Texture.h).
   if (sampleCount == 1) {
      resources.multisampledColor.reset();
      resources.multisampledDepth.reset();
   } else if (!resources.multisampledColor || resources.multisampledColor->GetWidth() != width || resources.multisampledColor->GetHeight() != height || resources.multisampledColor->GetSampleCount() != sampleCount) {
      resources.multisampledColor.emplace(m_Device, TextureSettings{.width = width, .height = height, .format = s_HdrFormat, .usage = TextureUsage::ColorAttachment, .sampleCount = sampleCount});
      resources.multisampledDepth.emplace(m_Device, TextureSettings{.width = width, .height = height, .format = m_DepthFormat, .usage = TextureUsage::DepthAttachment, .sampleCount = sampleCount});
   }

   if (!isScaled || sampleCount > 1) {
      resources.scaledDepth.reset();
   } else if (!resources.scaledDepth || resources.scaledDepth->GetWidth() != width || resources.scaledDepth->GetHeight() != height) {
      resources.scaledDepth.emplace(m_Device, TextureSettings{.width = width, .height = height, .format = m_DepthFormat, .usage = TextureUsage::DepthAttachment});
   }

   // The half-size level is made from the full-size one, so an image a pixel wide or high has none.
   const bool isAmbientOcclusionHalved = isAmbientOcclusionHalfResolution && std::min(width, height) > 1;
   if (resources.hdrTarget && resources.hdrTarget->GetWidth() == width && resources.hdrTarget->GetHeight() == height && resources.halfAmbientOcclusion.has_value() == isAmbientOcclusionHalved) {
      return;
   }
   resources.hdrTarget.emplace(m_Device, TextureSettings{.width = width, .height = height, .format = s_HdrFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource});
   // Single-sampled whatever the view's sample count, so that compute passes can read it.
   resources.prepassDepth.emplace(m_Device, TextureSettings{.width = width, .height = height, .format = Format::D32Float, .usage = TextureUsage::DepthAttachment | TextureUsage::ShaderResource});

   // Half the size: the first downsample already blurs over a few pixels, so a full-size level
   // would hold nothing the half-size one does not, at four times the cost.
   const uint32_t bloomWidth = std::max(width / 2, 1u);
   const uint32_t bloomHeight = std::max(height / 2, 1u);
   uint32_t mipCount = 1;
   while (mipCount < s_MaxBloomMipCount && GetMipDimension(std::min(bloomWidth, bloomHeight), mipCount) >= s_MinBloomMipSize) {
      ++mipCount;
   }
   // Storage, to be written by the bloom passes one level at a time; ShaderResource, to be read
   // by the next pass and by tone mapping (see "Storage textures and mip levels" in Texture.h).
   resources.bloomTexture.emplace(m_Device, TextureSettings{.width = bloomWidth, .height = bloomHeight, .format = s_HdrFormat, .usage = TextureUsage::ShaderResource | TextureUsage::Storage, .mipCount = mipCount});
   const Texture& bloom = *resources.bloomTexture;

   // Each pass reads and writes single levels, through views of just those levels: the level it
   // reads is in another state from the level it writes, and a view may only cover subresources
   // in the state it is used in. Sets for levels this chain does not have are left as they were,
   // and not used.
   resources.bloomDownsampleSets[0].SetTexture(BloomBindingInput, *resources.hdrTarget);
   for (uint32_t mip = 0; mip < mipCount; ++mip) {
      resources.bloomDownsampleSets[mip].SetStorageTexture(BloomBindingOutput, bloom, mip);
      if (mip > 0) {
         resources.bloomDownsampleSets[mip].SetTextureMipLevel(BloomBindingInput, bloom, mip - 1);
      }
      if (mip + 1 < mipCount) {
         resources.bloomUpsampleSets[mip].SetStorageTexture(BloomBindingOutput, bloom, mip);
         resources.bloomUpsampleSets[mip].SetTextureMipLevel(BloomBindingInput, bloom, mip + 1);
      }
   }

   resources.toneMapSet.SetTexture(ToneMapBindingScene, *resources.hdrTarget);
   resources.exposureHistogramSet.SetTexture(ExposureHistogramBindingScene, *resources.hdrTarget);
   // Mip 0 alone, the sum of the whole chain once the upsampling is done.
   resources.toneMapSet.SetTextureMipLevel(ToneMapBindingBloom, bloom, 0);

   // The scene colour chain, full size (see s_MaxSceneColorMipCount). CopyDestination needs
   // no usage flag of its own: every texture can be copied into.
   uint32_t sceneColorMipCount = 1;
   while (sceneColorMipCount < s_MaxSceneColorMipCount && GetMipDimension(std::min(width, height), sceneColorMipCount) >= s_MinSceneColorMipSize) {
      ++sceneColorMipCount;
   }
   resources.sceneColor.emplace(m_Device, TextureSettings{.width = width, .height = height, .format = s_HdrFormat, .usage = TextureUsage::ShaderResource | TextureUsage::Storage, .mipCount = sceneColorMipCount});
   const Texture& sceneColor = *resources.sceneColor;
   // Set i - 1 writes level i from level i - 1, as bloom's do.
   for (uint32_t mip = 1; mip < sceneColorMipCount; ++mip) {
      DescriptorSet& set = resources.sceneColorDownsampleSets[mip - 1];
      set.SetStorageTexture(BloomBindingOutput, sceneColor, mip);
      set.SetTextureMipLevel(BloomBindingInput, sceneColor, mip - 1);
   }
   // Blended surfaces read every level, through one view, choosing the level by roughness.
   resources.frameSet.SetTexture(FrameBindingSceneColor, sceneColor);

   // Ambient occlusion's textures (see RenderAmbientOcclusion): full size, but for those the
   // horizon search and the denoiser write at half resolution. Storage, to be written by its
   // passes; ShaderResource, to be read by the next.
   uint32_t viewDepthMipCount = 1;
   while (viewDepthMipCount < s_MaxViewDepthMipCount && (std::min(width, height) >> viewDepthMipCount) > 0) {
      ++viewDepthMipCount;
   }
   resources.viewDepth.emplace(m_Device, TextureSettings{.width = width, .height = height, .format = Format::R32Float, .usage = TextureUsage::ShaderResource | TextureUsage::Storage, .mipCount = viewDepthMipCount});
   const auto createAmbientOcclusion = [&](std::optional<Texture>& texture, const uint32_t mip) {
      texture.emplace(m_Device, TextureSettings{.width = GetMipDimension(width, mip), .height = GetMipDimension(height, mip), .format = Format::R8Unorm, .usage = TextureUsage::ShaderResource | TextureUsage::Storage});
   };
   createAmbientOcclusion(resources.rawAmbientOcclusion, isAmbientOcclusionHalved ? 1 : 0);
   createAmbientOcclusion(resources.ambientOcclusion, 0);
   if (isAmbientOcclusionHalved) {
      createAmbientOcclusion(resources.halfAmbientOcclusion, 1);
   } else {
      resources.halfAmbientOcclusion.reset();
   }
   const Texture& viewDepth = *resources.viewDepth;
   // The depth passes read and write single levels, as bloom's do. Sets for levels this chain
   // does not have are left as they were, and not used.
   resources.gtaoDepthSets[0].SetTexture(GtaoDepthBindingInput, *resources.prepassDepth);
   for (uint32_t mip = 0; mip < viewDepthMipCount; ++mip) {
      resources.gtaoDepthSets[mip].SetStorageTexture(GtaoDepthBindingOutput, viewDepth, mip);
      if (mip > 0) {
         resources.gtaoDepthSets[mip].SetTextureMipLevel(GtaoDepthBindingInput, viewDepth, mip - 1);
      }
   }
   // The horizon search and the denoiser read every level, through one view.
   resources.gtaoHorizonSearchSet.SetStorageTexture(GtaoBindingOutput, *resources.rawAmbientOcclusion, 0);
   resources.gtaoHorizonSearchSet.SetTexture(GtaoBindingViewDepth, viewDepth);
   resources.gtaoDenoiseSet.SetStorageTexture(GtaoBindingOutput, isAmbientOcclusionHalved ? *resources.halfAmbientOcclusion : *resources.ambientOcclusion, 0);
   resources.gtaoDenoiseSet.SetTexture(GtaoBindingViewDepth, viewDepth);
   resources.gtaoDenoiseSet.SetTexture(GtaoBindingInputAmbientOcclusion, *resources.rawAmbientOcclusion);
   if (isAmbientOcclusionHalved) {
      resources.gtaoUpsampleSet.SetStorageTexture(GtaoBindingOutput, *resources.ambientOcclusion, 0);
      resources.gtaoUpsampleSet.SetTexture(GtaoBindingViewDepth, viewDepth);
      resources.gtaoUpsampleSet.SetTexture(GtaoBindingInputAmbientOcclusion, *resources.halfAmbientOcclusion);
   }
   resources.toneMapSet.SetTexture(ToneMapBindingAmbientOcclusion, *resources.ambientOcclusion);
   resources.frameSet.SetTexture(FrameBindingAmbientOcclusion, *resources.ambientOcclusion);
}


// Three stages, each reading what the one before wrote (see Gtao.slang): the view depth chain,
// level by level as bloom's is built; the horizon search; the denoiser. Each texture is written
// in the Storage state and moved to ShaderResource for the next stage, which also makes that
// stage wait for the writes.
//
// At half resolution, the search and the denoiser work on the view depth's level 1 rather than 0,
// and a fourth stage enlarges the result, by the full-size depth.
void
SceneRenderer::RenderAmbientOcclusion(CommandList& commandList, const ViewResources& resources, const SceneView& view) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "Ambient occlusion");
   using enum TextureState;
   const Texture& viewDepth = *resources.viewDepth;
   const Texture& rawAmbientOcclusion = *resources.rawAmbientOcclusion;
   const bool isHalved = resources.halfAmbientOcclusion.has_value();
   const Texture& ambientOcclusion = *resources.ambientOcclusion;
   const Texture& denoisedAmbientOcclusion = isHalved ? *resources.halfAmbientOcclusion : ambientOcclusion;
   const uint32_t depthLevel = isHalved ? 1 : 0;
   const uint32_t width = viewDepth.GetWidth();
   const uint32_t height = viewDepth.GetHeight();
   const auto dispatch = [&](const uint32_t mip) {
      commandList.Dispatch(GtaoGroupCount(GetMipDimension(width, mip)), GtaoGroupCount(GetMipDimension(height, mip)));
   };

   // The projection's scale, as CreatePerspectiveMatrix makes it: f = 1 / tan(verticalFov / 2)
   // takes a view-space height at distance 1 to device coordinates.
   const float radius = std::max(view.ambientOcclusionRadius, 1e-3f);
   const float f = 1.0f / std::tan(view.verticalFov * 0.5f);
   const float aspectRatio = static_cast<float>(width) / static_cast<float>(height);
   const GtaoDepthConstants depthConstants = {.nearDistance = view.nearDistance, .radius = radius};
   const GtaoConstants constants = {
      .viewScale = {aspectRatio / f, 1.0f / f},
      .radius = radius,
      .pixelsPerMetre = 0.5f * static_cast<float>(GetMipDimension(height, depthLevel)) * f,
      .depthLevel = depthLevel,
   };

   // The view depth: level 0 from the prepass's depth, then each level from the one above.
   // Undefined: every level is written before it is read, and the last reads belong to a frame
   // the GPU has finished (see PrepareViewTargets). The same holds for the other two textures.
   const uint32_t mipCount = viewDepth.GetMipCount();
   commandList.TransitionTexture(viewDepth, Undefined, Storage);
   commandList.BindPipeline(m_GtaoLinearizeDepthPipeline);
   commandList.BindDescriptorSet(0, resources.gtaoDepthSets[0]);
   commandList.PushConstants(depthConstants);
   dispatch(0);
   commandList.BindPipeline(m_GtaoDownsampleDepthPipeline);
   commandList.PushConstants(depthConstants);
   for (uint32_t mip = 1; mip < mipCount; ++mip) {
      commandList.TransitionTexture(viewDepth, Storage, ShaderResource, mip - 1, 1);
      commandList.BindDescriptorSet(0, resources.gtaoDepthSets[mip]);
      dispatch(mip);
   }
   commandList.TransitionTexture(viewDepth, Storage, ShaderResource, mipCount - 1, 1);

   commandList.TransitionTexture(rawAmbientOcclusion, Undefined, Storage);
   commandList.BindPipeline(m_GtaoHorizonSearchPipeline);
   commandList.BindDescriptorSet(0, resources.gtaoHorizonSearchSet);
   commandList.PushConstants(constants);
   dispatch(depthLevel);
   commandList.TransitionTexture(rawAmbientOcclusion, Storage, ShaderResource);

   commandList.TransitionTexture(denoisedAmbientOcclusion, Undefined, Storage);
   commandList.BindPipeline(m_GtaoDenoisePipeline);
   commandList.BindDescriptorSet(0, resources.gtaoDenoiseSet);
   commandList.PushConstants(constants);
   dispatch(depthLevel);
   commandList.TransitionTexture(denoisedAmbientOcclusion, Storage, ShaderResource);

   if (isHalved) {
      commandList.TransitionTexture(ambientOcclusion, Undefined, Storage);
      commandList.BindPipeline(m_GtaoUpsamplePipeline);
      commandList.BindDescriptorSet(0, resources.gtaoUpsampleSet);
      commandList.PushConstants(constants);
      dispatch(0);
      commandList.TransitionTexture(ambientOcclusion, Storage, ShaderResource);
   }
}


// Each pass reads one level and writes another, so between passes the level just written moves
// from Storage to ShaderResource, and, going back up, the level about to be added to moves the
// other way. Each barrier also makes the next pass wait for the one before, whose result it
// reads. No barrier ever covers a level that a pass is still using in another state.
void
SceneRenderer::RenderBloom(CommandList& commandList, const ViewResources& resources) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "Bloom");
   using enum TextureState;
   const Texture& bloom = *resources.bloomTexture;
   const uint32_t mipCount = bloom.GetMipCount();
   const auto dispatch = [&](const uint32_t mip) {
      commandList.Dispatch(BloomGroupCount(GetMipDimension(bloom.GetWidth(), mip)), BloomGroupCount(GetMipDimension(bloom.GetHeight(), mip)));
   };

   // Undefined: every level is written before it is read. Last time's reads belong to a frame
   // the GPU has finished (see PrepareViewTargets).
   commandList.TransitionTexture(bloom, Undefined, Storage);

   // Down: the HDR target into mip 0, with Karis averaging, then each level from the one above.
   commandList.BindPipeline(m_BloomDownsampleFirstPipeline);
   commandList.BindDescriptorSet(0, resources.bloomDownsampleSets[0]);
   dispatch(0);
   commandList.BindPipeline(m_BloomDownsamplePipeline);
   for (uint32_t mip = 1; mip < mipCount; ++mip) {
      commandList.TransitionTexture(bloom, Storage, ShaderResource, mip - 1, 1);
      commandList.BindDescriptorSet(0, resources.bloomDownsampleSets[mip]);
      dispatch(mip);
   }

   // Up: each level, from the second smallest, adds the one below it. Mips 0 to mipCount - 2 are
   // shader resources now, and the smallest is still in Storage from being written.
   commandList.BindPipeline(m_BloomUpsamplePipeline);
   for (uint32_t mip = mipCount - 1; mip-- > 0;) {
      commandList.TransitionTexture(bloom, Storage, ShaderResource, mip + 1, 1);
      commandList.TransitionTexture(bloom, ShaderResource, Storage, mip, 1);
      commandList.BindDescriptorSet(0, resources.bloomUpsampleSets[mip]);
      dispatch(mip);
   }
   commandList.TransitionTexture(bloom, Storage, ShaderResource, 0, 1);
}


// The histogram is cleared, filled, and copied into the AutoExposure's buffer for this frame in
// flight, which the CPU reads when the slot next comes round (see AutoExposure.h). It starts
// Undefined, since every bin is cleared before it is added to; the barrier still orders the
// clear after last frame's copy. The Storage-to-Storage barrier makes the counts wait for the
// clear.
void
SceneRenderer::MeasureExposure(CommandList& commandList, const ViewResources& resources, const AutoExposure& autoExposure) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "Exposure histogram");
   using enum TextureState;
   const Texture& histogram = resources.exposureHistogram;
   const Texture& hdrTarget = *resources.hdrTarget;
   const ExposureHistogramConstants constants;

   commandList.TransitionTexture(histogram, Undefined, Storage);
   commandList.BindPipeline(m_ExposureHistogramClearPipeline);
   commandList.BindDescriptorSet(0, resources.exposureHistogramSet);
   commandList.PushConstants(constants);
   commandList.Dispatch(1);

   commandList.TransitionTexture(histogram, Storage, Storage);
   commandList.BindPipeline(m_ExposureHistogramPipeline);
   commandList.BindDescriptorSet(0, resources.exposureHistogramSet);
   commandList.PushConstants(constants);
   const auto groupCount = [](const uint32_t size) {
      return (size + s_ExposureHistogramGroupSize - 1) / s_ExposureHistogramGroupSize;
   };
   commandList.Dispatch(groupCount(hdrTarget.GetWidth()), groupCount(hdrTarget.GetHeight()));

   commandList.TransitionTexture(histogram, Storage, CopySource);
   commandList.CopyTextureToBuffer(histogram, {.width = ExposureHistogramBinCount, .height = 1}, autoExposure.GetHistogramBuffer(m_InFlightIndex), autoExposure.GetHistogramRowPitch());
}


// The HDR target is copied into level 0, on the copy hardware, and each further level is then
// downsampled from the one above with Bloom.slang's plain 13-tap filter. Its first pass, with
// Karis averaging, is not used: it exists to stop single bright pixels from blooming into
// blobs, and here it would only dim small highlights seen through glass.
//
// The barriers follow bloom's pattern (see RenderBloom): each level moves from Storage to
// ShaderResource once written, so that the next pass can read it. The HDR target goes from
// ColorAttachment to CopySource and back, which also makes the copy wait for the opaque
// surfaces and the skybox to be drawn, and the transparent surfaces wait for the copy to read it.
void
SceneRenderer::CopySceneColor(CommandList& commandList, const ViewResources& resources) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "Scene colour copy");
   using enum TextureState;
   const Texture& hdr = *resources.hdrTarget;
   const Texture& sceneColor = *resources.sceneColor;
   const uint32_t mipCount = sceneColor.GetMipCount();

   // From ShaderResource, the state Render left every level in before the opaque pass.
   // Undefined would also do, as every level is about to be overwritten, but naming the real
   // state documents it.
   commandList.TransitionTexture(sceneColor, ShaderResource, CopyDestination, 0, 1);
   if (mipCount > 1) {
      commandList.TransitionTexture(sceneColor, ShaderResource, Storage, 1);
   }
   commandList.TransitionTexture(hdr, ColorAttachment, CopySource);
   commandList.CopyTexture(hdr, sceneColor, 0);
   commandList.TransitionTexture(hdr, CopySource, ColorAttachment);
   commandList.TransitionTexture(sceneColor, CopyDestination, ShaderResource, 0, 1);

   commandList.BindPipeline(m_BloomDownsamplePipeline);
   for (uint32_t mip = 1; mip < mipCount; ++mip) {
      commandList.BindDescriptorSet(0, resources.sceneColorDownsampleSets[mip - 1]);
      commandList.Dispatch(BloomGroupCount(GetMipDimension(sceneColor.GetWidth(), mip)), BloomGroupCount(GetMipDimension(sceneColor.GetHeight(), mip)));
      commandList.TransitionTexture(sceneColor, Storage, ShaderResource, mip, 1);
   }
}


void
SceneRenderer::DrawLines(const Scene& scene, const SceneView& view, const rtm::matrix4x4f& viewProjection, CommandList& commandList, std::optional<Buffer>& vertexBuffer) {
   // Every bone (a line from each joint to its parent) and each joint's axes, in world space.
   std::vector<LineVertex> vertices;
   const auto addLine = [&](const rtm::vector4f& from, const rtm::vector4f& to, const std::array<float, 4>& color) {
      LineVertex& start = vertices.emplace_back(LineVertex{.color = color});
      rtm::vector_store3(from, start.position.data());
      LineVertex& end = vertices.emplace_back(LineVertex{.color = color});
      rtm::vector_store3(to, end.position.data());
   };
   scene.Each<const SkeletonPose>([&](const Entity entity, const SkeletonPose& skeletonPose) {
      if (!view.isSkeletonViewEnabled || skeletonPose.ModelPose.empty()) {
         return;
      }
      const rtm::matrix3x4f& poseWorld = scene.Get<WorldTransform>(entity).Matrix;
      const auto [slot, isNew] = m_Skeletons.try_emplace(skeletonPose.PoseSkeleton);
      if (isNew) {
         slot->second = m_Assets.Load<SkeletonAsset>(skeletonPose.PoseSkeleton);
      }
      const SkeletonAsset* asset = slot->second.Get();
      if (asset == nullptr || asset->skeleton.GetJointCount() != skeletonPose.ModelPose.size()) {
         return;
      }

      const Skeleton& skeleton = asset->skeleton;
      const std::span<const uint16_t> parents = skeleton.GetParents();
      const std::span<const float> lengths = skeleton.GetJointLengths();
      const std::span<const rtm::vqvf> pose = skeletonPose.ModelPose;
      const std::array axes = {rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 0.0f, 1.0f)};
      for (std::size_t joint = 0; joint < pose.size(); ++joint) {
         const rtm::vector4f position = rtm::matrix_mul_point3(pose[joint].translation, poseWorld);
         if (parents[joint] != NoParent) {
            addLine(rtm::matrix_mul_point3(pose[parents[joint]].translation, poseWorld), position, s_BoneColor);
         }
         // The axes are measured in the skeleton's model space, as the joint lengths are, so
         // that a joint's own scale does not shrink them out of sight.
         const float axisLength = s_JointAxisScale * lengths[joint];
         for (std::size_t axis = 0; axis < axes.size(); ++axis) {
            const rtm::vector4f direction = rtm::quat_mul_vector3(axes[axis], pose[joint].rotation);
            const rtm::vector4f end = rtm::vector_add(rtm::vector_mul(direction, axisLength), pose[joint].translation);
            addLine(position, rtm::matrix_mul_point3(end, poseWorld), s_AxisColors[axis]);
         }
      }
   });
   for (const DebugLine& line : view.debugLines) {
      addLine(line.from, line.to, line.color);
   }
   if (vertices.empty()) {
      return;
   }

   ReserveBuffer(m_Device, vertexBuffer, vertices.size() * sizeof(LineVertex), {.usage = BufferUsage::Vertex, .isHostWritable = true});
   vertexBuffer->Write(std::as_bytes(std::span(vertices)));
   commandList.BindPipeline(m_LinesPipeline);
   commandList.PushConstants(LinesConstants{.viewProjection = ToFloat4x4(viewProjection)});
   commandList.BindVertexBuffer(*vertexBuffer);
   commandList.Draw(static_cast<uint32_t>(vertices.size()));
}


void
SceneRenderer::RenderEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region) {
   DrawEntityIds(scene, view, commandList, idTarget, depthTarget, region, {});
}


void
SceneRenderer::RenderEntityMask(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& maskTarget, const RenderTarget& depthTarget, const std::span<const Entity> entities) {
   std::vector<uint32_t> ids;
   ids.reserve(entities.size());
   for (const Entity entity : entities) {
      ids.push_back(entity.GetHandle() + 1);
   }
   std::ranges::sort(ids);
   const ScissorRect everything = {.width = maskTarget.GetWidth(), .height = maskTarget.GetHeight()};
   DrawEntityIds(scene, view, commandList, maskTarget, depthTarget, everything, ids);
}


void
SceneRenderer::DrawEntityIds(const Scene& scene, const SceneView& view, CommandList& commandList, const RenderTarget& idTarget, const RenderTarget& depthTarget, const ScissorRect& region, const std::span<const uint32_t> ids) {
   PKZL_PROFILE_FUNCTION();
   PKZL_PROFILE_GPU_SCOPE(commandList, "Entity IDs");
   PKZL_CORE_ASSERT(m_HasBegunFrame, "Call BeginFrame before rendering entity ids");
   EntityIdResources& resources = AcquireEntityIdResources();

   // The draws are gathered afresh rather than reusing those of the last Render, so that this
   // works on its own. Gathering walks the scene's meshes once, which is cheap next to drawing
   // them.
   GatherDraws(scene, view.position);

   const float aspectRatio = static_cast<float>(idTarget.GetWidth()) / static_cast<float>(idTarget.GetHeight());
   const rtm::matrix4x4f projection = CreatePerspectiveMatrix(view.verticalFov, aspectRatio, view.nearDistance);
   const ShadowPassConstants constants = {.viewProjection = ToFloat4x4(rtm::matrix_mul(view.viewMatrix, projection))};
   resources.constants.Write(std::as_bytes(std::span(&constants, 1)));

   // Clearing to 0 means "no entity". The clear value is given as floats, and 0.0 has the
   // same bits as the integer 0.
   commandList.BeginRendering({
      .colorTarget = &idTarget,
      .clearColor = Color{0.0f, 0.0f, 0.0f, 0.0f},
      .depthTarget = &depthTarget,
      .clearDepth = 0.0f,
   });
   // Fragments outside the region are discarded before they are shaded, so the pass costs
   // little more than transforming the vertices.
   commandList.SetScissor(region);

   const Pipeline* boundPipeline = nullptr;
   const GpuMesh* boundMesh = nullptr;
   const GpuMaterial* boundMaterial = nullptr;
   const auto draw = [&](const DrawItem& item) {
      if (!ids.empty() && !std::ranges::binary_search(ids, item.constants.entityId)) {
         return;
      }
      const GpuMaterial& material = *item.material;
      const Culling culling = material.isDoubleSided ? Culling::None : (item.isMirrored ? Culling::Front : Culling::Back);
      const Pipeline& pipeline = m_EntityIdPipelines[static_cast<std::size_t>(culling)];
      if (&pipeline != boundPipeline) {
         commandList.BindPipeline(pipeline);
         commandList.BindDescriptorSet(s_FrameSetIndex, resources.set);
         boundPipeline = &pipeline;
         boundMesh = nullptr;
         boundMaterial = nullptr;
      }
      if (boundMesh != item.mesh) {
         commandList.BindVertexBuffer(*item.vertexBuffer);
         commandList.BindIndexBuffer(item.mesh->indexBuffer, IndexType::UInt32);
         boundMesh = item.mesh;
      }
      if (boundMaterial != item.material) {
         commandList.BindDescriptorSet(s_MaterialSetIndex, material.descriptorSet);
         boundMaterial = item.material;
      }
      commandList.PushConstants(item.constants);
      commandList.DrawIndexed(item.submesh->indexCount, 1, item.submesh->firstIndex, static_cast<int32_t>(item.submesh->baseVertex + item.firstVertex));
   };
   for (const DrawItem& item : m_OpaqueItems) {
      draw(item);
   }
   for (const DrawItem& item : m_TransparentItems) {
      draw(item);
   }

   commandList.EndRendering();
}

}
