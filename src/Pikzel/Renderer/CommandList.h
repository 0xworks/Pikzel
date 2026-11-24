#pragma once

#include "Pikzel/Renderer/Color.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>

namespace nri {
struct CommandBuffer;
struct Descriptor;
}

namespace Pikzel {

class Buffer;
class DescriptorSet;
class GpuProfiler;
class Pipeline;
class Texture;
struct NriInterface;

// A texture that can be rendered into (a color target or a depth buffer), together with
// its size. SwapChain::BeginFrame() hands out the back buffer and depth buffer as render
// targets, and Texture::GetRenderTarget() makes one from a texture.
//
// A RenderTarget is a lightweight, non-owning view: the texture must outlive it.
class RenderTarget {
public:
   RenderTarget(nri::Descriptor& view, uint32_t width, uint32_t height);

   uint32_t GetWidth() const;
   uint32_t GetHeight() const;

   // Renderer internal.
   nri::Descriptor& GetNriView() const;

private:
   nri::Descriptor* m_View = nullptr;
   uint32_t m_Width = 0;
   uint32_t m_Height = 0;
};

// The region of the render target that clip space (-1..+1) maps onto. The origin is the
// top-left corner, with y increasing downwards.
struct Viewport {
   float x = 0.0f;
   float y = 0.0f;
   float width = 0.0f;
   float height = 0.0f;
   float minDepth = 0.0f;
   float maxDepth = 1.0f;
};

// Pixels outside this rectangle are discarded.
struct ScissorRect {
   int32_t x = 0;
   int32_t y = 0;
   uint32_t width = 0;
   uint32_t height = 0;
};

// What a rendering pass draws into. A target with a clear value is cleared when the pass
// begins; one without keeps its existing contents.
//
// A pass needs at least one target. A pass with only a depth target is a depth-only pass,
// as used to render shadow maps. When both are given, they must be the same size.
//
// The clear color is linear, like every Color; it is encoded for display along with
// everything else drawn to an sRGB target. With the engine's reversed-Z convention (see
// Camera.h) the far plane is at depth 0, so a depth buffer is normally cleared to 0.
//
// Multisampled targets (see "Multisampling" in Texture.h) can be resolved as the pass ends,
// each into a single-sampled target of the same size and format, given as its resolve
// target. Resolving there, rather than with a separate command afterwards, lets the GPU do
// it while the samples are still on chip. The resolve targets must be in the
// ColorAttachment and DepthAttachment states, like the targets themselves.
//
// A colour target's samples are averaged, which is what anti-aliases its edges. Averaging
// depths would invent depths no surface has, so a depth target is resolved with
// depthResolveOp, which picks one of the samples. Not every op is supported everywhere:
// Vulkan always supports SampleZero, D3D12 only Min and Max (see
// GraphicsDevice::GetDepthResolveOp).
enum class DepthResolveOp : uint8_t {
   // The pixel's first sample.
   SampleZero,
   // The smallest of the samples: under reversed-Z, the farthest.
   Min,
   // The largest: under reversed-Z, the nearest.
   Max,
};

struct RenderPassSettings {
   const RenderTarget* colorTarget = nullptr;
   std::optional<Color> clearColor;
   const RenderTarget* colorResolveTarget = nullptr;

