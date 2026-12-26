#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/DescriptorPool.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Nri.h"
#include "Pikzel/Renderer/Sampler.h"
#include "Pikzel/Renderer/Texture.h"

#include <format>
#include <stdexcept>
#include <utility>

namespace Pikzel {

DescriptorSet::DescriptorSet(GraphicsDevice& device, const Pipeline& pipeline, const uint32_t setIndex)
: DescriptorSet(device, pipeline, setIndex, device.GetDescriptorPool(), true) {}


DescriptorSet::DescriptorSet(GraphicsDevice& device, const Pipeline& pipeline, const uint32_t setIndex, const DescriptorPool& pool)
: DescriptorSet(device, pipeline, setIndex, pool.GetNriDescriptorPool(), false) {}


DescriptorSet::DescriptorSet(GraphicsDevice& device, const Pipeline& pipeline, const uint32_t setIndex, nri::DescriptorPool& pool, const bool isRecycled)
: m_Device(&device)
, m_SetIndex(setIndex) {
   const auto& layouts = pipeline.GetDescriptorSetLayouts();
   if (setIndex >= layouts.size()) {
      throw std::invalid_argument(std::format("The pipeline has {} descriptor sets, so there is no set {}", layouts.size(), setIndex));
   }
   m_Layout = layouts[setIndex];

   if (isRecycled) {
      m_LayoutId = pipeline.GetLayoutId();
      m_DescriptorSet = device.GetDescriptorSetRecycler().Take(m_LayoutId, setIndex);
   }
   // A new set's layout comes from the pipeline layout, which already describes it.
   if (!m_DescriptorSet && isRecycled) {
      m_DescriptorSet = &device.AllocateDescriptorSet(pipeline.GetNriPipelineLayout(), setIndex);
   } else if (!m_DescriptorSet) {
      CheckNri(device.GetNri().AllocateDescriptorSets(pool, pipeline.GetNriPipelineLayout(), setIndex, &m_DescriptorSet, 1, 0), "AllocateDescriptorSets");
   }
}


DescriptorSet::~DescriptorSet() {
   Release();
}


DescriptorSet::DescriptorSet(DescriptorSet&& other) noexcept
: m_Device(std::exchange(other.m_Device, nullptr))
, m_Layout(std::move(other.m_Layout))
, m_DescriptorSet(std::exchange(other.m_DescriptorSet, nullptr))
, m_LayoutId(std::exchange(other.m_LayoutId, 0))
, m_SetIndex(other.m_SetIndex) {}


DescriptorSet&
DescriptorSet::operator=(DescriptorSet&& other) noexcept {
   if (this != &other) {
      Release();
      m_Device = std::exchange(other.m_Device, nullptr);
      m_Layout = std::move(other.m_Layout);
      m_DescriptorSet = std::exchange(other.m_DescriptorSet, nullptr);
      m_LayoutId = std::exchange(other.m_LayoutId, 0);
      m_SetIndex = other.m_SetIndex;
   }
   return *this;
}


void
DescriptorSet::SetConstantBuffer(const uint32_t rangeIndex, const Buffer& buffer, const uint32_t arrayIndex) {
   Update(rangeIndex, DescriptorType::ConstantBuffer, buffer.GetNriConstantBufferView(), arrayIndex);
}


void
DescriptorSet::SetTexture(const uint32_t rangeIndex, const Texture& texture, const uint32_t arrayIndex) {
   Update(rangeIndex, DescriptorType::Texture, texture.GetNriShaderResourceView(), arrayIndex);
}


void
DescriptorSet::SetSampler(const uint32_t rangeIndex, const Sampler& sampler, const uint32_t arrayIndex) {
   Update(rangeIndex, DescriptorType::Sampler, sampler.GetNriSampler(), arrayIndex);
}


void
DescriptorSet::SetStructuredBuffer(const uint32_t rangeIndex, const Buffer& buffer, const uint32_t arrayIndex) {
   Update(rangeIndex, DescriptorType::StructuredBuffer, buffer.GetNriShaderResourceView(), arrayIndex);
}


void
DescriptorSet::SetStorageStructuredBuffer(const uint32_t rangeIndex, const Buffer& buffer, const uint32_t arrayIndex) {
   Update(rangeIndex, DescriptorType::StorageStructuredBuffer, buffer.GetNriStorageView(), arrayIndex);
}


void
DescriptorSet::SetTextureMipLevel(const uint32_t rangeIndex, const Texture& texture, const uint32_t mipLevel, const uint32_t arrayIndex) {
   Update(rangeIndex, DescriptorType::Texture, texture.GetNriShaderResourceView(mipLevel), arrayIndex);
}


void
DescriptorSet::SetStorageTexture(const uint32_t rangeIndex, const Texture& texture, const uint32_t mipLevel, const uint32_t arrayIndex) {
   Update(rangeIndex, DescriptorType::StorageTexture, texture.GetNriStorageView(mipLevel), arrayIndex);
}


nri::DescriptorSet&
DescriptorSet::GetNriDescriptorSet() const {
   return *m_DescriptorSet;
}


// Sets from a DescriptorPool of their own are reclaimed with the pool, so only those from the
// device's pool are handed back.
void
DescriptorSet::Release() {
   if (m_DescriptorSet && m_LayoutId != 0) {
      m_Device->GetDescriptorSetRecycler().Give(m_LayoutId, m_SetIndex, *m_DescriptorSet);
   }
   m_DescriptorSet = nullptr;
   m_LayoutId = 0;
}


// Copies the descriptor (a texture view, buffer view or sampler, created by the resource
// itself) into a slot of the set.
void
DescriptorSet::Update(const uint32_t rangeIndex, const DescriptorType type, nri::Descriptor& descriptor, const uint32_t arrayIndex) {
   if (rangeIndex >= m_Layout.ranges.size()) {
      throw std::invalid_argument(std::format("The descriptor set has {} ranges, so there is no range {}", m_Layout.ranges.size(), rangeIndex));
   }
   const auto& range = m_Layout.ranges[rangeIndex];
   if (range.type != type) {
      throw std::invalid_argument(std::format("Descriptor range {} holds a different type of resource", rangeIndex));
   }
   if (arrayIndex >= range.count) {
      throw std::invalid_argument(std::format("Descriptor range {} has {} descriptors, so there is no index {}", rangeIndex, range.count, arrayIndex));
   }

   nri::Descriptor* const descriptors[] = {&descriptor};
   const nri::UpdateDescriptorRangeDesc update = {
      .descriptorSet = m_DescriptorSet,
      .rangeIndex = rangeIndex,
      .baseDescriptor = arrayIndex,
      .descriptors = descriptors,
      .descriptorNum = 1,
   };
   m_Device->GetNri().UpdateDescriptorRanges(&update, 1);
}

}
