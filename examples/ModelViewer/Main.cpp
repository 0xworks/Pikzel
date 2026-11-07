// ModelViewer: imports a glTF model and draws it, with a camera that orbits it.
//
//    ModelViewer <model.gltf | model.glb> [--environment <panorama.hdr>] [--ev100 <exposure value>] [--show-cascades] [--d3d12]
//
// Left drag orbits, right or middle drag pans, and the mouse wheel zooms.
//
// The example shows the path from a source asset to the screen:
//
//  - the model is imported on the CPU into the engine's own representation (ModelData,
//    see Asset/GltfImporter.h), which knows nothing about the GPU;
//  - every mesh's vertices and indices go into one vertex buffer and one index buffer,
//    each submesh being a range of them, so geometry is bound once per frame;
//  - images become textures with full mip chains, sRGB or linear as the importer decided;
//  - each material becomes a small constant buffer and a descriptor set, created once;
//  - the node hierarchy is flattened into a list of draws, each with its world matrix,
//    computed once because nothing moves;
//  - glTF's alpha modes are honoured: opaque and cut-out (mask) surfaces are drawn first in
//    any order, as the depth buffer sorts them, then blended surfaces back to front;
//  - double-sided materials are drawn without culling, and mirrored nodes (negative scale)
//    with their winding reversed;
//  - surfaces are shaded with glTF's metallic-roughness BRDF (Pbr.slang), lit by the
//    model's own punctual lights and by image-based lighting from an environment: an HDR
//    panorama given with --environment, or else a simple sky with a sun;
//  - the brightest directional light casts shadows, from cascaded shadow maps fitted to the
//    camera's view each frame (--show-cascades tints each cascade a different colour);
//  - the brightest spot and point lights cast shadows too, from a perspective shadow map
//    per spot light and a cube of six per point light, rendered once at load time because
//    neither the lights nor the scene move;
//  - the environment is prepared with compute shaders at load time (Environment.h) and
//    drawn behind the model as a skybox;
//  - light is in photometric units, and a camera exposure value (EV100) turns it into
//    display values, chosen from the brightest light unless given with --ev100.
//
// See docs/Lighting.md for the lighting model.
//
// Sample models are not included in the repository. The Khronos glTF sample assets
// (https://github.com/KhronosGroup/glTF-Sample-Assets) are a good source; DamagedHelmet
// and Sponza are a useful pair, one a single detailed object and the other a scene.
//
// It runs on Vulkan by default. Pass --d3d12 to run on D3D12 instead (only available when
// the engine is built with PKZL_ENABLE_D3D12).

#include "Environment.h"

#include "Pikzel/Asset/GltfImporter.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Frustum.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Renderer/ShaderTypes.h"
#include "Pikzel/Renderer/ShadowCascades.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Renderer/Texture.h"

#include <rtm/matrix3x3f.h>
#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr float s_Pi = std::numbers::pi_v<float>;
constexpr float s_VerticalFov = s_Pi / 3.0f;

// Mirrors DrawConstants in Model.slang: the push constants.
struct DrawConstants {
   pk::Float4x4 model;
   pk::Float3x4 normalMatrix;
   uint32_t isMirrored;
};

static_assert(offsetof(DrawConstants, model) == 0);
static_assert(offsetof(DrawConstants, normalMatrix) == 64);
static_assert(offsetof(DrawConstants, isMirrored) == 112);
static_assert(sizeof(DrawConstants) == 116);

// Must match NO_SHADOW in Model.slang: no shadow-casting light, or a light without a shadow
// map.
constexpr uint32_t s_NoShadow = 0xFFFFFFFF;

// Mirrors LIGHT_TYPE_* in Pbr.slang.
enum class GpuLightType : uint32_t {
   Directional = 0,
   Point = 1,
   Spot = 2,
};

// Mirrors Light in Pbr.slang: one light in world space, with everything the shader needs
// precomputed. In a constant buffer array every element starts on a 16-byte row, so the
// struct is padded to a whole number of rows (64 bytes).
struct GpuLight {
   std::array<float, 3> position = {};
   float inverseRange = 0.0f;
   std::array<float, 3> direction = {0.0f, 0.0f, -1.0f};
   GpuLightType type = GpuLightType::Point;
   std::array<float, 3> intensity = {};
   float spotScale = 0.0f;
   float spotOffset = 1.0f;
   // Spot and point lights only: the light's layer in the spot light shadow maps, or its cube
   // in the point light shadow maps. s_NoShadow if it casts no shadows.
   uint32_t shadowIndex = s_NoShadow;
   std::array<float, 2> padding = {};
};

static_assert(offsetof(GpuLight, inverseRange) == 12);
static_assert(offsetof(GpuLight, direction) == 16);
static_assert(offsetof(GpuLight, type) == 28);
static_assert(offsetof(GpuLight, intensity) == 32);
static_assert(offsetof(GpuLight, spotScale) == 44);
static_assert(offsetof(GpuLight, spotOffset) == 48);
static_assert(offsetof(GpuLight, shadowIndex) == 52);
static_assert(sizeof(GpuLight) == 64);

// Must match MAX_LIGHTS in Model.slang. A fixed-size array in the frame constants is the
// simplest way to give the shader its lights, and plenty for single models. Scenes with
// many lights need them in a structured buffer, culled per screen tile or cluster.
constexpr std::size_t s_MaxLights = 16;

// The number of shadow cascades. Must match CASCADE_COUNT in Model.slang, which keeps
// per-cascade values in float4s, so it is at most 4.
constexpr uint32_t s_CascadeCount = 4;

// Each cascade's shadow map width and height in texels. Four 2048 x 2048 cascades cost 64 MB
// of 32-bit depth, the same as one 4096 x 4096 map, but put far more of it near the camera.
constexpr uint32_t s_ShadowMapSize = 2048;

// How the cascades' ranges are chosen, from uniform (0) to logarithmic (1). See
// ComputeCascadeSplits in ShadowCascades.h.
constexpr float s_CascadeLogarithmicWeight = 0.75f;

// How many spot and point lights can cast shadows; the brightest are chosen. Must match
// MAX_SPOT_SHADOWS in Model.slang, which keeps per-light values in float4s, so at most 4.
constexpr uint32_t s_MaxSpotShadows = 4;
constexpr uint32_t s_MaxPointShadows = 4;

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

// Mirrors FrameConstants in Model.slang.
struct FrameConstants {
   pk::Float4x4 viewProjection;
   std::array<pk::Float4x4, s_CascadeCount> cascadeViewProjections;
   std::array<float, s_CascadeCount> cascadeEnds = {};
   std::array<float, s_CascadeCount> cascadeNormalOffsets = {};
   std::array<pk::Float4x4, s_MaxSpotShadows> spotShadowViewProjections;
   std::array<float, s_MaxSpotShadows> spotShadowTexelScales = {};
   std::array<float, 3> cameraPosition = {};
   float exposure = 1.0f;
   std::array<float, 3> cameraForward = {};
   uint32_t lightCount = 0;
   uint32_t specularMipCount = 0;
   uint32_t shadowLightIndex = s_NoShadow;
   uint32_t isCascadeViewEnabled = 0;
   float pointShadowNear = 1.0f;
   std::array<GpuLight, s_MaxLights> lights = {};
};

static_assert(offsetof(FrameConstants, cascadeViewProjections) == 64);
static_assert(offsetof(FrameConstants, cascadeEnds) == 320);
static_assert(offsetof(FrameConstants, cascadeNormalOffsets) == 336);
static_assert(offsetof(FrameConstants, spotShadowViewProjections) == 352);
static_assert(offsetof(FrameConstants, spotShadowTexelScales) == 608);
static_assert(offsetof(FrameConstants, cameraPosition) == 624);
static_assert(offsetof(FrameConstants, exposure) == 636);
static_assert(offsetof(FrameConstants, cameraForward) == 640);
static_assert(offsetof(FrameConstants, lightCount) == 652);
static_assert(offsetof(FrameConstants, specularMipCount) == 656);
static_assert(offsetof(FrameConstants, shadowLightIndex) == 660);
static_assert(offsetof(FrameConstants, isCascadeViewEnabled) == 664);
static_assert(offsetof(FrameConstants, pointShadowNear) == 668);
static_assert(offsetof(FrameConstants, lights) == 672);
static_assert(sizeof(FrameConstants) == 672 + sizeof(GpuLight) * s_MaxLights);

// Mirrors ShadowPassConstants in Model.slang: what the shadow pass needs to render one
// shadow map (a cascade, a spot light's map, or a face of a point light's cube).
struct ShadowPassConstants {
   pk::Float4x4 viewProjection;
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
};

// Mirrors SkyboxConstants in Skybox.slang: the skybox pipeline's push constants.
struct SkyboxConstants {
   pk::Float4x4 inverseViewProjection;
   float exposure = 1.0f;
};