   const RenderTarget* depthTarget = nullptr;
   std::optional<float> clearDepth;
   const RenderTarget* depthResolveTarget = nullptr;
   DepthResolveOp depthResolveOp = DepthResolveOp::SampleZero;
};

// The size of each index in an index buffer. 16-bit indices halve the memory and bandwidth
// of 32-bit ones, and suffice for meshes of up to 65536 vertices.
enum class IndexType : uint8_t {
   UInt16,
   UInt32,
};

// How a texture is being used, for CommandList::TransitionTexture.
//
// GPUs keep textures in different internal layouts (compressed, tiled, ...) depending on
// how they are used, and caches in front of each unit that touches them. Before a texture
// is used in a new way, a barrier must say how it was used and how it will be used next.
// The GPU then waits for the earlier work to finish, flushes or invalidates caches, and
// changes the layout. Graphics APIs leave this to the application; the engine keeps it
// explicit rather than tracking states behind the scenes, so every transition is visible
// where it happens.
enum class TextureState : uint8_t {
   // Contents can be discarded: the texture has not been used yet, or what it holds is
   // about to be overwritten completely.
   Undefined,
   // Read by shaders: sampled in a fragment or compute shader.
   ShaderResource,
   // Written (or read and written) by compute shaders, through a storage view.
   Storage,
   // Used as the color target of a rendering pass. A texture rendered into and then
   // sampled, such as an editor viewport's image, moves between this state and
   // ShaderResource.
   ColorAttachment,
   // Used as the depth target of a rendering pass: depth tested and written.
   //
   // A texture rendered into as a depth target and later sampled, such as a shadow map,
   // moves between this state and ShaderResource. Rendering must finish writing depth
   // before shaders read it, and the GPU may store depth in a compressed layout that the
   // texture units cannot read, so the barrier also decompresses it.
   DepthAttachment,
   // Read by a copy command, such as CommandList::CopyTextureToBuffer.
   CopySource,
   // Written by a copy command, such as CommandList::CopyTexture.
   CopyDestination,
};

// How a buffer is being used, for CommandList::TransitionBuffer. Buffers have no layouts, so
// a buffer barrier only makes earlier work finish and its writes visible to the next use
// (see TextureState).
enum class BufferState : uint8_t {
   // Nothing earlier in the command buffer needs to finish first.
   Undefined,
   // Read as vertices by draws.
   VertexBuffer,
   // Read by shaders as a structured buffer.
   ShaderResource,
   // Written (or read and written) by compute shaders.
   Storage,
};

// Records GPU commands into a command buffer.
//
// Recording only stores commands: nothing executes until the command buffer is submitted,
// which SwapChain::EndFrame() does. A CommandList is a lightweight view of a command
// buffer owned elsewhere (by SwapChain, for a frame's commands), so it is cheap to copy
// and must not outlive that owner.
//
// Drawing happens inside a rendering pass, between BeginRendering() and EndRendering().
// Within a pass, a pipeline must be bound before anything that depends on its layout:
// vertex buffers, descriptor sets, push constants and draws. Compute work (Dispatch) and
// texture transitions happen outside rendering passes.
class CommandList {
public:
   // gpuProfiler, if given, records the GPU zones in this command list (see
   // Renderer/GpuProfiler.h). The swap chain gives one to its frames' command lists when the engine
   // is built with profiling.
   CommandList(const NriInterface& nri, nri::CommandBuffer& commandBuffer, GpuProfiler* gpuProfiler = nullptr);

   // Starts a rendering pass. The viewport and scissor rectangle are set to cover the whole
   // target, which is what most passes want.
   void BeginRendering(const RenderPassSettings& settings);
   void EndRendering();

   void SetViewport(const Viewport& viewport);
   void SetScissor(const ScissorRect& scissor);

   // Binds a graphics or a compute pipeline. Descriptor sets and push constants that follow
   // go to whichever kind is bound.
   void BindPipeline(const Pipeline& pipeline);

   // Binds vertex data for the bound pipeline. The vertex stride comes from the pipeline.
   void BindVertexBuffer(const Buffer& buffer, uint64_t offset = 0);

   // Binds the index buffer used by DrawIndexed().
   void BindIndexBuffer(const Buffer& buffer, IndexType indexType, uint64_t offset = 0);

   // Binds a descriptor set to position setIndex of the bound pipeline's layout (an index
   // into GraphicsPipelineSettings::descriptorSets). Binding a different pipeline unbinds
   // all descriptor sets, so they must be bound again after it.
   void BindDescriptorSet(uint32_t setIndex, const DescriptorSet& descriptorSet);

