#pragma once

#include "Pikzel/Renderer/CompareOp.h"
#include "Pikzel/Renderer/Format.h"

#include <cstdint>
#include <string>
#include <vector>

namespace nri {
struct Pipeline;
struct PipelineLayout;
}

namespace Pikzel {

class GraphicsDevice;
class Shader;

enum class PrimitiveTopology : uint8_t {
   PointList,
   LineList,
   LineStrip,
   TriangleList,
   TriangleStrip,
};

// Which triangles to discard, by facing. Triangles whose vertices appear counter-clockwise
// on screen are front-facing. This is the convention glTF uses (with right-handed, +Y up
// coordinates, which the engine also follows), so imported meshes need no rewinding.
enum class CullMode : uint8_t {
   None,
   Front,
   Back,
};

// How the fragment shader's output is combined with what is already in the render target.
enum class BlendMode : uint8_t {
   // Output replaces the existing color.
   Opaque,
   // Standard "over" compositing: result = source * source.a + destination * (1 - source.a).
   // On an sRGB render target this blending happens on linear values, before encoding.
   Alpha,
};

// The kinds of resource a shader can reach through a descriptor set. Each corresponds to a
// Slang (HLSL) resource type and register kind:
//
//   ConstantBuffer           ConstantBuffer<T>                         b registers
//   Texture                  Texture2D, TextureCube                    t registers
//   Sampler                  SamplerState                              s registers
//   StorageTexture           RWTexture2D, RWTexture2DArray (cubes)     u registers
//   StructuredBuffer         StructuredBuffer<T>                       t registers
//   StorageStructuredBuffer  RWStructuredBuffer<T>                     u registers
enum class DescriptorType : uint8_t {
   ConstantBuffer,
   Texture,
   Sampler,
   StorageTexture,
   StructuredBuffer,
   StorageStructuredBuffer,
};

// A run of descriptors of one type, bound to consecutive registers starting at
// baseRegister. For example {DescriptorType::Texture, 0, 2} covers t0 and t1.
struct DescriptorRange {
   DescriptorType type = DescriptorType::ConstantBuffer;
   uint32_t baseRegister = 0;
   uint32_t count = 1;
};

// The resources a shader expects in one register space, for example `register(t0, space2)`.
// A DescriptorSet with this layout provides them. In Vulkan, the register space becomes the
// descriptor set number (Slang maps spaceN to set N).
struct DescriptorSetLayout {
   uint32_t registerSpace = 0;
   std::vector<DescriptorRange> ranges;
};

// A buffer bound directly to the pipeline, rather than through a descriptor set: in register
// space 0, alongside the push constants. CommandList::SetRootDescriptor binds a buffer to it,
// and like push constants the binding is recorded into the command buffer, so it can change
// between draws or dispatches at no more cost than that.
//
// For buffers that change with every draw or dispatch, such as the source and destination of
// one mesh's skinning. A descriptor set for each would have to be made per mesh and kept, and
// rewritten only when no frame in flight uses it (see DescriptorSet), which is no use for
// buffers that come and go with the assets.
//
// Only buffers can be root descriptors: ConstantBuffer, StructuredBuffer or
// StorageStructuredBuffer. A ConstantBuffer one must not use register b0, which the push
// constants have. On Vulkan these are push descriptors (VK_KHR_push_descriptor).
struct RootDescriptor {
   DescriptorType type = DescriptorType::StructuredBuffer;
   uint32_t baseRegister = 0;
};

// One input to the vertex shader, read from each vertex in the vertex buffer.
//
// The graphics APIs match attributes to shader inputs in different ways, so an attribute
// names its shader input in both. Vulkan matches by location number: [[vk::location(n)]]
// on the shader input. D3D12 matches by HLSL semantic: for example `: COLOR` (name "COLOR",
// index 0) or `: TEXCOORD1` (name "TEXCOORD", index 1). Both must be filled in for a
// pipeline to work on either API.
struct VertexAttribute {
   uint32_t location = 0;
   std::string semanticName;
   uint32_t semanticIndex = 0;
   Format format = Format::Unknown;
   // Byte offset of the attribute within a vertex.
   uint32_t offset = 0;
};

// Depth bias offsets the depth of every fragment a pipeline draws, before the depth test
// and before depth is written:
//
//   bias = constant * r + slope * m
//
// where r is the smallest difference representable in the depth buffer near the
// primitive's depth (for a float buffer, it depends on the depth's exponent), and m is how
// steeply the primitive's depth changes across the screen: its largest depth difference
// between neighbouring pixels. If clamp is non-zero, the bias goes no further than clamp,
// which should then have the same sign as the bias.
//
// Its main use is in shadow maps. A shadow map stores depth at a coarse resolution, so a
// lit surface tested against its own shadow map entry can appear slightly behind it and
// shadow itself in a pattern of stripes ("shadow acne"). Pushing the depths written into
// the shadow map away from the light prevents that. The slope term matters most: a surface
// seen at a grazing angle from the light covers a large depth range per texel, and needs a
// larger offset than one facing the light.
//
// With the engine's reversed-Z convention (see Camera.h), "away" means towards 0, so the
// bias for a shadow map is negative.
//
// constant should be a whole number: D3D12 (before its newer rasteriser description)
// takes it as an integer, so a fraction is truncated there but not on Vulkan.
struct DepthBias {
   float constant = 0.0f;
   float slope = 0.0f;
   float clamp = 0.0f;
};

struct GraphicsPipelineSettings {
   // Compiled entry points for each stage, loaded for the same device as the pipeline.
   //
   // The fragment shader is optional for a pipeline that only writes depth (colorFormat
   // Unknown), such as one that renders a shadow map: depth comes from the rasteriser, so
   // there is nothing for a fragment shader to do. A depth-only pipeline can still have
   // one, for example to discard the transparent texels of an alpha-tested material.
   const Shader* vertexShader = nullptr;
   const Shader* fragmentShader = nullptr;