static_assert(offsetof(SkyboxConstants, exposure) == 64);
static_assert(sizeof(SkyboxConstants) == 68);

// Mirrors MaterialConstants in Model.slang.
struct MaterialConstants {
   std::array<float, 4> baseColorFactor;
   std::array<float, 3> emissiveFactor;
   float metallicFactor;
   float roughnessFactor;
   float occlusionStrength;
   float alphaCutoff;
   float normalScale;
};

static_assert(offsetof(MaterialConstants, baseColorFactor) == 0);
static_assert(offsetof(MaterialConstants, emissiveFactor) == 16);
static_assert(offsetof(MaterialConstants, metallicFactor) == 28);
static_assert(offsetof(MaterialConstants, roughnessFactor) == 32);
static_assert(offsetof(MaterialConstants, occlusionStrength) == 36);
static_assert(offsetof(MaterialConstants, alphaCutoff) == 40);
static_assert(offsetof(MaterialConstants, normalScale) == 44);
static_assert(sizeof(MaterialConstants) == 48);

// Positions of the material descriptor set's ranges (see CreatePipeline), which is how
// DescriptorSet refers to them.
enum MaterialBinding : uint32_t {
   MaterialBindingConstants,
   MaterialBindingBaseColor,
   MaterialBindingMetallicRoughness,
   MaterialBindingOcclusion,
   MaterialBindingEmissive,
   MaterialBindingNormal,
   MaterialBindingSampler,
};

// Positions of the descriptor sets in the pipeline layout (see CreatePipeline). The shadow
// pipelines use the same positions.
constexpr uint32_t s_FrameSetIndex = 0;
constexpr uint32_t s_MaterialSetIndex = 1;


constexpr std::string_view s_Usage = "Usage: ModelViewer <model.gltf | model.glb> [--environment <panorama.hdr>] [--ev100 <exposure value>] [--show-cascades] [--d3d12]";


struct Options {
   std::filesystem::path modelPath;
   pk::GraphicsApi api = pk::GraphicsApi::Vulkan;
   // Empty to choose one from the scene's lights.
   std::optional<float> ev100;
   // An HDR panorama to light the model with. Empty for a simple sky and a sun.
   std::filesystem::path environmentPath;
   // Tint each shadow cascade a different colour, to show where they begin and end.
   bool isCascadeViewEnabled = false;
};


Options ParseOptions(const std::span<char*> arguments) {
   Options options;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      if (argument == "--d3d12") {
         options.api = pk::GraphicsApi::D3D12;
      } else if (argument == "--show-cascades") {
         options.isCascadeViewEnabled = true;
      } else if (argument == "--environment") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--environment needs a file. {}", s_Usage));
         }
         options.environmentPath = arguments[++i];
      } else if (argument == "--ev100") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--ev100 needs a value. {}", s_Usage));
         }
         const std::string_view value = arguments[++i];
         float ev100 = 0.0f;
         const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), ev100);
         if (error != std::errc() || end != value.data() + value.size()) {
            throw std::runtime_error(std::format("'{}' is not a number. {}", value, s_Usage));
         }
         options.ev100 = ev100;
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option '{}'. {}", argument, s_Usage));
      } else {
         options.modelPath = argument;
      }
   }
   if (options.modelPath.empty()) {
      throw std::runtime_error(std::string(s_Usage));
   }
   return options;
}


// A camera that circles a target point: yaw turns it around the vertical axis, pitch tilts
// it up and down, and distance moves it in and out.
class OrbitCamera {
public:
   OrbitCamera(const rtm::vector4f& target, const float distance)
   : m_Target(target), m_Distance(distance), m_MinDistance(distance * 1e-4f) {}

   void Update(pk::Window& window) {
      const pk::CursorPosition cursor = window.GetCursorPosition();
      const auto deltaX = static_cast<float>(cursor.x - m_LastCursor.x);
      const auto deltaY = static_cast<float>(cursor.y - m_LastCursor.y);
      m_LastCursor = cursor;

      if (window.IsMouseButtonDown(pk::MouseButton::Left)) {
         constexpr float radiansPerPixel = 0.005f;
         m_Yaw -= deltaX * radiansPerPixel;
         // Stop short of straight up or down, where the view direction would be parallel
         // to the up vector and the look-at matrix undefined.
         constexpr float pitchLimit = 0.49f * s_Pi;
         m_Pitch = std::clamp(m_Pitch + deltaY * radiansPerPixel, -pitchLimit, pitchLimit);
      }

      if (window.IsMouseButtonDown(pk::MouseButton::Right) || window.IsMouseButtonDown(pk::MouseButton::Middle)) {
         // Move the target so that the point under the cursor follows it. At the target's
         // distance the view is 2 * distance * tan(fov / 2) high, spread over the window's
         // height in pixels.
         const float windowHeight = static_cast<float>(std::max(window.GetFramebufferSize().height, 1u));
         const float worldPerPixel = 2.0f * m_Distance * std::tan(s_VerticalFov / 2.0f) / windowHeight;
         const auto forward = GetForward();
         const auto right = rtm::vector_normalize3(rtm::vector_cross3(forward, rtm::vector_set(0.0f, 1.0f, 0.0f)));
         const auto up = rtm::vector_cross3(right, forward);
         // Screen y grows downwards, world up is the other way.
         m_Target = rtm::vector_add(m_Target, rtm::vector_mul(right, -deltaX * worldPerPixel));
         m_Target = rtm::vector_add(m_Target, rtm::vector_mul(up, deltaY * worldPerPixel));
      }

      // Each notch moves a fixed fraction of the way in or out, so zooming feels the same
      // whatever the distance.
      const auto scroll = static_cast<float>(window.ConsumeScrollDelta());
      m_Distance = std::max(m_Distance * std::pow(0.85f, scroll), m_MinDistance);
   }

   rtm::vector4f GetPosition() const {
      const float cosPitch = std::cos(m_Pitch);
      const auto offset = rtm::vector_set(cosPitch * std::sin(m_Yaw), std::sin(m_Pitch), cosPitch * std::cos(m_Yaw));
      return rtm::vector_add(m_Target, rtm::vector_mul(offset, m_Distance));
   }

   rtm::vector4f GetForward() const {
      return rtm::vector_normalize3(rtm::vector_sub(m_Target, GetPosition()));
   }

   rtm::matrix4x4f GetViewMatrix() const {
      return pk::CreateLookAtMatrix(GetPosition(), m_Target, rtm::vector_set(0.0f, 1.0f, 0.0f));
   }

private:
   rtm::vector4f m_Target;
   float m_Distance = 1.0f;
   float m_MinDistance = 0.0f;
   float m_Yaw = 0.6f;
   float m_Pitch = 0.35f;
   pk::CursorPosition m_LastCursor;
};


// A material's GPU resources, and the pipeline state it needs.
struct GpuMaterial {
   pk::Buffer constants;
   pk::DescriptorSet descriptorSet;
   bool isBlended = false;
   bool isAlphaTested = false;
   bool isDoubleSided = false;
};


// One submesh to draw, at one place in the scene.
struct DrawItem {
   DrawConstants constants;
   const pk::SubmeshData* submesh = nullptr;
   uint32_t material = 0;
   // Drawn with front and back faces swapped, because its transform is a mirror image.
   bool isMirrored = false;
   // A sphere around the submesh's bounds in world space: its centre sorts blended draws,
   // and the whole sphere decides which shadow cascades it is drawn into.
   std::array<float, 3> center = {};
   float radius = 0.0f;
};


// Everything to draw, the box around it in world space, and the lights.
struct Scene {
   std::vector<DrawItem> items;
   pk::BoundingBox bounds;
   std::vector<GpuLight> lights;
};


// Which way triangles are culled. Index into the pipeline table.
enum class Culling : uint8_t {
   Back,
   Front,
   None,
};

constexpr std::size_t s_CullingCount = 3;

constexpr pk::CullMode s_CullModes[s_CullingCount] = {pk::CullMode::Back, pk::CullMode::Front, pk::CullMode::None};


// The layout of pk::MeshVertex, in the order of the shader's vertex input locations.
const std::vector<pk::VertexAttribute> s_VertexAttributes = {
   {.location = 0, .semanticName = "POSITION", .format = pk::Format::RGB32Float, .offset = offsetof(pk::MeshVertex, position)},
   {.location = 1, .semanticName = "NORMAL", .format = pk::Format::RGB32Float, .offset = offsetof(pk::MeshVertex, normal)},
   {.location = 2, .semanticName = "TEXCOORD", .semanticIndex = 0, .format = pk::Format::RG32Float, .offset = offsetof(pk::MeshVertex, uv)},
   {.location = 3, .semanticName = "TANGENT", .format = pk::Format::RGBA32Float, .offset = offsetof(pk::MeshVertex, tangent)},
};


