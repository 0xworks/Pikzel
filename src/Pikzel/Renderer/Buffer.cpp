#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Nri.h"

#include <cstring>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

nri::BufferUsageBits
ToNri(const BufferUsage usage) {
   auto bits = nri::BufferUsageBits::NONE;
   if (HasFlag(usage, BufferUsage::Vertex)) {
      bits |= nri::BufferUsageBits::VERTEX;
   }
   if (HasFlag(usage, BufferUsage::Index)) {
      bits |= nri::BufferUsageBits::INDEX;
   }
   if (HasFlag(usage, BufferUsage::Constant)) {
      bits |= nri::BufferUsageBits::CONSTANT;
   }
   if (HasFlag(usage, BufferUsage::ShaderResource)) {
      bits |= nri::BufferUsageBits::SHADER_RESOURCE;
   }
   if (HasFlag(usage, BufferUsage::Storage)) {
      bits |= nri::BufferUsageBits::SHADER_RESOURCE_STORAGE;
   }
   return bits;
}


// After the upload, the buffer is transitioned to the access its usage implies, so that
// it is ready to use without a further barrier.
nri::AccessBits
GetAccessForUsage(const BufferUsage usage) {
   auto access = nri::AccessBits::NONE;
   if (HasFlag(usage, BufferUsage::Vertex)) {
      access |= nri::AccessBits::VERTEX_BUFFER;
   }
   if (HasFlag(usage, BufferUsage::Index)) {
      access |= nri::AccessBits::INDEX_BUFFER;
   }
   if (HasFlag(usage, BufferUsage::Constant)) {
      access |= nri::AccessBits::CONSTANT_BUFFER;
   }
   if (HasFlag(usage, BufferUsage::ShaderResource)) {
      access |= nri::AccessBits::SHADER_RESOURCE;
   }
   if (HasFlag(usage, BufferUsage::Storage)) {
      access |= nri::AccessBits::SHADER_RESOURCE_STORAGE;
   }
   return access;
}


uint64_t
AlignUp(const uint64_t value, const uint64_t alignment) {
   return (value + alignment - 1) / alignment * alignment;
}

}


Buffer::Buffer(GraphicsDevice& device, const BufferSettings& settings)
: m_Device(&device) {
   Create(settings);
}


Buffer::Buffer(GraphicsDevice& device, const BufferUsage usage, const std::span<const std::byte> data, const uint32_t structureStride)
: m_Device(&device) {
   Create({.size = data.size(), .usage = usage, .structureStride = structureStride, .isHostWritable = false});

   try {
      nri::BufferUploadDesc uploadDesc = {};
      uploadDesc.data = data.data();
      uploadDesc.buffer = m_Buffer;
      uploadDesc.after = {GetAccessForUsage(usage)};
      CheckNri(device.GetNri().UploadData(device.GetGraphicsQueue(), nullptr, 0, &uploadDesc, 1), "UploadData");
   } catch (...) {
      Release();
      throw;
   }
}


Buffer::~Buffer() {
   Release();
}


Buffer::Buffer(Buffer&& other) noexcept
: m_Device(std::exchange(other.m_Device, nullptr))
, m_Buffer(std::exchange(other.m_Buffer, nullptr))
, m_ConstantBufferView(std::exchange(other.m_ConstantBufferView, nullptr))
, m_ShaderResourceView(std::exchange(other.m_ShaderResourceView, nullptr))
, m_StorageView(std::exchange(other.m_StorageView, nullptr))
, m_Memory(std::exchange(other.m_Memory, {}))
, m_Size(std::exchange(other.m_Size, 0))
, m_Usage(std::exchange(other.m_Usage, BufferUsage::None))
, m_IsHostWritable(std::exchange(other.m_IsHostWritable, false))
, m_IsHostReadable(std::exchange(other.m_IsHostReadable, false)) {}


