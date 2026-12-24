#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Nri.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Texture.h"


namespace Pikzel {

namespace {

nri::BindPoint
GetBindPoint(const Pipeline& pipeline) {
   return pipeline.IsCompute() ? nri::BindPoint::COMPUTE : nri::BindPoint::GRAPHICS;
}


// What each state means to the GPU: which accesses happen, in which layout, at which
// pipeline stages. Shader reads can happen in any shader stage the engine uses.
//
// The attachment states include a resolve at the end of a pass (see RenderPassSettings):
// Vulkan resolves in a stage of its own, so a barrier that left it out would not wait for a
// resolve into, or out of, the texture. A multisampled texture can only be resolved from, and
// a single-sampled one only into, and NRI expects the barrier to say which.
nri::AccessLayoutStage
ToNri(const TextureState state, const uint32_t sampleCount) {
   const nri::AccessBits resolveAccess = sampleCount > 1 ? nri::AccessBits::RESOLVE_ATTACHMENT_SOURCE : nri::AccessBits::RESOLVE_ATTACHMENT_DESTINATION;
   switch (state) {
      case TextureState::ShaderResource:
         return {nri::AccessBits::SHADER_RESOURCE, nri::Layout::SHADER_RESOURCE, nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER | nri::StageBits::COMPUTE_SHADER};
      case TextureState::Storage:
         return {nri::AccessBits::SHADER_RESOURCE_STORAGE, nri::Layout::SHADER_RESOURCE_STORAGE, nri::StageBits::COMPUTE_SHADER};
      case TextureState::ColorAttachment:
         return {nri::AccessBits::COLOR_ATTACHMENT | resolveAccess, nri::Layout::COLOR_ATTACHMENT, nri::StageBits::COLOR_ATTACHMENT | nri::StageBits::RESOLVE_ATTACHMENT};
      case TextureState::DepthAttachment:
         return {nri::AccessBits::DEPTH_STENCIL_ATTACHMENT | resolveAccess, nri::Layout::DEPTH_STENCIL_ATTACHMENT, nri::StageBits::DEPTH_STENCIL_ATTACHMENT | nri::StageBits::RESOLVE_ATTACHMENT};
      case TextureState::CopySource:
         return {nri::AccessBits::COPY_SOURCE, nri::Layout::COPY_SOURCE, nri::StageBits::COPY};
      case TextureState::CopyDestination:
         return {nri::AccessBits::COPY_DESTINATION, nri::Layout::COPY_DESTINATION, nri::StageBits::COPY};
      case TextureState::Undefined:
      default:
         return {nri::AccessBits::NONE, nri::Layout::UNDEFINED, nri::StageBits::NONE};
   }
}


nri::ResolveOp
ToNri(const DepthResolveOp op) {
   switch (op) {
      case DepthResolveOp::Min:
         return nri::ResolveOp::MIN;
      case DepthResolveOp::Max:
         return nri::ResolveOp::MAX;
      case DepthResolveOp::SampleZero:
      default:
         return nri::ResolveOp::SAMPLE_ZERO;
   }
}


nri::AccessStage
ToNri(const BufferState state) {
   switch (state) {
      case BufferState::VertexBuffer:
         return {nri::AccessBits::VERTEX_BUFFER, nri::StageBits::VERTEX_SHADER};
      case BufferState::ShaderResource:
         return {nri::AccessBits::SHADER_RESOURCE, nri::StageBits::VERTEX_SHADER | nri::StageBits::FRAGMENT_SHADER | nri::StageBits::COMPUTE_SHADER};
      case BufferState::Storage:
         return {nri::AccessBits::SHADER_RESOURCE_STORAGE, nri::StageBits::COMPUTE_SHADER};
      case BufferState::Undefined:
      default:
         return {nri::AccessBits::NONE, nri::StageBits::NONE};
   }
}

}


RenderTarget::RenderTarget(nri::Descriptor& view, const uint32_t width, const uint32_t height)
: m_View(&view)
, m_Width(width)
, m_Height(height) {}


uint32_t
RenderTarget::GetWidth() const {
   return m_Width;
}


uint32_t
RenderTarget::GetHeight() const {
   return m_Height;
}


nri::Descriptor&
RenderTarget::GetNriView() const {
   return *m_View;
}


CommandList::CommandList(const NriInterface& nri, nri::CommandBuffer& commandBuffer, GpuProfiler* gpuProfiler)
: m_Nri(&nri)
, m_CommandBuffer(&commandBuffer)
, m_GpuProfiler(gpuProfiler) {}


void
CommandList::BeginRendering(const RenderPassSettings& settings) {
   PKZL_CORE_ASSERT(settings.colorTarget || settings.depthTarget, "RenderPassSettings needs a colorTarget, a depthTarget, or both");
   PKZL_CORE_ASSERT(!settings.colorTarget || !settings.depthTarget || (settings.colorTarget->GetWidth() == settings.depthTarget->GetWidth() && settings.colorTarget->GetHeight() == settings.depthTarget->GetHeight()), "The color and depth targets of a pass must be the same size");

   nri::RenderingDesc renderingDesc = {};

   // The load operation says what happens to a target's existing contents at the start of
   // the pass: CLEAR replaces them, LOAD keeps them. Clearing is cheaper than it sounds, and
   // on tiled (mobile) GPUs it is cheaper than loading, because nothing is read from memory.
   nri::AttachmentDesc colorAttachment = {};
   if (settings.colorTarget) {
      colorAttachment.descriptor = &settings.colorTarget->GetNriView();
      colorAttachment.storeOp = nri::StoreOp::STORE;
      if (settings.clearColor) {
         const Color& clearColor = *settings.clearColor;
         colorAttachment.loadOp = nri::LoadOp::CLEAR;
         colorAttachment.clearValue.color.f = {clearColor.r, clearColor.g, clearColor.b, clearColor.a};
      } else {
         colorAttachment.loadOp = nri::LoadOp::LOAD;
      }
      if (settings.colorResolveTarget) {
         colorAttachment.resolveDst = &settings.colorResolveTarget->GetNriView();
         colorAttachment.resolveOp = nri::ResolveOp::AVERAGE;
      }
      renderingDesc.colors = &colorAttachment;
      renderingDesc.colorNum = 1;
   }

   if (settings.depthTarget) {
      renderingDesc.depth.descriptor = &settings.depthTarget->GetNriView();
      renderingDesc.depth.storeOp = nri::StoreOp::STORE;
      if (settings.clearDepth) {
         renderingDesc.depth.loadOp = nri::LoadOp::CLEAR;
         renderingDesc.depth.clearValue.depthStencil = {.depth = *settings.clearDepth, .stencil = 0};
      } else {
         renderingDesc.depth.loadOp = nri::LoadOp::LOAD;
      }
      if (settings.depthResolveTarget) {
         renderingDesc.depth.resolveDst = &settings.depthResolveTarget->GetNriView();
         renderingDesc.depth.resolveOp = ToNri(settings.depthResolveOp);
      }
   }

   m_Nri->CmdBeginRendering(*m_CommandBuffer, renderingDesc);

   // Viewport and scissor are dynamic state in NRI: they are set while recording rather
   // than baked into pipelines, so a resized window does not need new pipelines.
   const RenderTarget& target = settings.colorTarget ? *settings.colorTarget : *settings.depthTarget;
   SetViewport({.width = static_cast<float>(target.GetWidth()), .height = static_cast<float>(target.GetHeight())});
   SetScissor({.width = target.GetWidth(), .height = target.GetHeight()});
}


void
CommandList::EndRendering() {
   m_Nri->CmdEndRendering(*m_CommandBuffer);
   m_BoundPipeline = nullptr;
}


void
CommandList::SetViewport(const Viewport& viewport) {
   const nri::Viewport nriViewport = {viewport.x, viewport.y, viewport.width, viewport.height, viewport.minDepth, viewport.maxDepth};
   m_Nri->CmdSetViewports(*m_CommandBuffer, &nriViewport, 1);
}


void
CommandList::SetScissor(const ScissorRect& scissor) {
   const nri::Rect rect = {static_cast<int16_t>(scissor.x), static_cast<int16_t>(scissor.y), static_cast<nri::Dim_t>(scissor.width), static_cast<nri::Dim_t>(scissor.height)};
   m_Nri->CmdSetScissors(*m_CommandBuffer, &rect, 1);
}


void
CommandList::BindPipeline(const Pipeline& pipeline) {
   // NRI binds the layout (which resources the shaders expect) separately from the
   // pipeline itself. Every engine pipeline owns its layout, so both are bound here.
   m_Nri->CmdSetPipelineLayout(*m_CommandBuffer, GetBindPoint(pipeline), pipeline.GetNriPipelineLayout());
   m_Nri->CmdSetPipeline(*m_CommandBuffer, pipeline.GetNriPipeline());
   m_BoundPipeline = &pipeline;
}


void
CommandList::BindVertexBuffer(const Buffer& buffer, const uint64_t offset) {
   PKZL_CORE_ASSERT(m_BoundPipeline, "BindPipeline() must be called before BindVertexBuffer()");

   const nri::VertexBufferDesc vertexBuffer = {
      .buffer = &buffer.GetNriBuffer(),
      .offset = offset,
      .stride = m_BoundPipeline->GetVertexStride(),
   };
   m_Nri->CmdSetVertexBuffers(*m_CommandBuffer, 0, &vertexBuffer, 1);
}


void
CommandList::BindIndexBuffer(const Buffer& buffer, const IndexType indexType, const uint64_t offset) {
   const auto nriIndexType = indexType == IndexType::UInt16 ? nri::IndexType::UINT16 : nri::IndexType::UINT32;
   m_Nri->CmdSetIndexBuffer(*m_CommandBuffer, buffer.GetNriBuffer(), offset, nriIndexType);
   m_IsIndexBufferBound = true;
}


void
CommandList::BindDescriptorSet(const uint32_t setIndex, const DescriptorSet& descriptorSet) {
   PKZL_CORE_ASSERT(m_BoundPipeline, "BindPipeline() must be called before BindDescriptorSet()");
   PKZL_CORE_ASSERT(setIndex < m_BoundPipeline->GetDescriptorSetLayouts().size(), "The bound pipeline has no descriptor set at this index");

   const nri::SetDescriptorSetDesc desc = {
      .setIndex = setIndex,
      .descriptorSet = &descriptorSet.GetNriDescriptorSet(),
      .bindPoint = GetBindPoint(*m_BoundPipeline),
   };
   m_Nri->CmdSetDescriptorSet(*m_CommandBuffer, desc);
}


void
CommandList::PushConstants(const std::span<const std::byte> data) {
   PKZL_CORE_ASSERT(m_BoundPipeline, "BindPipeline() must be called before PushConstants()");
   PKZL_CORE_ASSERT(data.size() <= m_BoundPipeline->GetPushConstantsSize(), "More push constants than the pipeline's pushConstantsSize");

   const nri::SetRootConstantsDesc desc = {
      .rootConstantIndex = 0,
      .data = data.data(),
      .size = static_cast<uint32_t>(data.size()),
      .offset = 0,
      .bindPoint = GetBindPoint(*m_BoundPipeline),
   };
   m_Nri->CmdSetRootConstants(*m_CommandBuffer, desc);
}


void
CommandList::SetRootDescriptor(const uint32_t index, const Buffer& buffer) {
   PKZL_CORE_ASSERT(m_BoundPipeline, "BindPipeline() must be called before SetRootDescriptor()");
   const auto& rootDescriptors = m_BoundPipeline->GetRootDescriptors();
   PKZL_CORE_ASSERT(index < rootDescriptors.size(), "The bound pipeline has no root descriptor at this index");

   nri::Descriptor* descriptor = nullptr;
   switch (rootDescriptors[index].type) {
      case DescriptorType::StructuredBuffer:
         descriptor = &buffer.GetNriShaderResourceView();
         break;
      case DescriptorType::StorageStructuredBuffer:
         descriptor = &buffer.GetNriStorageView();
         break;
      case DescriptorType::ConstantBuffer:
      default:
         descriptor = &buffer.GetNriConstantBufferView();
         break;
   }

   const nri::SetRootDescriptorDesc desc = {
      .rootDescriptorIndex = index,
      .descriptor = descriptor,
      .offset = 0,
      .bindPoint = GetBindPoint(*m_BoundPipeline),
   };
   m_Nri->CmdSetRootDescriptor(*m_CommandBuffer, desc);
}


void
CommandList::Draw(const uint32_t vertexCount, const uint32_t instanceCount, const uint32_t firstVertex, const uint32_t firstInstance) {
   PKZL_CORE_ASSERT(m_BoundPipeline, "BindPipeline() must be called before Draw()");
   m_Nri->CmdDraw(*m_CommandBuffer, {vertexCount, instanceCount, firstVertex, firstInstance});
}


void
CommandList::DrawIndexed(const uint32_t indexCount, const uint32_t instanceCount, const uint32_t firstIndex, const int32_t vertexOffset, const uint32_t firstInstance) {
   PKZL_CORE_ASSERT(m_BoundPipeline, "BindPipeline() must be called before DrawIndexed()");
   PKZL_CORE_ASSERT(m_IsIndexBufferBound, "BindIndexBuffer() must be called before DrawIndexed()");
   m_Nri->CmdDrawIndexed(*m_CommandBuffer, {indexCount, instanceCount, firstIndex, vertexOffset, firstInstance});
}


void
CommandList::Dispatch(const uint32_t groupCountX, const uint32_t groupCountY, const uint32_t groupCountZ) {
   PKZL_CORE_ASSERT(m_BoundPipeline && m_BoundPipeline->IsCompute(), "A compute pipeline must be bound before Dispatch()");
   m_Nri->CmdDispatch(*m_CommandBuffer, {groupCountX, groupCountY, groupCountZ});
}


void
CommandList::TransitionTexture(const Texture& texture, const TextureState before, const TextureState after, const uint32_t firstMip, const uint32_t mipCount) {
   PKZL_CORE_ASSERT(firstMip < texture.GetMipCount(), "firstMip is beyond the texture's mip levels");
   nri::TextureBarrierDesc barrier = {};
   barrier.texture = &texture.GetNriTexture();
   barrier.before = ToNri(before, texture.GetSampleCount());
   barrier.after = ToNri(after, texture.GetSampleCount());
   barrier.mipOffset = static_cast<nri::Dim_t>(firstMip);
   barrier.mipNum = static_cast<nri::Dim_t>(mipCount); // 0 is NRI's REMAINING
   barrier.layerNum = nri::REMAINING;

   nri::BarrierDesc desc = {};
   desc.textures = &barrier;
   desc.textureNum = 1;
   m_Nri->CmdBarrier(*m_CommandBuffer, desc);
}


void
CommandList::TransitionBuffer(const Buffer& buffer, const BufferState before, const BufferState after) {
   nri::BufferBarrierDesc barrier = {};
   barrier.buffer = &buffer.GetNriBuffer();
   barrier.before = ToNri(before);
   barrier.after = ToNri(after);

   nri::BarrierDesc desc = {};
   desc.buffers = &barrier;
   desc.bufferNum = 1;
   m_Nri->CmdBarrier(*m_CommandBuffer, desc);
}


void
CommandList::CopyTexture(const Texture& source, const Texture& destination, const uint32_t destinationMip) {
   PKZL_CORE_ASSERT(destinationMip < destination.GetMipCount(), "CopyTexture() destinationMip is beyond the destination's mip levels");
   PKZL_CORE_ASSERT(source.GetFormat() == destination.GetFormat(), "CopyTexture() needs textures of the same format");
   PKZL_CORE_ASSERT(GetMipDimension(destination.GetWidth(), destinationMip) == source.GetWidth() && GetMipDimension(destination.GetHeight(), destinationMip) == source.GetHeight(), "CopyTexture() needs the destination level to be the size of the source");

   // Explicit regions, rather than none: with none, NRI copies every mip level of the whole
   // resource, which needs the two textures to match level for level.
   const nri::TextureRegionDesc sourceRegion = {
      .width = nri::WHOLE_SIZE,
      .height = nri::WHOLE_SIZE,
      .depth = nri::WHOLE_SIZE,
      .mipOffset = 0,
      .layerOffset = 0,
      .planes = nri::PlaneBits::ALL,
   };
   nri::TextureRegionDesc destinationRegion = sourceRegion;
   destinationRegion.mipOffset = static_cast<nri::Dim_t>(destinationMip);
   m_Nri->CmdCopyTexture(*m_CommandBuffer, destination.GetNriTexture(), &destinationRegion, source.GetNriTexture(), &sourceRegion);
}


void
CommandList::CopyTextureToBuffer(const Texture& texture, const ScissorRect& region, const Buffer& buffer, const uint32_t rowPitch) {
   PKZL_CORE_ASSERT(buffer.IsHostReadable(), "CopyTextureToBuffer() needs a buffer created with isHostReadable");
   PKZL_CORE_ASSERT(region.x >= 0 && region.y >= 0 && region.x + region.width <= texture.GetWidth() && region.y + region.height <= texture.GetHeight(), "CopyTextureToBuffer() region must be inside the texture");
   PKZL_CORE_ASSERT(static_cast<uint64_t>(rowPitch) * region.height <= buffer.GetSize(), "CopyTextureToBuffer() buffer is too small for the region");

   const nri::TextureRegionDesc source = {
      .x = static_cast<nri::Dim_t>(region.x),
      .y = static_cast<nri::Dim_t>(region.y),
      .z = 0,
      .width = static_cast<nri::Dim_t>(region.width),
      .height = static_cast<nri::Dim_t>(region.height),
      .depth = 1,
      .mipOffset = 0,
      .layerOffset = 0,
      .planes = nri::PlaneBits::ALL,
   };
   const nri::TextureDataLayoutDesc destination = {
      .offset = 0,
      .rowPitch = rowPitch,
      .slicePitch = rowPitch * region.height,
   };
   m_Nri->CmdReadbackTextureToBuffer(*m_CommandBuffer, buffer.GetNriBuffer(), destination, texture.GetNriTexture(), source);

   // On Vulkan, writes by the GPU are not visible to the CPU until a barrier makes them
   // available to the host. Waiting for the frame's fence then makes them visible. This is a
   // global (memory) barrier rather than one on the buffer: it has the same effect, and NRI's
   // validation rejects host access in buffer barriers.
   nri::GlobalBarrierDesc barrier = {};
   barrier.before = {nri::AccessBits::COPY_DESTINATION, nri::StageBits::COPY};
   barrier.after = {nri::AccessBits::HOST_READ, nri::StageBits::HOST};

   nri::BarrierDesc desc = {};
   desc.globals = &barrier;
   desc.globalNum = 1;
   m_Nri->CmdBarrier(*m_CommandBuffer, desc);
}


nri::CommandBuffer&
CommandList::GetNriCommandBuffer() const {
   return *m_CommandBuffer;
}


GpuProfiler*
CommandList::GetGpuProfiler() const {
   return m_GpuProfiler;
}

}
