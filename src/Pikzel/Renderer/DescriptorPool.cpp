#include "Pikzel/Renderer/DescriptorPool.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Nri.h"

namespace Pikzel {

DescriptorPool::DescriptorPool(GraphicsDevice& device, const DescriptorPoolSettings& settings)
: m_Device(device) {
   nri::DescriptorPoolDesc desc = {};
   desc.descriptorSetMaxNum = settings.setCount;
   desc.constantBufferMaxNum = settings.constantBufferCount;
   desc.textureMaxNum = settings.textureCount;
   desc.samplerMaxNum = settings.samplerCount;
   desc.storageTextureMaxNum = settings.storageTextureCount;
   desc.structuredBufferMaxNum = settings.structuredBufferCount;
   desc.storageStructuredBufferMaxNum = settings.storageStructuredBufferCount;
   CheckNri(device.GetNri().CreateDescriptorPool(device.GetDevice(), desc, m_DescriptorPool), "CreateDescriptorPool");
}


// The caller is responsible for making sure the GPU is no longer using the pool's sets.
DescriptorPool::~DescriptorPool() {
   m_Device.GetNri().DestroyDescriptorPool(m_DescriptorPool);
}


nri::DescriptorPool&
DescriptorPool::GetNriDescriptorPool() const {
   return *m_DescriptorPool;
}

}