// s_MaterialSetIndex: material constants b0, textures t0-t4 and sampler s0, in space2, in
// the order of MaterialBinding. The main and shadow pipelines both use this layout, so one
// descriptor set per material serves both.
pk::DescriptorSetLayout GetMaterialSetLayout() {
   return {
      .registerSpace = 2,
      .ranges = {
         {.type = pk::DescriptorType::ConstantBuffer, .baseRegister = 0},
         {.type = pk::DescriptorType::Texture, .baseRegister = 0},
         {.type = pk::DescriptorType::Texture, .baseRegister = 1},
         {.type = pk::DescriptorType::Texture, .baseRegister = 2},
         {.type = pk::DescriptorType::Texture, .baseRegister = 3},
         {.type = pk::DescriptorType::Texture, .baseRegister = 4},
         {.type = pk::DescriptorType::Sampler, .baseRegister = 0},
      },
   };
}


pk::Pipeline CreatePipeline(pk::GraphicsDevice& device, const pk::SwapChain& swapChain, const pk::Shader& vertexShader, const pk::Shader& fragmentShader, const bool isBlended, const Culling culling) {
   return pk::Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .vertexAttributes = s_VertexAttributes,
         .vertexStride = sizeof(pk::MeshVertex),
         .descriptorSets = {
            // s_FrameSetIndex: per-frame constants b0, the environment maps t0-t2, the shadow
            // maps t3-t5 (cascades, spot lights, point lights), the environment sampler s0
            // and the shadow maps' comparison sampler s1, in space1, in the order of
            // FrameBinding.
            {
               .registerSpace = 1,
               .ranges = {
                  {.type = pk::DescriptorType::ConstantBuffer, .baseRegister = 0},
                  {.type = pk::DescriptorType::Texture, .baseRegister = 0},
                  {.type = pk::DescriptorType::Texture, .baseRegister = 1},
                  {.type = pk::DescriptorType::Texture, .baseRegister = 2},
                  {.type = pk::DescriptorType::Texture, .baseRegister = 3},
                  {.type = pk::DescriptorType::Texture, .baseRegister = 4},
                  {.type = pk::DescriptorType::Texture, .baseRegister = 5},
                  {.type = pk::DescriptorType::Sampler, .baseRegister = 0},
                  {.type = pk::DescriptorType::Sampler, .baseRegister = 1},
               },
            },
            GetMaterialSetLayout(),
         },
         .pushConstantsSize = sizeof(DrawConstants),
         .cullMode = s_CullModes[static_cast<std::size_t>(culling)],
         .blendMode = isBlended ? pk::BlendMode::Alpha : pk::BlendMode::Opaque,
         .colorFormat = swapChain.GetFormat(),
         .depthFormat = swapChain.GetDepthFormat(),
         // Blended surfaces are tested against the depth buffer, so opaque surfaces hide
         // them, but do not write to it: a blended surface must not hide what is behind it.
         .isDepthWriteEnabled = !isBlended,
      }
   );
}


// A pipeline that renders one shadow map (a cascade, or a local light's map or cube face):
// depth only, from the light. Alpha-tested
// materials need a fragment shader to discard their holes; everything else needs none (see
// the shadow pass in Model.slang).
//
// Its frame set holds only the cascade's ShadowPassConstants (b1), not the frame constants
// or the shadow map: a texture cannot be rendered into and read in the same pass. The
// material set is the main pipelines' own, so materials need no second descriptor set.
pk::Pipeline CreateShadowPipeline(pk::GraphicsDevice& device, const pk::Shader& vertexShader, const pk::Shader* fragmentShader, const Culling culling) {
   return pk::Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = fragmentShader,
         // Position and texture coordinates, which is all ShadowVertexInput declares. The
         // stride is still the whole vertex.
         .vertexAttributes = {s_VertexAttributes[0], s_VertexAttributes[2]},
         .vertexStride = sizeof(pk::MeshVertex),
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = pk::DescriptorType::ConstantBuffer, .baseRegister = 1}}},
            GetMaterialSetLayout(),
         },
         .pushConstantsSize = sizeof(DrawConstants),
         // The same culling as the main pass. Culling front faces instead, so that only
         // back faces reach the shadow map, is an old trick against acne on lit surfaces,
         // but it fails for open meshes and moves the acne to the shadowed side.
         .cullMode = s_CullModes[static_cast<std::size_t>(culling)],
         .depthFormat = pk::Format::D32Float,
         // Push depths away from the light, in proportion to how steeply the surface's depth
         // changes across a texel, against shadow acne (see DepthBias and Model.slang). The
         // constant term is left at 0: with a float depth buffer its unit, the smallest
         // representable step, is far too small to matter at the depths an orthographic
         // projection produces.
         .depthBias = {.slope = -2.0f},
      }
   );
}


std::vector<pk::Texture> CreateTextures(pk::GraphicsDevice& device, const pk::ModelData& model) {
   std::vector<pk::Texture> textures;
   textures.reserve(model.images.size());
   for (const pk::ImageData& image : model.images) {
      const auto format = image.colorSpace == pk::ColorSpace::Srgb ? pk::Format::RGBA8Srgb : pk::Format::RGBA8Unorm;
      textures.emplace_back(device, pk::TextureSettings{.width = image.width, .height = image.height, .format = format, .mipCount = image.mipCount}, image.texels);
   }
   return textures;
}


// Creates the GPU side of every material, plus glTF's default material (white, opaque,
// single-sided) at the end, for submeshes that have none.
std::vector<GpuMaterial> CreateMaterials(pk::GraphicsDevice& device, const pk::Pipeline& pipeline, const pk::ModelData& model, const std::vector<pk::Texture>& textures, const pk::Texture& whiteTexture, const pk::Sampler& sampler) {
   std::vector<pk::MaterialData> materials = model.materials;
   materials.emplace_back().name = "default";

   std::vector<GpuMaterial> gpuMaterials;
   gpuMaterials.reserve(materials.size());
   for (const pk::MaterialData& material : materials) {
      // Only cut-out materials discard fragments. For the others a cutoff of 0 never does,
      // whatever the texture's alpha.
      const MaterialConstants constants = {
         .baseColorFactor = material.baseColorFactor,
         .emissiveFactor = material.emissiveFactor,
         .metallicFactor = material.metallicFactor,
         .roughnessFactor = material.roughnessFactor,
         .occlusionStrength = material.occlusionImage ? material.occlusionStrength : 0.0f,
         .alphaCutoff = material.alphaMode == pk::AlphaMode::Mask ? material.alphaCutoff : 0.0f,
         // Without a normal map, a scale of 0 makes the white placeholder decode to the
         // unperturbed surface normal (see Model.slang).
         .normalScale = material.normalImage ? material.normalScale : 0.0f,
      };

      GpuMaterial& gpuMaterial = gpuMaterials.emplace_back(GpuMaterial{
         .constants = pk::Buffer(device, pk::BufferUsage::Constant, std::as_bytes(std::span(&constants, 1))),
         .descriptorSet = pk::DescriptorSet(device, pipeline, s_MaterialSetIndex),
         .isBlended = material.alphaMode == pk::AlphaMode::Blend,
         .isAlphaTested = material.alphaMode == pk::AlphaMode::Mask,
         .isDoubleSided = material.isDoubleSided,
      });
      // A missing texture is replaced by white, which leaves its factor unchanged. White is
      // 1.0 whether the texture is read as sRGB or linear, so one placeholder serves both.
      const auto textureOrWhite = [&](const std::optional<uint32_t> image) -> const pk::Texture& {
         return image ? textures[*image] : whiteTexture;
      };
      pk::DescriptorSet& set = gpuMaterial.descriptorSet;
      set.SetConstantBuffer(MaterialBindingConstants, gpuMaterial.constants);
      set.SetTexture(MaterialBindingBaseColor, textureOrWhite(material.baseColorImage));
      set.SetTexture(MaterialBindingMetallicRoughness, textureOrWhite(material.metallicRoughnessImage));
      set.SetTexture(MaterialBindingOcclusion, textureOrWhite(material.occlusionImage));
      set.SetTexture(MaterialBindingEmissive, textureOrWhite(material.emissiveImage));
      set.SetTexture(MaterialBindingNormal, textureOrWhite(material.normalImage));
      set.SetSampler(MaterialBindingSampler, sampler);
   }
   return gpuMaterials;
}