   // Layout of one vertex in the vertex buffer: its attributes, and the distance in bytes
   // from one vertex to the next. There is a single vertex buffer for now.
   std::vector<VertexAttribute> vertexAttributes;
   uint32_t vertexStride = 0;

   // The pipeline layout: which resources the shaders read, besides vertex data.
   //
   // descriptorSets lists the descriptor sets, in the order CommandList::BindDescriptorSet
   // refers to them by index. A common arrangement groups resources by how often they
   // change, for example one set for per-frame data and one per material, so that each set
   // is bound only when its contents change.
   //
   // pushConstantsSize is the size in bytes of the push constants block: a small amount of
   // data (128 bytes is the most every GPU supports) recorded directly into the command
   // buffer with CommandList::PushConstants, ideal for data that changes with every draw.
   // In shaders the block is `[[vk::push_constant]] ConstantBuffer<T> name : register(b0, space0);`.
   // Space 0 is therefore reserved for push constants when they are used.
   std::vector<DescriptorSetLayout> descriptorSets;
   uint32_t pushConstantsSize = 0;
   // Bound with CommandList::SetRootDescriptor, by index into this list. See RootDescriptor.
   std::vector<RootDescriptor> rootDescriptors;

   PrimitiveTopology topology = PrimitiveTopology::TriangleList;
   CullMode cullMode = CullMode::Back;
   BlendMode blendMode = BlendMode::Opaque;

   // Format of the render target the pipeline draws into, e.g. SwapChain::GetFormat().
   // Unknown means the pipeline has no color target and only writes depth, in which case
   // depthFormat must be set.
   Format colorFormat = Format::Unknown;

