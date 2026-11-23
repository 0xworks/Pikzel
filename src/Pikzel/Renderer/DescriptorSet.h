#pragma once

#include "Pikzel/Renderer/Pipeline.h"

#include <cstdint>

namespace nri {
struct Descriptor;
struct DescriptorPool;
struct DescriptorSet;
}

namespace Pikzel {

class Buffer;
class DescriptorPool;
class GraphicsDevice;
class Sampler;
class Texture;

// A group of resource bindings (constant buffers, textures, samplers) that shaders read,
// matching one DescriptorSetLayout of a pipeline.
//
// Shaders do not see resources directly. They see descriptors: small GPU-readable records
// that say where a resource is and how to interpret it. A descriptor set is a block of
// descriptor slots, laid out as its DescriptorSetLayout describes, which is bound with a
// single CommandList::BindDescriptorSet call. Grouping resources into sets lets a renderer
// bind everything a material needs at once, and leave per-frame data bound across draws.
//
// Lifetime and updates
// --------------------
// A set only refers to resources; the resources must stay alive while it is in use. The
// Set* functions write descriptors immediately, so they must not be called while a frame
// that uses the set may still be executing on the GPU. Sets that change every frame are
// therefore kept once per frame in flight, like the buffers they point to.
//
// Descriptor sets are allocated from the GraphicsDevice's descriptor pool and, as NRI
// works, are never returned to it individually: the pool is only reclaimed as a whole.
// Instead, a DescriptorSet that is destroyed hands its set to the device's
// DescriptorSetRecycler, and the next DescriptorSet made for the same pipeline and set index
// takes it back, so the pool only needs to hold the most sets alive at once. Destroying a
// DescriptorSet therefore has the same rule as destroying a buffer: no frame in flight may
// still be using it, because its set may be rewritten straight away.
//
// Allocating is still not free, so sets are made up front (per material, per frame in
// flight) rather than per draw. One-off work that is thrown away afterwards, and may be
// repeated, makes its sets from a DescriptorPool of its own instead, which is reclaimed when
// it is destroyed; those sets are not recycled. A future renderer is likely to move to
// bindless resources, where shaders index one large array of descriptors and this kind of set
// is barely needed.
class DescriptorSet {
public:
   // Allocates a set matching pipeline's descriptor set layout number setIndex (an index
   // into GraphicsPipelineSettings::descriptorSets). The set can then be bound to any
   // pipeline with an identical layout in that position.
   DescriptorSet(GraphicsDevice& device, const Pipeline& pipeline, uint32_t setIndex);

   // As above, but from pool rather than the device's pool. The set is only valid while
   // the pool lives, and only in commands run with that pool (see DescriptorPool).
   DescriptorSet(GraphicsDevice& device, const Pipeline& pipeline, uint32_t setIndex, const DescriptorPool& pool);

   ~DescriptorSet();

   // A set is owned by exactly one DescriptorSet, which gives it back when destroyed.
   DescriptorSet(const DescriptorSet&) = delete;
   DescriptorSet& operator=(const DescriptorSet&) = delete;
   DescriptorSet(DescriptorSet&& other) noexcept;
   DescriptorSet& operator=(DescriptorSet&& other) noexcept;

   // Each function fills one descriptor of the range rangeIndex (an index into the
   // DescriptorSetLayout's ranges), at arrayIndex within the range. The range's type must
   // match: a ConstantBuffer range takes a buffer created with BufferUsage::Constant, and
   // so on.
   void SetConstantBuffer(uint32_t rangeIndex, const Buffer& buffer, uint32_t arrayIndex = 0);
   void SetTexture(uint32_t rangeIndex, const Texture& texture, uint32_t arrayIndex = 0);
   void SetSampler(uint32_t rangeIndex, const Sampler& sampler, uint32_t arrayIndex = 0);

   // A buffer created with BufferUsage::ShaderResource, for a StructuredBuffer range, or with
   // BufferUsage::Storage, for a StorageStructuredBuffer range.
   void SetStructuredBuffer(uint32_t rangeIndex, const Buffer& buffer, uint32_t arrayIndex = 0);
   void SetStorageStructuredBuffer(uint32_t rangeIndex, const Buffer& buffer, uint32_t arrayIndex = 0);

   // A single mip level of a texture created with ShaderResource and Storage usage, for a
   // compute pass that reads one level while writing another (see Texture).
   void SetTextureMipLevel(uint32_t rangeIndex, const Texture& texture, uint32_t mipLevel, uint32_t arrayIndex = 0);

   // A single mip level of a texture created with Storage usage, for a StorageTexture range.
   void SetStorageTexture(uint32_t rangeIndex, const Texture& texture, uint32_t mipLevel, uint32_t arrayIndex = 0);

   // Renderer internal.
   nri::DescriptorSet& GetNriDescriptorSet() const;

private:
   // isRecycled says whether the set comes from, and goes back to, the device's recycler,
   // which only sets from the device's pool can.
   DescriptorSet(GraphicsDevice& device, const Pipeline& pipeline, uint32_t setIndex, nri::DescriptorPool& pool, bool isRecycled);

   void Release();
   void Update(uint32_t rangeIndex, DescriptorType type, nri::Descriptor& descriptor, uint32_t arrayIndex);

   GraphicsDevice* m_Device = nullptr;

   // A copy of the layout, so that Set* calls can be checked against it without the set
   // depending on the pipeline staying alive.
   DescriptorSetLayout m_Layout;

   // Allocated from the descriptor pool, which owns it; this object only decides when it can
   // be reused.
   nri::DescriptorSet* m_DescriptorSet = nullptr;

   // Where the set goes when this object is destroyed: the pipeline layout and set index it was
   // allocated for (see DescriptorSetRecycler). A layout id of 0 means the set is not recycled.
   uint64_t m_LayoutId = 0;
   uint32_t m_SetIndex = 0;
};

}