// The axis-aligned box, in world space, around a box in local space. Each corner is
// transformed, since a rotated box is no longer axis-aligned.
pk::BoundingBox TransformBounds(const pk::BoundingBox& bounds, const rtm::matrix3x4f& world) {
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


// Places a light at a node, converting it into the form the shader reads.
GpuLight ToGpuLight(const pk::LightData& light, const rtm::matrix3x4f& world) {
   GpuLight gpuLight;
   rtm::vector_store3(world.w_axis, gpuLight.position.data());
   // glTF lights shine down their node's -Z axis. With row vectors, the matrix's z_axis row
   // is where the local Z axis ends up. It is normalised because the node may be scaled;
   // glTF says scale moves a light but changes none of its properties.
   rtm::vector_store3(rtm::vector_normalize3(rtm::vector_neg(world.z_axis)), gpuLight.direction.data());

   for (std::size_t i = 0; i < 3; ++i) {
      gpuLight.intensity[i] = light.color[i] * light.intensity;
   }
   gpuLight.inverseRange = light.range ? 1.0f / *light.range : 0.0f;

   switch (light.type) {
      case pk::LightType::Directional:
         gpuLight.type = GpuLightType::Directional;
         break;
      case pk::LightType::Point:
         gpuLight.type = GpuLightType::Point;
         break;
      case pk::LightType::Spot: {
         gpuLight.type = GpuLightType::Spot;
         // The cone falls off linearly in the cosine of the angle from the axis: 0 at the
         // outer angle, 1 at the inner angle. The shader evaluates cosAngle * scale + offset,
         // so precomputing scale and offset saves it two cosines and a division per pixel.
         const float cosOuter = std::cos(light.outerConeAngle);
         const float cosInner = std::cos(light.innerConeAngle);
         gpuLight.spotScale = 1.0f / std::max(cosInner - cosOuter, 1e-4f);
         gpuLight.spotOffset = -cosOuter * gpuLight.spotScale;
         break;
      }
   }
   return gpuLight;
}


// Flattens the node hierarchy into one draw per submesh instance, and collects the lights.
Scene BuildScene(const pk::ModelData& model) {
   const auto defaultMaterial = static_cast<uint32_t>(model.materials.size());
   const auto worldTransforms = pk::ComputeWorldTransforms(model);

   Scene scene;
   scene.bounds = {rtm::vector_set(std::numeric_limits<float>::max()), rtm::vector_set(std::numeric_limits<float>::lowest())};
   for (std::size_t nodeIndex = 0; nodeIndex < model.nodes.size(); ++nodeIndex) {
      const pk::NodeData& node = model.nodes[nodeIndex];
      const rtm::matrix3x4f& world = worldTransforms[nodeIndex];
      if (node.light) {
         scene.lights.push_back(ToGpuLight(model.lights[*node.light], world));
      }
      if (!node.mesh) {
         continue;
      }

      // The determinant of the 3x3 part says how the transform changes volumes: zero means
      // it flattens the mesh (glTF uses a zero scale to hide nodes), and negative means it
      // mirrors it. A mirror image reverses the winding of every triangle, so front faces
      // appear clockwise on screen and the culling must be swapped.
      const rtm::matrix3x3f linear = rtm::matrix_set(world.x_axis, world.y_axis, world.z_axis);
      const float determinant = rtm::scalar_cast(rtm::matrix_determinant(linear));
      if (std::abs(determinant) < std::numeric_limits<float>::min()) {
         continue;
      }

      // Normals must be transformed by the inverse transpose of the linear part, which
      // equals the linear part itself only for rotations and uniform scales.
      const rtm::matrix3x3f normalMatrix = rtm::matrix_transpose(rtm::matrix_inverse(linear));

      const bool isMirrored = determinant < 0.0f;
      const DrawConstants constants = {
         .model = pk::ToFloat4x4(rtm::matrix_cast(world)),
         .normalMatrix = pk::ToFloat3x4(normalMatrix),
         .isMirrored = isMirrored ? 1u : 0u,
      };

      for (const pk::SubmeshData& submesh : model.meshes[*node.mesh].submeshes) {
         const pk::BoundingBox bounds = TransformBounds(submesh.bounds, world);
         scene.bounds.min = rtm::vector_min(scene.bounds.min, bounds.min);
         scene.bounds.max = rtm::vector_max(scene.bounds.max, bounds.max);

         DrawItem& item = scene.items.emplace_back(DrawItem{
            .constants = constants,
            .submesh = &submesh,
            .material = submesh.material.value_or(defaultMaterial),
            .isMirrored = isMirrored,
         });
         rtm::vector_store3(rtm::vector_mul(rtm::vector_add(bounds.min, bounds.max), 0.5f), item.center.data());
         item.radius = 0.5f * rtm::vector_length3(rtm::vector_sub(bounds.max, bounds.min));
      }
   }

   if (scene.items.empty()) {
      // Nothing to draw: frame a unit box around the origin.
      scene.bounds = {rtm::vector_set(-1.0f), rtm::vector_set(1.0f)};
   }
   return scene;
}


// Reference values for the default lighting, used when there is no HDR panorama. Direct
// midday sunlight is around 100,000 lux. A clear sky's luminance is roughly 6% of the sun's
// illuminance (in candela per square metre against lux), and light bounced up from the
// ground a few percent.
constexpr float s_SunIlluminance = 100'000.0f;
constexpr float s_SkyFraction = 0.06f;
constexpr float s_GroundFraction = 0.02f;


// Roughly how much light one light delivers to the scene, in lux: what an incident light
// meter held in the scene would read. Point and spot lights are measured at the scene's
// radius, a crude but serviceable stand-in for "where the subject is".
float EstimateIlluminance(const GpuLight& light, const float sceneRadius) {
   const float intensity = std::ranges::max(light.intensity);
   if (light.type == GpuLightType::Directional) {
      return intensity;
   }
   return intensity / (sceneRadius * sceneRadius);
}


// The illuminance, in lux, that an HDR panorama delivers to a horizontal surface facing up:
// the integral of L cos(theta) over the upper hemisphere, summed over the panorama's texels.
// Texel values are taken as luminance in candela per square metre (the photometric
// luminance of linear RGB is 0.2126 R + 0.7152 G + 0.0722 B).
//
// In an equirectangular image every row spans the same angle of latitude, but rows near the
// poles cover less of the sphere: a texel's solid angle is (2 pi / width) (pi / height)
// sin(theta), where theta is the angle from straight up.
float EstimateEnvironmentIlluminance(const pk::HdrImageData& image) {
   constexpr float pi = std::numbers::pi_v<float>;
   const float texelAngle = (2.0f * pi / static_cast<float>(image.width)) * (pi / static_cast<float>(image.height));
   double illuminance = 0.0;
   for (uint32_t y = 0; y < image.height / 2; ++y) {
      const float theta = (static_cast<float>(y) + 0.5f) / static_cast<float>(image.height) * pi;
      const float weight = std::cos(theta) * std::sin(theta) * texelAngle;
      for (uint32_t x = 0; x < image.width; ++x) {
         const float* texel = &image.texels[(static_cast<std::size_t>(y) * image.width + x) * 4];
         illuminance += (0.2126f * texel[0] + 0.7152f * texel[1] + 0.0722f * texel[2]) * weight;
      }
   }
   return static_cast<float>(illuminance);
}


// Fills in the lights and exposure of the frame constants, and returns the reference
// illuminance exposure was chosen for. A model without lights, lit by the default sky
// rather than a panorama, gets a sun. (A panorama brings its own sun, if it has one.)
//
// Exposure
// --------
// Scene values are physical: a white wall in sunlight reflects about 30,000 candela per
// square metre, and one lit by a desk lamp perhaps 30. A display shows 0 to 1. Like a
// camera, the renderer needs an exposure that maps the scene's range onto the display's.
// The engine uses photographers' terms, following Lagarde and de Rousiers 2014 ("Moving
// Frostbite to Physically Based Rendering"):
//
//  - An exposure value at ISO 100, EV100, sums up a camera's aperture and shutter time.
//    Each step of 1 halves the light reaching the sensor. A sunny day is about EV100 15, a
//    lit room about 7.
//  - The luminance that just saturates the sensor, displayed as white, is
//    Lmax = 1.2 * 2^EV100 (from the ISO standard for saturation-based sensitivity), so
//    exposure = 1 / Lmax.
//  - A camera's incident light meter picks EV100 = log2(E * 100 / C) for illuminance E,
//    with calibration constant C = 250. A white diffuse surface under E (luminance E / pi)
//    then shows at (E / pi) / (1.2 * E * 100 / 250), about 0.66, comfortably below white.
//
// The reference illuminance is the most any one source delivers: a light, or the
// environment.
float SetUpLighting(FrameConstants& frameConstants, std::vector<GpuLight> lights, const float sceneRadius, const std::optional<float> environmentIlluminance, const std::optional<float> ev100Override) {
   if (lights.empty() && !environmentIlluminance) {
      GpuLight sun;
      sun.type = GpuLightType::Directional;
      // From high in the sky and to one side, so that faces pointing different ways are lit
      // differently.
      rtm::vector_store3(rtm::vector_normalize3(rtm::vector_set(-0.4f, -0.8f, -0.45f)), sun.direction.data());
      // Slightly warm, as sunlight looks next to the bluish sky.
      sun.intensity = {s_SunIlluminance, s_SunIlluminance * 0.96f, s_SunIlluminance * 0.9f};
      lights.push_back(sun);
      PKZL_LOG_INFO("The model has no lights. Lighting it with a sun of {:.0f} lux.", s_SunIlluminance);
   }
   if (lights.size() > s_MaxLights) {
      PKZL_LOG_WARN("The model has {} lights. Only the first {} are used.", lights.size(), s_MaxLights);
      lights.resize(s_MaxLights);
   }
   std::ranges::copy(lights, frameConstants.lights.begin());
   frameConstants.lightCount = static_cast<uint32_t>(lights.size());

   float referenceIlluminance = environmentIlluminance.value_or(0.0f);
   for (const GpuLight& light : lights) {
      referenceIlluminance = std::max(referenceIlluminance, EstimateIlluminance(light, sceneRadius));
   }
   // Lights of zero intensity would leave nothing to expose for.
   referenceIlluminance = std::max(referenceIlluminance, 1e-3f);

   constexpr float meterCalibration = 250.0f;
   const float ev100 = ev100Override.value_or(std::log2(referenceIlluminance * 100.0f / meterCalibration));
   frameConstants.exposure = 1.0f / (1.2f * std::exp2(ev100));
   PKZL_LOG_INFO("{} light(s), exposure EV100 {:.1f}{}", lights.size(), ev100, ev100Override ? "" : " (pass --ev100 to change it)");
   return referenceIlluminance;
}


// Chooses the light that casts shadows, the brightest directional light, and records it in
// the frame constants. Without a directional light, shadowLightIndex keeps s_NoShadow.
void SetUpShadowLight(FrameConstants& frameConstants) {
   float brightest = 0.0f;
   for (uint32_t i = 0; i < frameConstants.lightCount; ++i) {
      const GpuLight& light = frameConstants.lights[i];
      if (light.type == GpuLightType::Directional && std::ranges::max(light.intensity) > brightest) {
         frameConstants.shadowLightIndex = i;
         brightest = std::ranges::max(light.intensity);
      }
   }
   if (frameConstants.shadowLightIndex == s_NoShadow) {
      PKZL_LOG_INFO("No directional light, so no shadows");
   }
}


// One depth-only pass that renders a spot light's shadow map, or one face of a point light's
// cube.
struct LocalShadowPass {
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
   std::vector<LocalShadowPass> passes;
   uint32_t spotCount = 0;
   uint32_t pointCount = 0;
};


// Chooses the spot and point lights that cast shadows, the brightest of each type up to
// s_MaxSpotShadows and s_MaxPointShadows, and works out the passes that render their shadow
// maps. Records each chosen light's shadowIndex and the shaders' shadow parameters in the
// frame constants.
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
LocalShadows SetUpLocalShadows(FrameConstants& frameConstants, const float sceneRadius) {
   const float nearDistance = sceneRadius * 1e-3f;
   frameConstants.pointShadowNear = nearDistance;

   // Light indices by brightness, brightest first.
   std::vector<uint32_t> order(frameConstants.lightCount);
   for (uint32_t i = 0; i < frameConstants.lightCount; ++i) {
      order[i] = i;
   }
   std::ranges::stable_sort(order, [&](const uint32_t a, const uint32_t b) {
      return std::ranges::max(frameConstants.lights[a].intensity) > std::ranges::max(frameConstants.lights[b].intensity);
   });

   LocalShadows shadows;
   uint32_t skipped = 0;
   for (const uint32_t i : order) {
      GpuLight& light = frameConstants.lights[i];
      const rtm::vector4f position = rtm::vector_load3(light.position.data());
      const float range = light.inverseRange > 0.0f ? 1.0f / light.inverseRange : std::numeric_limits<float>::infinity();

      if (light.type == GpuLightType::Spot) {
         if (shadows.spotCount == s_MaxSpotShadows) {
            ++skipped;
            continue;
         }
         // The outer angle, recovered from the cone falloff: it is where cosAngle * scale +
         // offset reaches 0.
         const float outerAngle = std::acos(std::clamp(-light.spotOffset / light.spotScale, -1.0f, 1.0f));
         if (outerAngle > s_MaxSpotShadowAngle) {
            PKZL_LOG_WARN("A spot light's cone is {:.0f} degrees wide; its shadows cover only the middle {:.0f}", 2.0f * outerAngle * 180.0f / s_Pi, 2.0f * s_MaxSpotShadowAngle * 180.0f / s_Pi);
         }
         const float halfAngle = std::min(outerAngle, s_MaxSpotShadowAngle);

         const rtm::vector4f direction = rtm::vector_load3(light.direction.data());
         const rtm::vector4f up = std::abs(rtm::vector_get_y(direction)) < 0.99f ? rtm::vector_set(0.0f, 1.0f, 0.0f) : rtm::vector_set(0.0f, 0.0f, 1.0f);
         const rtm::matrix4x4f view = pk::CreateLookAtMatrix(position, rtm::vector_add(position, direction), up);
         const rtm::matrix4x4f projection = pk::CreatePerspectiveMatrix(2.0f * halfAngle, 1.0f, nearDistance);
         const rtm::matrix4x4f viewProjection = rtm::matrix_mul(view, projection);

         const uint32_t index = shadows.spotCount++;
         light.shadowIndex = index;
         frameConstants.spotShadowViewProjections[index] = pk::ToFloat4x4(viewProjection);
         // At distance 1 the map is 2 * tan(halfAngle) across, spread over its texels.
         frameConstants.spotShadowTexelScales[index] = 2.0f * std::tan(halfAngle) / static_cast<float>(s_SpotShadowMapSize);
         shadows.passes.push_back({.viewProjection = viewProjection, .lightPosition = position, .range = range, .layer = index});
      } else if (light.type == GpuLightType::Point) {
         if (shadows.pointCount == s_MaxPointShadows) {
            ++skipped;
            continue;
         }
         const uint32_t index = shadows.pointCount++;
         light.shadowIndex = index;
         const rtm::matrix4x4f projection = pk::CreatePerspectiveMatrix(s_Pi / 2.0f, 1.0f, nearDistance);
         for (uint32_t face = 0; face < 6; ++face) {
            const rtm::matrix4x4f viewProjection = rtm::matrix_mul(pk::CreateCubeFaceViewMatrix(position, face), projection);
            shadows.passes.push_back({.viewProjection = viewProjection, .lightPosition = position, .range = range, .layer = 6 * index + face, .isPointLight = true, .isMirrored = true});
         }
      }
   }

   if (shadows.spotCount + shadows.pointCount > 0) {
      PKZL_LOG_INFO("{} spot and {} point light(s) cast shadows{}", shadows.spotCount, shadows.pointCount, skipped > 0 ? std::format("; {} dimmer one(s) do not", skipped) : "");
   }
   return shadows;
}


// Fits the shadow cascades to the camera's current view, filling in the cascade fields of
// the frame constants, and returns them for culling the shadow pass's draws. See
// ShadowCascades.h for how a cascade is fitted.
//
// Only the part of the view that the model can occupy needs shadows: from where its bounding
// box begins along the view direction to where it ends. The cascades split that range, not
// a fixed shadow distance, which gives the most resolution whether the camera is inside
// the model or looking at it from afar. The box is used rather than the bounding sphere
// because it is much tighter around flat or long models: looking down on a building, the
// sphere would reach far above the roof and give the nearest cascades empty air.
//
// A game would more often use a fixed distance, beyond which shadows fade out, since its
// world has no single bounding box. Tighter still is to read the nearest and farthest
// depths actually visible back from the depth buffer ("sample distribution shadow maps").
//
// Shadows can also be cast by anything in the model, so the caster sphere is the model's
// bounding sphere.
std::array<pk::ShadowCascade, s_CascadeCount> UpdateShadowCascades(FrameConstants& frameConstants, const rtm::vector4f& cameraPosition, const rtm::vector4f& cameraForward, const float aspectRatio, const float nearDistance, const pk::BoundingBox& bounds, const float radius) {
   // How far the box extends along the view direction either side of its centre: the sum of
   // its half-extents, each weighted by how closely the view direction follows that axis.
   const rtm::vector4f center = rtm::vector_mul(rtm::vector_add(bounds.min, bounds.max), 0.5f);
   const rtm::vector4f halfExtent = rtm::vector_mul(rtm::vector_sub(bounds.max, bounds.min), 0.5f);
   const float extentAlongView = rtm::vector_dot3(rtm::vector_abs(cameraForward), halfExtent);
   const float centerDistance = rtm::vector_dot3(rtm::vector_sub(center, cameraPosition), cameraForward);
   const float shadowNear = std::max(centerDistance - extentAlongView, nearDistance);
   const float shadowFar = std::max(centerDistance + extentAlongView, shadowNear * 2.0f);
   const std::vector<float> splits = pk::ComputeCascadeSplits(shadowNear, shadowFar, s_CascadeCount, s_CascadeLogarithmicWeight);

   std::array<pk::ShadowCascade, s_CascadeCount> cascades;
   for (uint32_t i = 0; i < s_CascadeCount; ++i) {
      const pk::ShadowCascade& cascade = cascades[i] = pk::FitShadowCascade({
         .cameraPosition = cameraPosition,
         .cameraForward = cameraForward,
         .verticalFov = s_VerticalFov,
         .aspectRatio = aspectRatio,
         .nearDistance = splits[i],
         .farDistance = splits[i + 1],
         .lightDirection = rtm::vector_load3(frameConstants.lights[frameConstants.shadowLightIndex].direction.data()),
         .casterCenter = center,
         .casterRadius = radius,
         .mapSize = s_ShadowMapSize,
      });
      frameConstants.cascadeViewProjections[i] = pk::ToFloat4x4(cascade.viewProjection);
      frameConstants.cascadeEnds[i] = splits[i + 1];
      // About one and a half texels, which in testing removes acne without visibly moving
      // shadows. See SampleShadow in Model.slang.
      frameConstants.cascadeNormalOffsets[i] = 1.5f * cascade.texelSize;
   }
   return cascades;
}


// The skybox: a full-screen triangle at the far plane, drawn after opaque geometry where
// nothing else has been drawn (see Skybox.slang).
pk::Pipeline CreateSkyboxPipeline(pk::GraphicsDevice& device, const pk::SwapChain& swapChain) {
   const pk::Shader vertexShader(device, "Skybox", "VertexMain");
   const pk::Shader fragmentShader(device, "Skybox", "FragmentMain");
   return pk::Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = pk::DescriptorType::Texture, .baseRegister = 0}, {.type = pk::DescriptorType::Sampler, .baseRegister = 0}}},
         },
         .pushConstantsSize = sizeof(SkyboxConstants),
         .cullMode = pk::CullMode::None,
         .colorFormat = swapChain.GetFormat(),
         .depthFormat = swapChain.GetDepthFormat(),
         // The depth buffer is cleared to 0, the far plane in reversed-Z. Only pixels still at
         // 0, where no geometry was drawn, pass "greater or equal" against the triangle's 0.
         .depthCompareOp = pk::CompareOp::GreaterEqual,
         .isDepthWriteEnabled = false,
      }
   );
}