   // Format of the depth buffer, e.g. SwapChain::GetDepthFormat(). Unknown means the
   // pipeline is used without a depth buffer, and does no depth testing.
   //
   // The defaults suit the engine's reversed-Z depth convention, in which near is 1 and far
   // is 0 (see Camera.h): a fragment is drawn if it is nearer, i.e. greater, than what the
   // depth buffer holds.
   Format depthFormat = Format::Unknown;
   CompareOp depthCompareOp = CompareOp::Greater;
   bool isDepthWriteEnabled = true;

   // Off by default. See DepthBias.
   DepthBias depthBias;

   // Samples per pixel of the targets the pipeline draws into, which must match theirs (see
   // "Multisampling" in Texture.h).
   uint32_t sampleCount = 1;

   // Alpha to coverage: the fragment shader's output alpha decides how many of the pixel's
   // samples the fragment covers, roughly alpha * sampleCount of them, instead of all those
   // inside the triangle. Once the samples are resolved, a cut-out's edge fades over a pixel
   // or so rather than stepping from covered to empty. Depth is written only to the covered
   // samples, so unlike blending it needs no sorting. Only meaningful with sampleCount > 1.
   bool isAlphaToCoverageEnabled = false;
};

// A compute pipeline runs a single compute shader, dispatched with CommandList::Dispatch in
// a grid of thread groups, outside any rendering pass. It has no fixed-function state,
// only the shader and its layout, which work as in GraphicsPipelineSettings.
struct ComputePipelineSettings {
   const Shader* computeShader = nullptr;
   std::vector<DescriptorSetLayout> descriptorSets;
   uint32_t pushConstantsSize = 0;
   std::vector<RootDescriptor> rootDescriptors;
};

// A compiled pipeline: either a graphics pipeline (shaders plus all the fixed-function state,
// such as vertex layout, rasterisation, blending and attachment formats, needed to draw
// with them) or a compute pipeline.
//
// Creating a pipeline is expensive, because the driver compiles the shaders to GPU machine
// code at this point. Pipelines are created up front and reused, never per frame.
//
// Each pipeline owns its pipeline layout: the description of the resources (descriptor
// sets, push constants) its shaders expect, built from GraphicsPipelineSettings. NRI allows
// one layout to be shared by several pipelines, which would let descriptor sets stay bound
// across a pipeline change. The engine does not need that yet, so the layout stays an
// internal part of the pipeline. Descriptor sets are still compatible between pipelines
// whose set layouts are identical.
//
// The settings are only read during construction; nothing in them needs to outlive it.
class Pipeline {
public:
   Pipeline(GraphicsDevice& device, const GraphicsPipelineSettings& settings);
   Pipeline(GraphicsDevice& device, const ComputePipelineSettings& settings);
   ~Pipeline();

   Pipeline(const Pipeline&) = delete;
   Pipeline& operator=(const Pipeline&) = delete;
   Pipeline(Pipeline&& other) noexcept;
   Pipeline& operator=(Pipeline&& other) noexcept;

   bool IsCompute() const;
   uint32_t GetVertexStride() const;
   uint32_t GetPushConstantsSize() const;
   const std::vector<DescriptorSetLayout>& GetDescriptorSetLayouts() const;
   const std::vector<RootDescriptor>& GetRootDescriptors() const;

   // Renderer internal.
   nri::Pipeline& GetNriPipeline() const;
   nri::PipelineLayout& GetNriPipelineLayout() const;

   // Identifies the pipeline layout to the device's DescriptorSetRecycler, which keeps the
   // descriptor sets of destroyed DescriptorSets for reuse with the same layout.
   uint64_t GetLayoutId() const;

private:
   void Release();

   GraphicsDevice* m_Device = nullptr;
   nri::PipelineLayout* m_PipelineLayout = nullptr;
   nri::Pipeline* m_Pipeline = nullptr;
   uint64_t m_LayoutId = 0;
   std::vector<DescriptorSetLayout> m_DescriptorSetLayouts;
   std::vector<RootDescriptor> m_RootDescriptors;
   uint32_t m_VertexStride = 0;
   uint32_t m_PushConstantsSize = 0;
   bool m_IsCompute = false;
};

}