Buffer&
Buffer::operator=(Buffer&& other) noexcept {
   if (this != &other) {
      Release();
      m_Device = std::exchange(other.m_Device, nullptr);
      m_Buffer = std::exchange(other.m_Buffer, nullptr);
      m_ConstantBufferView = std::exchange(other.m_ConstantBufferView, nullptr);
      m_ShaderResourceView = std::exchange(other.m_ShaderResourceView, nullptr);
      m_StorageView = std::exchange(other.m_StorageView, nullptr);
      m_Memory = std::exchange(other.m_Memory, {});
      m_Size = std::exchange(other.m_Size, 0);
      m_Usage = std::exchange(other.m_Usage, BufferUsage::None);
      m_IsHostWritable = std::exchange(other.m_IsHostWritable, false);
      m_IsHostReadable = std::exchange(other.m_IsHostReadable, false);
   }
   return *this;
}


void
Buffer::Write(const std::span<const std::byte> data, const uint64_t offset) {
   PKZL_CORE_ASSERT(m_IsHostWritable, "Write() needs a buffer created with isHostWritable");
   PKZL_CORE_ASSERT(offset + data.size() <= m_Size, "Write() past the end of the buffer");

   // NRI keeps host-visible memory persistently mapped, so Map is cheap. Unmap is still
   // called because on Vulkan it flushes CPU caches if the memory is not host-coherent.
   const auto& nri = m_Device->GetNri();
   void* destination = nri.MapBuffer(*m_Buffer, offset, data.size());
   if (!destination) {
      throw std::runtime_error("MapBuffer failed");
   }
   std::memcpy(destination, data.data(), data.size());
   nri.UnmapBuffer(*m_Buffer);
}


void
Buffer::Read(const std::span<std::byte> data, const uint64_t offset) const {
   PKZL_CORE_ASSERT(m_IsHostReadable, "Read() needs a buffer created with isHostReadable");
   PKZL_CORE_ASSERT(offset + data.size() <= m_Size, "Read() past the end of the buffer");

   // On Vulkan, mapping invalidates CPU caches if the memory is not host-coherent, so the
   // CPU sees what the GPU wrote rather than stale cached data.
   const auto& nri = m_Device->GetNri();
   const void* source = nri.MapBuffer(*m_Buffer, offset, data.size());
   if (!source) {
      throw std::runtime_error("MapBuffer failed");
   }
   std::memcpy(data.data(), source, data.size());
   nri.UnmapBuffer(*m_Buffer);
}


uint64_t
Buffer::GetSize() const {
   return m_Size;
}


BufferUsage
Buffer::GetUsage() const {
   return m_Usage;
}


bool
Buffer::IsHostWritable() const {
   return m_IsHostWritable;
}


bool
Buffer::IsHostReadable() const {
   return m_IsHostReadable;
}


nri::Buffer&
Buffer::GetNriBuffer() const {
   return *m_Buffer;
}


nri::Descriptor&
Buffer::GetNriConstantBufferView() const {
   PKZL_CORE_ASSERT(m_ConstantBufferView, "Only buffers created with BufferUsage::Constant have a constant buffer view");
   return *m_ConstantBufferView;
}


nri::Descriptor&
Buffer::GetNriShaderResourceView() const {
   PKZL_CORE_ASSERT(m_ShaderResourceView, "Only buffers created with BufferUsage::ShaderResource have a shader resource view");
   return *m_ShaderResourceView;
}


nri::Descriptor&
Buffer::GetNriStorageView() const {
   PKZL_CORE_ASSERT(m_StorageView, "Only buffers created with BufferUsage::Storage have a storage view");
   return *m_StorageView;
}