   // Sets the bound pipeline's push constants. The data is copied into the command buffer
   // immediately, so it can be changed (or go out of scope) straight after this call, and
   // each draw sees the values pushed most recently before it.
   void PushConstants(std::span<const std::byte> data);

   // Binds buffer to root descriptor index of the bound pipeline (an index into its
   // rootDescriptors), through the view its type needs: a ConstantBuffer root descriptor
   // takes a buffer created with BufferUsage::Constant, a StructuredBuffer one ShaderResource,
   // and a StorageStructuredBuffer one Storage. Like push constants, it lasts until the
   // pipeline changes.
   void SetRootDescriptor(uint32_t index, const Buffer& buffer);

   template<typename T>
   void PushConstants(const T& data) {
      static_assert(std::is_trivially_copyable_v<T>, "Push constants are copied as raw bytes");
      PushConstants(std::as_bytes(std::span(&data, 1)));
   }

   void Draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0, uint32_t firstInstance = 0);

   // Draws using the bound index buffer: each index selects a vertex, so vertices shared by
   // several triangles are stored (and usually transformed) once. vertexOffset is added to
   // every index before the vertex is fetched.
   void DrawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0, int32_t vertexOffset = 0, uint32_t firstInstance = 0);

   // Runs the bound compute pipeline over a grid of thread groups. Each group runs as many
   // threads as the shader's [numthreads(x, y, z)] attribute declares, so the grid is
   // usually the size of the output divided by the group size, rounded up.
   void Dispatch(uint32_t groupCountX, uint32_t groupCountY = 1, uint32_t groupCountZ = 1);

   // Inserts a barrier that moves mip levels [firstMip, firstMip + mipCount) of a texture
   // (all layers, so all faces of a cube) from one state to another. mipCount 0 means every
   // level from firstMip on. See TextureState.
   void TransitionTexture(const Texture& texture, TextureState before, TextureState after, uint32_t firstMip = 0, uint32_t mipCount = 0);

   // Inserts a barrier between two uses of a buffer, such as a compute shader writing
   // vertices and the draws that read them. See BufferState.
   void TransitionBuffer(const Buffer& buffer, BufferState before, BufferState after);

   // Copies the first mip level and layer of source into mip level destinationMip (first layer)
   // of destination. The two must have the same format, and that level of destination the
   // same size as source. source must be in the CopySource state, and that level of
   // destination in CopyDestination. A copy runs on the GPU's copy hardware, without a shader
   // or descriptors, and so is the cheapest way to duplicate a texture.
   void CopyTexture(const Texture& source, const Texture& destination, uint32_t destinationMip = 0);

   // Copies a rectangle of a texture's first mip level and layer into a host-readable buffer,
   // for the CPU to read once the GPU has finished (see Buffer::Read). The texture must be in
   // the CopySource state.
   //
   // In the buffer, each row of texels starts rowPitch bytes after the previous one. GPUs
   // copy rows to and from buffers at aligned addresses, so rowPitch must be a multiple of
   // GraphicsDevice::GetTextureCopyRowAlignment(), and at least a row's worth of texels.
   //
   // A barrier after the copy makes its writes visible to the CPU. The CPU must still wait
   // for the GPU to finish the frame before reading, which SwapChain::BeginFrame does when
   // the frame's in-flight slot comes round again.
   void CopyTextureToBuffer(const Texture& texture, const ScissorRect& region, const Buffer& buffer, uint32_t rowPitch);

   // Renderer internal.
   nri::CommandBuffer& GetNriCommandBuffer() const;
   GpuProfiler* GetGpuProfiler() const;

private:
   const NriInterface* m_Nri = nullptr;
   nri::CommandBuffer* m_CommandBuffer = nullptr;
   GpuProfiler* m_GpuProfiler = nullptr;
   const Pipeline* m_BoundPipeline = nullptr;
   bool m_IsIndexBufferBound = false;
};

}