void Run(const Options& options) {
   const pk::ModelData model = pk::ImportGltf(options.modelPath);

   pk::Window window({.title = std::format("Model Viewer - {}", options.modelPath.filename().string())});
   pk::GraphicsDevice device({.api = options.api});
   pk::SwapChain swapChain(device, window, {.depthFormat = pk::Format::D32Float});

   if (model.vertices.empty()) {
      PKZL_LOG_WARN("The model has no triangles to draw");
   }

   // All geometry in one vertex buffer and one index buffer. A buffer cannot be empty, so a
   // model without geometry gets a placeholder (which nothing draws from).
   const pk::MeshVertex placeholderVertex = {};
   const uint32_t placeholderIndex = 0;
   const auto vertexData = model.vertices.empty() ? std::as_bytes(std::span(&placeholderVertex, 1)) : std::as_bytes(std::span(model.vertices));
   const auto indexData = model.indices.empty() ? std::as_bytes(std::span(&placeholderIndex, 1)) : std::as_bytes(std::span(model.indices));
   const pk::Buffer vertexBuffer(device, pk::BufferUsage::Vertex, vertexData);
   const pk::Buffer indexBuffer(device, pk::BufferUsage::Index, indexData);

   const std::vector<pk::Texture> textures = CreateTextures(device, model);
   // Bound in place of a base color texture for materials that have none, so the shader can
   // always sample one: white leaves the base color factor unchanged.
   constexpr std::array<std::byte, 4> white = {std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
   const pk::Texture whiteTexture(device, {.width = 1, .height = 1, .format = pk::Format::RGBA8Srgb}, white);
   const pk::Sampler sampler(device, {.filter = pk::Filter::Linear, .addressMode = pk::AddressMode::Repeat, .maxAnisotropy = 16});

   const pk::Shader vertexShader(device, "Model", "VertexMain");
   const pk::Shader fragmentShader(device, "Model", "FragmentMain");

   // One pipeline for each combination of blending and culling a draw can need. They share
   // a layout, so descriptor sets made for one work with all of them.
   std::vector<pk::Pipeline> pipelines;
   for (const bool isBlended : {false, true}) {
      for (const Culling culling : {Culling::Back, Culling::Front, Culling::None}) {
         pipelines.push_back(CreatePipeline(device, swapChain, vertexShader, fragmentShader, isBlended, culling));
      }
   }
   const auto getPipeline = [&](const bool isBlended, const Culling culling) -> const pk::Pipeline& {
      return pipelines[(isBlended ? s_CullingCount : 0) + static_cast<std::size_t>(culling)];
   };

   const std::vector<GpuMaterial> materials = CreateMaterials(device, pipelines.front(), model, textures, whiteTexture, sampler);

   // The shadow pipelines, for opaque and alpha-tested materials and each culling mode.
   // Blended surfaces cast no shadow: a partly transparent surface would need to let part
   // of the light through, which a depth map cannot express.
   const pk::Shader shadowVertexShader(device, "Model", "ShadowVertexMain");
   const pk::Shader shadowFragmentShader(device, "Model", "ShadowFragmentMain");
   std::vector<pk::Pipeline> shadowPipelines;
   for (const bool isAlphaTested : {false, true}) {
      for (const Culling culling : {Culling::Back, Culling::Front, Culling::None}) {
         shadowPipelines.push_back(CreateShadowPipeline(device, shadowVertexShader, isAlphaTested ? &shadowFragmentShader : nullptr, culling));
      }
   }
   const auto getShadowPipeline = [&](const bool isAlphaTested, const Culling culling) -> const pk::Pipeline& {
      return shadowPipelines[(isAlphaTested ? s_CullingCount : 0) + static_cast<std::size_t>(culling)];
   };

   // One layer per cascade, each rendered into on its own and all sampled through one
   // Texture2DArray.
   const pk::Texture shadowMap(device, {.width = s_ShadowMapSize, .height = s_ShadowMapSize, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment | pk::TextureUsage::ShaderResource, .layerCount = s_CascadeCount, .isArray = true});
   std::vector<pk::RenderTarget> shadowMapTargets;
   for (uint32_t cascade = 0; cascade < s_CascadeCount; ++cascade) {
      shadowMapTargets.push_back(shadowMap.GetRenderTarget(cascade));
   }

   // Linear filtering makes each lookup compare the four nearest texels and blend the
   // results (hardware PCF). Outside the map, the border's depth of 0 (the far plane under
   // reversed-Z) leaves everything lit.
   const pk::Sampler shadowSampler(device, {.filter = pk::Filter::Linear, .addressMode = pk::AddressMode::ClampToBorder, .borderColor = pk::BorderColor::OpaqueBlack, .compareOp = pk::CompareOp::GreaterEqual});

   // Split the draws by blending. Opaque draws are sorted by pipeline and material so that
   // each is bound as few times as possible; the depth buffer takes care of visibility.
   // Blended draws are sorted every frame, as their order depends on the camera.
   const Scene scene = BuildScene(model);
   std::vector<DrawItem> opaqueItems;
   std::vector<DrawItem> blendedItems;
   for (const DrawItem& item : scene.items) {
      (materials[item.material].isBlended ? blendedItems : opaqueItems).push_back(item);
   }
   std::ranges::sort(opaqueItems, [&](const DrawItem& a, const DrawItem& b) {
      const auto key = [&](const DrawItem& item) {
         return std::tuple(materials[item.material].isDoubleSided, item.isMirrored, item.material);
      };
      return key(a) < key(b);
   });

   // Draws the opaque and alpha-tested surfaces that pass isVisible into a shadow map, in a
   // depth-only pass. passSet holds the pass's ShadowPassConstants. Through a mirroring view
   // (a cube face) every triangle's winding is reversed, so the culled side swaps, as it
   // does for mirrored nodes.
   const auto drawShadowCasters = [&](pk::CommandList& commandList, const pk::RenderTarget& target, const pk::DescriptorSet& passSet, const bool isViewMirrored, const auto& isVisible) {
      commandList.BeginRendering({.depthTarget = &target, .clearDepth = 0.0f});
      const pk::Pipeline* boundShadowPipeline = nullptr;
      std::optional<uint32_t> boundShadowMaterial;
      for (const DrawItem& item : opaqueItems) {
         if (!isVisible(item)) {
            continue;
         }
         const GpuMaterial& material = materials[item.material];
         const Culling culling = material.isDoubleSided ? Culling::None : (item.isMirrored != isViewMirrored ? Culling::Front : Culling::Back);
         const pk::Pipeline& pipeline = getShadowPipeline(material.isAlphaTested, culling);
         if (&pipeline != boundShadowPipeline) {
            commandList.BindPipeline(pipeline);
            commandList.BindVertexBuffer(vertexBuffer);
            commandList.BindIndexBuffer(indexBuffer, pk::IndexType::UInt32);
            commandList.BindDescriptorSet(s_FrameSetIndex, passSet);
            boundShadowPipeline = &pipeline;
            boundShadowMaterial.reset();
         }
         // Only alpha-tested materials read their material set here.
         if (material.isAlphaTested && boundShadowMaterial != item.material) {
            commandList.BindDescriptorSet(s_MaterialSetIndex, material.descriptorSet);
            boundShadowMaterial = item.material;
         }
         commandList.PushConstants(item.constants);
         commandList.DrawIndexed(item.submesh->indexCount, 1, item.submesh->firstIndex, static_cast<int32_t>(item.submesh->baseVertex));
      }
      commandList.EndRendering();
   };

   const auto center = rtm::vector_mul(rtm::vector_add(scene.bounds.min, scene.bounds.max), 0.5f);
   const float radius = std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(scene.bounds.max, scene.bounds.min))), 1e-3f);
   // Far enough back for a sphere of this radius to fill the view vertically, with a margin.
   OrbitCamera camera(center, 1.1f * radius / std::sin(s_VerticalFov / 2.0f));

   // With reversed-Z and an infinite far plane, the near plane can be very close without
   // hurting depth precision much. Scaling it with the model keeps tiny and huge models
   // alike usable.
   const float nearDistance = radius * 1e-3f;

   // The environment: a panorama, or a sky whose brightness follows the scene's lights.
   std::optional<pk::HdrImageData> panorama;
   if (!options.environmentPath.empty()) {
      panorama = pk::DecodeHdrImage(pk::Filesystem::ReadBinaryFile(options.environmentPath));
      PKZL_LOG_INFO("Environment '{}': {}x{}", options.environmentPath.filename().string(), panorama->width, panorama->height);
   }

   FrameConstants frameConstants = {};
   const std::optional<float> environmentIlluminance = panorama ? std::optional(EstimateEnvironmentIlluminance(*panorama)) : std::nullopt;
   const float referenceIlluminance = SetUpLighting(frameConstants, scene.lights, radius, environmentIlluminance, options.ev100);
   SetUpShadowLight(frameConstants);
   const LocalShadows localShadows = SetUpLocalShadows(frameConstants, radius);

   // The spot lights' shadow maps, one layer each, and the point lights' cubes. The shader
   // always has them bound, so they exist (with one layer, unused) even when no light needs
   // them; isArray keeps them arrays even then, to match their declarations in Model.slang.
   const pk::Texture spotShadowMaps(device, {.width = s_SpotShadowMapSize, .height = s_SpotShadowMapSize, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment | pk::TextureUsage::ShaderResource, .layerCount = std::max(localShadows.spotCount, 1u), .isArray = true});
   const pk::Texture pointShadowMaps(device, {.width = s_PointShadowMapSize, .height = s_PointShadowMapSize, .format = pk::Format::D32Float, .usage = pk::TextureUsage::DepthAttachment | pk::TextureUsage::ShaderResource, .layerCount = std::max(localShadows.pointCount, 1u), .isArray = true, .isCube = true});
   frameConstants.isCascadeViewEnabled = options.isCascadeViewEnabled ? 1 : 0;

   const auto environmentStart = std::chrono::steady_clock::now();
   const Environment environment = [&] {
      if (panorama) {
         return Environment(device, *panorama);
      }
      // The sky stands in for light from everywhere other than the lights: blue sky, and
      // light bounced off the ground. It is tied to the brightest light, so a scene lit only
      // by small lights of its own does not drown in a sun-strength sky.
      const float sky = referenceIlluminance * s_SkyFraction;
      const float ground = referenceIlluminance * s_GroundFraction;
      return Environment(device, {sky * 0.7f, sky * 0.85f, sky}, {ground, ground * 0.9f, ground * 0.8f});
   }();
   panorama.reset();
   PKZL_LOG_INFO("Prepared the environment for image-based lighting in {} ms", std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - environmentStart).count());
   frameConstants.specularMipCount = environment.GetSpecularCube().GetMipCount();

   // Clamped, so that the lookup table's edges are not blended with the opposite edges.
   const pk::Sampler environmentSampler(device, {.filter = pk::Filter::Linear, .addressMode = pk::AddressMode::ClampToEdge});

   std::vector<pk::Buffer> frameConstantBuffers;
   std::vector<pk::DescriptorSet> frameSets;
   // The shadow pass's constants, one buffer and set per cascade in each frame in flight:
   // index inFlightIndex * s_CascadeCount + cascade.
   std::vector<pk::Buffer> shadowPassBuffers;
   std::vector<pk::DescriptorSet> shadowFrameSets;
   for (uint32_t i = 0; i < swapChain.GetFramesInFlight(); ++i) {
      const auto& buffer = frameConstantBuffers.emplace_back(device, pk::BufferSettings{.size = sizeof(FrameConstants), .usage = pk::BufferUsage::Constant, .isHostWritable = true});
      pk::DescriptorSet& set = frameSets.emplace_back(device, pipelines.front(), s_FrameSetIndex);
      set.SetConstantBuffer(FrameBindingConstants, buffer);
      set.SetTexture(FrameBindingIrradiance, environment.GetIrradianceCube());
      set.SetTexture(FrameBindingSpecular, environment.GetSpecularCube());
      set.SetTexture(FrameBindingBrdfLookupTable, environment.GetBrdfLookupTable());
      set.SetTexture(FrameBindingShadowMap, shadowMap);
      set.SetTexture(FrameBindingSpotShadowMaps, spotShadowMaps);
      set.SetTexture(FrameBindingPointShadowMaps, pointShadowMaps);
      set.SetSampler(FrameBindingSampler, environmentSampler);
      set.SetSampler(FrameBindingShadowSampler, shadowSampler);
      for (uint32_t cascade = 0; cascade < s_CascadeCount; ++cascade) {
         const auto& shadowPassBuffer = shadowPassBuffers.emplace_back(device, pk::BufferSettings{.size = sizeof(ShadowPassConstants), .usage = pk::BufferUsage::Constant, .isHostWritable = true});
         shadowFrameSets.emplace_back(device, shadowPipelines.front(), s_FrameSetIndex).SetConstantBuffer(0, shadowPassBuffer);
      }
   }

   const pk::Pipeline skyboxPipeline = CreateSkyboxPipeline(device, swapChain);
   pk::DescriptorSet skyboxSet(device, skyboxPipeline, 0);
   skyboxSet.SetTexture(0, environment.GetEnvironmentCube());
   skyboxSet.SetSampler(1, environmentSampler);

   // The spot and point lights' shadow maps. Unlike the cascades, they depend only on the
   // lights and the scene, neither of which moves, so they are rendered once, here, and
   // stay in the ShaderResource state from then on. A light or object that moved would need
   // its shadow maps rendered again, which for a scene with many lights is usually done for
   // a few lights per frame, or cached for the static part of the scene.
   //
   // Every layer of every shadow map texture is either rendered or cleared here, including
   // the cascades, which are rendered again each frame, and layers no light uses. The main
   // pass has all of them bound, and D3D12 does not allow a depth texture to be used at all
   // before it has been cleared (or discarded, or copied into): its memory may hold anything,
   // including compression metadata that the hardware would misread. A cleared map holds
   // depth 0, the far plane, which reads as unshadowed. It also leaves every shadow map in
   // the ShaderResource state when the frame loop starts, so each frame's cascade pass can
   // always transition from there.
   {
      std::vector<pk::Buffer> passBuffers;
      std::vector<pk::DescriptorSet> passSets;
      passBuffers.reserve(localShadows.passes.size());
      passSets.reserve(localShadows.passes.size());
      for (const LocalShadowPass& pass : localShadows.passes) {
         const ShadowPassConstants constants = {.viewProjection = pk::ToFloat4x4(pass.viewProjection)};
         auto& buffer = passBuffers.emplace_back(device, pk::BufferSettings{.size = sizeof(ShadowPassConstants), .usage = pk::BufferUsage::Constant, .isHostWritable = true});
         buffer.Write(std::as_bytes(std::span(&constants, 1)));
         passSets.emplace_back(device, shadowPipelines.front(), s_FrameSetIndex).SetConstantBuffer(0, buffer);
      }

      uint32_t drawCount = 0;
      const auto clearLayers = [](pk::CommandList& commandList, const pk::Texture& texture, const uint32_t firstLayer, const uint32_t layerCount) {
         for (uint32_t layer = firstLayer; layer < firstLayer + layerCount; ++layer) {
            const pk::RenderTarget target = texture.GetRenderTarget(layer);
            commandList.BeginRendering({.depthTarget = &target, .clearDepth = 0.0f});
            commandList.EndRendering();
         }
      };

      device.RunCommands([&](pk::CommandList& commandList) {
         for (const pk::Texture* texture : {&shadowMap, &spotShadowMaps, &pointShadowMaps}) {
            commandList.TransitionTexture(*texture, pk::TextureState::Undefined, pk::TextureState::DepthAttachment);
         }
         clearLayers(commandList, shadowMap, 0, s_CascadeCount);
         // The layers the passes below do not render: the placeholder layer or cube that
         // exists when no light of a type casts shadows.
         clearLayers(commandList, spotShadowMaps, localShadows.spotCount, localShadows.spotCount == 0 ? 1 : 0);
         clearLayers(commandList, pointShadowMaps, 6 * localShadows.pointCount, localShadows.pointCount == 0 ? 6 : 0);
         for (std::size_t i = 0; i < localShadows.passes.size(); ++i) {
            const LocalShadowPass& pass = localShadows.passes[i];
            const pk::RenderTarget target = (pass.isPointLight ? pointShadowMaps : spotShadowMaps).GetRenderTarget(pass.layer);
            // A caster is skipped if it is outside the pass's view, or entirely beyond the
            // light's range, where the light does not reach.
            drawShadowCasters(commandList, target, passSets[i], pass.isMirrored, [&](const DrawItem& item) {
               const rtm::vector4f itemCenter = rtm::vector_load3(item.center.data());
               const bool isVisible = rtm::vector_distance3(itemCenter, pass.lightPosition) - item.radius <= pass.range && pk::IsSphereInFrustum(pass.viewProjection, itemCenter, item.radius);
               drawCount += isVisible ? 1 : 0;
               return isVisible;
            });
         }
         for (const pk::Texture* texture : {&shadowMap, &spotShadowMaps, &pointShadowMaps}) {
            commandList.TransitionTexture(*texture, pk::TextureState::DepthAttachment, pk::TextureState::ShaderResource);
         }
      });
      if (!localShadows.passes.empty()) {
         PKZL_LOG_INFO("Rendered {} spot and point light shadow passes, {} draws ({} without culling)", localShadows.passes.size(), drawCount, localShadows.passes.size() * opaqueItems.size());
      }
   }

   PKZL_LOG_INFO("{} opaque and {} blended draws. Left drag to orbit, right or middle drag to pan, scroll to zoom.", opaqueItems.size(), blendedItems.size());

   while (!window.ShouldClose()) {
      pk::Window::PollEvents();

      if (window.IsMinimized()) {
         pk::Window::WaitEvents();
         continue;
      }

      camera.Update(window);

      auto frame = swapChain.BeginFrame();
      if (!frame) {
         continue;
      }

      const float aspectRatio = static_cast<float>(frame->backBuffer.GetWidth()) / static_cast<float>(frame->backBuffer.GetHeight());
      const rtm::matrix4x4f projection = pk::CreatePerspectiveMatrix(s_VerticalFov, aspectRatio, nearDistance);
      const rtm::matrix4x4f view = camera.GetViewMatrix();
      frameConstants.viewProjection = pk::ToFloat4x4(rtm::matrix_mul(view, projection));
      rtm::vector_store3(camera.GetPosition(), frameConstants.cameraPosition.data());
      rtm::vector_store3(camera.GetForward(), frameConstants.cameraForward.data());
      const bool hasShadows = frameConstants.shadowLightIndex != s_NoShadow;
      std::array<pk::ShadowCascade, s_CascadeCount> cascades;
      if (hasShadows) {
         cascades = UpdateShadowCascades(frameConstants, camera.GetPosition(), camera.GetForward(), aspectRatio, nearDistance, scene.bounds, radius);
         for (uint32_t cascade = 0; cascade < s_CascadeCount; ++cascade) {
            const ShadowPassConstants shadowPassConstants = {.viewProjection = frameConstants.cascadeViewProjections[cascade]};
            shadowPassBuffers[frame->inFlightIndex * s_CascadeCount + cascade].Write(std::as_bytes(std::span(&shadowPassConstants, 1)));
         }
      }
      frameConstantBuffers[frame->inFlightIndex].Write(std::as_bytes(std::span(&frameConstants, 1)));

      // "Over" blending is order dependent: each blended surface must be drawn after
      // everything behind it. Sorting whole submeshes by their centres is the usual
      // approximation; it fails where blended surfaces intersect or enclose each other.
      const auto eye = camera.GetPosition();
      const auto distanceToEye = [&](const DrawItem& item) {
         return static_cast<float>(rtm::vector_distance3(rtm::vector_load3(item.center.data()), eye));
      };
      std::ranges::sort(blendedItems, [&](const DrawItem& a, const DrawItem& b) {
         return distanceToEye(a) > distanceToEye(b);
      });

      pk::CommandList& commandList = frame->commandList;

      // The shadow pass: each cascade's map is rendered into its own layer of the shadow map,
      // in a depth-only pass of its own. The cascades follow the camera, so they must be
      // rendered again whenever it moves; this renders them every frame, as a scene with
      // anything moving would need. Each cascade draws only the casters that can shadow
      // something inside it (see "Culling casters" in ShadowCascades.h).
      //
      // The first transition must name ShaderResource, not Undefined, even though the maps are
      // about to be cleared: it is what makes these depth writes wait for the previous
      // frame's fragment shaders to finish reading them. The transitions cover every layer.
      if (hasShadows) {
         commandList.TransitionTexture(shadowMap, pk::TextureState::ShaderResource, pk::TextureState::DepthAttachment);
         for (uint32_t cascade = 0; cascade < s_CascadeCount; ++cascade) {
            const pk::DescriptorSet& shadowFrameSet = shadowFrameSets[frame->inFlightIndex * s_CascadeCount + cascade];
            drawShadowCasters(commandList, shadowMapTargets[cascade], shadowFrameSet, false, [&](const DrawItem& item) {
               return pk::IsSphereInShadowCascade(cascades[cascade], rtm::vector_load3(item.center.data()), item.radius);
            });
         }
         commandList.TransitionTexture(shadowMap, pk::TextureState::DepthAttachment, pk::TextureState::ShaderResource);
      }

      commandList.BeginRendering({
         .colorTarget = &frame->backBuffer,
         .clearColor = pk::Color{0.0f, 0.0f, 0.0f, 1.0f}, // the skybox covers it
         .depthTarget = &*frame->depthBuffer,
         .clearDepth = 0.0f, // reversed-Z: 0 is infinitely far away
      });

      // Binding a pipeline unbinds the descriptor sets, so they are bound again whenever the
      // pipeline changes. The vertex and index buffers stay bound.
      const pk::Pipeline* boundPipeline = nullptr;
      std::optional<uint32_t> boundMaterial;
      const auto draw = [&](const DrawItem& item) {
         const GpuMaterial& material = materials[item.material];
         const Culling culling = material.isDoubleSided ? Culling::None : (item.isMirrored ? Culling::Front : Culling::Back);
         const pk::Pipeline& pipeline = getPipeline(material.isBlended, culling);
         if (&pipeline != boundPipeline) {
            commandList.BindPipeline(pipeline);
            commandList.BindVertexBuffer(vertexBuffer);
            commandList.BindIndexBuffer(indexBuffer, pk::IndexType::UInt32);
            commandList.BindDescriptorSet(s_FrameSetIndex, frameSets[frame->inFlightIndex]);
            boundPipeline = &pipeline;
            boundMaterial.reset();
         }
         if (boundMaterial != item.material) {
            commandList.BindDescriptorSet(s_MaterialSetIndex, material.descriptorSet);
            boundMaterial = item.material;
         }
         commandList.PushConstants(item.constants);
         commandList.DrawIndexed(item.submesh->indexCount, 1, item.submesh->firstIndex, static_cast<int32_t>(item.submesh->baseVertex));
      };

      for (const DrawItem& item : opaqueItems) {
         draw(item);
      }

      // The skybox, after opaque geometry so that the depth test skips the pixels it covers,
      // and before blended surfaces, which must be drawn over it. The view's translation is
      // left out: the environment is infinitely far away.
      const rtm::matrix4x4f viewRotation = rtm::matrix_set(view.x_axis, view.y_axis, view.z_axis, rtm::vector_set(0.0f, 0.0f, 0.0f, 1.0f));
      const SkyboxConstants skyboxConstants = {
         .inverseViewProjection = pk::ToFloat4x4(rtm::matrix_inverse(rtm::matrix_mul(viewRotation, projection))),
         .exposure = frameConstants.exposure,
      };
      commandList.BindPipeline(skyboxPipeline);
      commandList.BindDescriptorSet(0, skyboxSet);
      commandList.PushConstants(skyboxConstants);
      commandList.Draw(3);
      boundPipeline = nullptr;

      for (const DrawItem& item : blendedItems) {
         draw(item);
      }

      commandList.EndRendering();
      swapChain.EndFrame();
   }

   device.WaitIdle();
}

}


int main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      Run(ParseOptions(std::span(argv, static_cast<std::size_t>(argc))));
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