void
Buffer::Create(const BufferSettings& settings) {
   PKZL_CORE_ASSERT(settings.size > 0, "A buffer cannot be empty");
   PKZL_CORE_ASSERT(!(settings.isHostWritable && settings.isHostReadable), "A buffer is host-writable or host-readable, not both");
   PKZL_CORE_ASSERT(settings.structureStride > 0 || !(HasFlag(settings.usage, BufferUsage::ShaderResource) || HasFlag(settings.usage, BufferUsage::Storage)), "A ShaderResource or Storage buffer needs a structureStride");

   m_Size = settings.size;
   m_Usage = settings.usage;
   m_IsHostWritable = settings.isHostWritable;
   m_IsHostReadable = settings.isHostReadable;

   const auto& nri = m_Device->GetNri();
   const auto& deviceDesc = nri.GetDeviceDesc(m_Device->GetDevice());
   const bool isConstantBuffer = HasFlag(settings.usage, BufferUsage::Constant);

   nri::BufferDesc desc = {};
   desc.size = isConstantBuffer ? AlignUp(settings.size, deviceDesc.memoryAlignment.constantBufferOffset) : settings.size;
   desc.structureStride = settings.structureStride;
   desc.usage = ToNri(settings.usage);
   CheckNri(nri.CreateBuffer(m_Device->GetDevice(), desc, m_Buffer), "CreateBuffer");

   // The constructor can still throw from here on, and the destructor does not run for an
   // object whose constructor threw, so release what has been created so far on failure.
   try {
      nri::ResourceGroupDesc resourceGroupDesc = {};
      resourceGroupDesc.memoryLocation = settings.isHostWritable ? nri::MemoryLocation::DEVICE_UPLOAD : (settings.isHostReadable ? nri::MemoryLocation::HOST_READBACK : nri::MemoryLocation::DEVICE);
      resourceGroupDesc.buffers = &m_Buffer;
      resourceGroupDesc.bufferNum = 1;

      m_Memory.resize(nri.CalculateAllocationNumber(m_Device->GetDevice(), resourceGroupDesc), nullptr);
      CheckNri(nri.AllocateAndBindMemory(m_Device->GetDevice(), resourceGroupDesc, m_Memory.data()), "AllocateAndBindMemory");

      if (isConstantBuffer) {
         const nri::BufferViewDesc viewDesc = {
            .buffer = m_Buffer,
            .type = nri::BufferView::CONSTANT_BUFFER,
            .offset = 0,
            .size = desc.size,
         };
         CheckNri(nri.CreateBufferView(viewDesc, m_ConstantBufferView), "CreateBufferView");
      }
      if (HasFlag(settings.usage, BufferUsage::ShaderResource)) {
         const nri::BufferViewDesc viewDesc = {
            .buffer = m_Buffer,
            .type = nri::BufferView::STRUCTURED_BUFFER,
            .offset = 0,
            .size = nri::WHOLE_SIZE,
            .structureStride = settings.structureStride,
         };
         CheckNri(nri.CreateBufferView(viewDesc, m_ShaderResourceView), "CreateBufferView");
      }
      if (HasFlag(settings.usage, BufferUsage::Storage)) {
         const nri::BufferViewDesc viewDesc = {
            .buffer = m_Buffer,
            .type = nri::BufferView::STORAGE_STRUCTURED_BUFFER,
            .offset = 0,
            .size = nri::WHOLE_SIZE,
            .structureStride = settings.structureStride,
         };
         CheckNri(nri.CreateBufferView(viewDesc, m_StorageView), "CreateBufferView");
      }
   } catch (...) {
      Release();
      throw;
   }
}


// The caller is responsible for making sure the GPU is no longer using the buffer.
void
Buffer::Release() {
   if (!m_Device) {
      return;
   }
   const auto& nri = m_Device->GetNri();
   nri.DestroyDescriptor(m_ConstantBufferView);
   nri.DestroyDescriptor(m_ShaderResourceView);
   nri.DestroyDescriptor(m_StorageView);
   nri.DestroyBuffer(m_Buffer);
   for (nri::Memory* memory : m_Memory) {
      nri.FreeMemory(memory);
   }
   m_ConstantBufferView = nullptr;
   m_ShaderResourceView = nullptr;
   m_StorageView = nullptr;
   m_Buffer = nullptr;
   m_Memory.clear();
   m_Device = nullptr;
}

}
