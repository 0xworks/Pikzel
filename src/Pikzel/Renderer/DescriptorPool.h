#pragma once

#include <cstdint>

namespace nri {
struct DescriptorPool;
}

namespace Pikzel {

class GraphicsDevice;

// The most of each kind of descriptor, and of sets, that a pool can hand out in total.
struct DescriptorPoolSettings {
   uint32_t setCount = 0;
   uint32_t constantBufferCount = 0;
   uint32_t textureCount = 0;
   uint32_t samplerCount = 0;
   uint32_t storageTextureCount = 0;
   uint32_t structuredBufferCount = 0;
   uint32_t storageStructuredBufferCount = 0;
};

// A pool of descriptor sets for short-lived, one-off GPU work, released all at once.
//
// Descriptor sets cannot be returned to a pool one by one. The device's pool gets around that
// by reusing the sets of destroyed DescriptorSets (see DescriptorSetRecycler), but its size is
// fixed, and a burst of one-off work, such as making an environment's maps (done again
// whenever its colors are edited), would need room in it for every pass's set at once. Such
// work makes its sets from a pool of its own instead, sized for exactly what it needs, and
// destroying the pool reclaims every set in it.
//
// A command buffer reads its descriptor sets through the pool it was begun with, so sets
// from this pool can only be bound in commands recorded for them alone, through
// GraphicsDevice::RunCommands. The frame's command buffers use the device's pool.
//
// The pool must outlive the GPU's use of its sets. RunCommands waits for the GPU, so a pool
// made just before it and destroyed just after is safe.
class DescriptorPool {
public:
   DescriptorPool(GraphicsDevice& device, const DescriptorPoolSettings& settings);
   ~DescriptorPool();

   DescriptorPool(const DescriptorPool&) = delete;
   DescriptorPool& operator=(const DescriptorPool&) = delete;
   DescriptorPool(DescriptorPool&&) = delete;
   DescriptorPool& operator=(DescriptorPool&&) = delete;

   // Renderer internal.
   nri::DescriptorPool& GetNriDescriptorPool() const;

private:
   GraphicsDevice& m_Device;
   nri::DescriptorPool* m_DescriptorPool = nullptr;
};

}
