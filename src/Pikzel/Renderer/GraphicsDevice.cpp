#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DescriptorPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/Nri.h"

#include <cstdlib>
#include <format>
#include <stdexcept>

namespace Pikzel {

namespace {

// How many descriptor sets the device's pool holds.
constexpr uint32_t s_MaxDescriptorSets = 4096;


nri::GraphicsAPI
ToNri(const GraphicsApi api) {
   switch (api) {
      case GraphicsApi::D3D12:
         return nri::GraphicsAPI::D3D12;
      case GraphicsApi::Vulkan:
      default:
         return nri::GraphicsAPI::VK;
   }
}


// Forwards NRI's diagnostics (including validation messages) to the engine log.
void
NriMessageCallback(const nri::Message messageType, const char* file, const uint32_t line, const char* message, void*) {
   switch (messageType) {
      case nri::Message::INFO:
         PKZL_CORE_LOG_DEBUG("NRI: {}", message);
         break;
      case nri::Message::WARNING:
         PKZL_CORE_LOG_WARN("NRI: {}", message);
         break;
      case nri::Message::ERROR:
      default:
         PKZL_CORE_LOG_ERROR("NRI: {} ({}:{})", message, file, line);
         break;
   }
}


// Does nothing, in place of NRI's default, which is a debug break (see its use below).
void
NriContinueAfterError(void*) {}


// Sets an environment variable for this process, unless it is already set.
void
SetEnvironmentVariableDefault(const char* name, const char* value) {
#ifdef _WIN32
   // MSVC deprecates std::getenv. getenv_s with no buffer reports the value's size, which
   // is non-zero if the variable is set.
   std::size_t size = 0;
   getenv_s(&size, nullptr, 0, name);
   if (size == 0) {
      // Also updates the process environment block, which is where the layer looks.
      _putenv_s(name, value);
   }
#else
   setenv(name, value, 0);
#endif
}


// NRI creates the Vulkan instance itself and chooses which validation layer features to
// enable, without an option for synchronisation validation. The layer also reads its
// settings from environment variables when the instance is created, named
// VK_KHRONOS_VALIDATION_<SETTING>, so setting them in this process beforehand turns the
// feature on. Values already in the environment win, so a developer can still turn either
// setting on or off from outside.
void
RequestVulkanSyncValidation() {
   SetEnvironmentVariableDefault("VK_KHRONOS_VALIDATION_VALIDATE_SYNC", "true");

   // By default, synchronisation validation only sees accesses made by commands that name
   // their resources directly: attachments, copies, barriers. It ignores what shaders read
   // and write through descriptors, which is exactly how textures are sampled (shadow
   // maps, environment maps) and how compute shaders write storage textures, so most
   // hazards the engine can make would go unnoticed. This heuristic finds those accesses
   // by analysing each shader's SPIR-V. The layer warns that it can report false
   // positives; none have shown up in the engine's examples.
   SetEnvironmentVariableDefault("VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC", "true");
}

}


std::string_view
ToString(const GraphicsApi api) {
   switch (api) {
      case GraphicsApi::Vulkan:
         return "Vulkan";
      case GraphicsApi::D3D12:
         return "D3D12";
   }
   return "Unknown";
}


bool
IsGraphicsApiAvailable(const GraphicsApi api) {
   switch (api) {
      case GraphicsApi::Vulkan:
         return true;
      case GraphicsApi::D3D12:
#ifdef PKZL_HAS_D3D12
         return true;
#else
         return false;
#endif
   }
   return false;
}


GraphicsDevice::GraphicsDevice(const GraphicsDeviceSettings& settings)
: m_Nri(std::make_unique<NriInterface>())
, m_Api(settings.api) {
   // NRI would also fail for a backend it was built without, but with a less helpful message.
   if (!IsGraphicsApiAvailable(settings.api)) {
      throw std::runtime_error(std::format("{} support was not compiled into the engine (configure with PKZL_ENABLE_D3D12=ON)", ToString(settings.api)));
   }

   // NRI returns adapters sorted with the most capable first (discrete GPUs, then by
   // video memory), so the first adapter that supports the API is a sensible default.
   nri::AdapterDesc adapterDesc = {};
   uint32_t adapterCount = 1;
   CheckNri(nri::nriEnumerateAdapters(&adapterDesc, adapterCount, ToNri(settings.api)), "nriEnumerateAdapters");
   if (adapterCount == 0) {
      throw std::runtime_error(std::format("No GPU with {} support was found", ToString(settings.api)));
   }

   if (settings.api == GraphicsApi::Vulkan && settings.isApiValidationEnabled && settings.isSyncValidationEnabled) {
      RequestVulkanSyncValidation();
   }

   nri::DeviceCreationDesc deviceCreationDesc = {};
   deviceCreationDesc.graphicsAPI = ToNri(settings.api);
   deviceCreationDesc.adapterDesc = &adapterDesc;
   deviceCreationDesc.callbackInterface.MessageCallback = NriMessageCallback;
   // By default NRI triggers a debug break after reporting any error, which ends a program that is
   // not in a debugger. With validation on, that is wanted: the error is most likely a mistake in
   // the engine. Without it, what is left is mostly running out of something, such as memory, which
   // CheckNri reports as an exception that the caller may be able to carry on after (see
   // SceneRenderer::UploadLoadedAssets), so the program must live to throw it.
   if (!settings.isApiValidationEnabled && !settings.isNriValidationEnabled) {
      deviceCreationDesc.callbackInterface.AbortExecution = NriContinueAfterError;
   }
   deviceCreationDesc.enableGraphicsAPIValidation = settings.isApiValidationEnabled;
   deviceCreationDesc.enableNRIValidation = settings.isNriValidationEnabled;

   // Must match the register shifts given to the shader compiler (see cmake/Shaders.cmake).
   // Only the Vulkan backend reads these; D3D12 has a separate namespace per register kind.
   deviceCreationDesc.vkBindingOffsets = {
      .sRegister = PKZL_VK_BINDING_OFFSET_SAMPLER,
      .tRegister = PKZL_VK_BINDING_OFFSET_SHADER_RESOURCE,
      .bRegister = PKZL_VK_BINDING_OFFSET_CONSTANT_BUFFER,
      .uRegister = PKZL_VK_BINDING_OFFSET_READ_WRITE,
   };

   CheckNri(nri::nriCreateDevice(deviceCreationDesc, m_Device), "nriCreateDevice");

   // From here on the constructor can still throw, and a throwing constructor does not
   // run the destructor, so the device is released explicitly on failure.
   try {
      // NriInterface inherits from every interface table the engine uses, so each table is
      // written into the matching base-class part of m_Nri. NRI_INTERFACE expands to the
      // interface's name and size; the size guards against mismatched headers.
      CheckNri(nri::nriGetInterface(*m_Device, NRI_INTERFACE(nri::CoreInterface), static_cast<nri::CoreInterface*>(m_Nri.get())), "Get CoreInterface");
      CheckNri(nri::nriGetInterface(*m_Device, NRI_INTERFACE(nri::HelperInterface), static_cast<nri::HelperInterface*>(m_Nri.get())), "Get HelperInterface");
      CheckNri(nri::nriGetInterface(*m_Device, NRI_INTERFACE(nri::SwapChainInterface), static_cast<nri::SwapChainInterface*>(m_Nri.get())), "Get SwapChainInterface");

      // NRI creates one graphics queue by default. It can also present to a window.
      CheckNri(m_Nri->GetQueue(*m_Device, nri::QueueType::GRAPHICS, 0, m_GraphicsQueue), "GetQueue");

      // The pool has a fixed capacity, chosen generously for the engine's current needs.
      // Descriptor sets are never returned to it individually, but those of destroyed
      // DescriptorSets are reused (see DescriptorSetRecycler), so the pool only has to hold
      // the most sets alive at once.
      //
      // A SceneRenderer view takes about 60 sets, 34 constant buffers, 23 samplers and 24 storage
      // textures per frame in flight (one set per shadow pass, per bloom and scene colour mip and
      // per ambient occlusion pass, most of the latter with a sampler and a storage texture), and
      // the editor runs several renderers (the scene's, thumbnails and each asset preview), so
      // sets, constant buffers and samplers are sized for a few thousand, and storage textures
      // for a dozen or so views. It also takes three structured buffers, for its lights and their
      // clusters. Descriptors are small, so the generous counts cost little memory.
      nri::DescriptorPoolDesc poolDesc = {};
      poolDesc.descriptorSetMaxNum = s_MaxDescriptorSets;
      poolDesc.constantBufferMaxNum = 4096;
      // Each material's set holds 17 textures (see GetMaterialSetLayout), so this leaves room for
      // over 900 materials besides the renderers' own sets. That is for every SceneRenderer
      // together, each having its own copy of a material it draws, so one that shows different
      // assets over time must let go of the last ones (SceneRenderer::ReleaseAssets).
      poolDesc.textureMaxNum = 16384;
      poolDesc.samplerMaxNum = 4096;
      poolDesc.storageTextureMaxNum = 1024;
      poolDesc.structuredBufferMaxNum = 256;
      poolDesc.storageStructuredBufferMaxNum = 256;
      CheckNri(m_Nri->CreateDescriptorPool(*m_Device, poolDesc, m_DescriptorPool), "CreateDescriptorPool");
   } catch (...) {
      nri::nriDestroyDevice(m_Device);
      throw;
   }

   const auto& desc = m_Nri->GetDeviceDesc(*m_Device);
   PKZL_CORE_LOG_INFO("Graphics device: {} ({}, {} MiB video memory)", desc.adapterDesc.name, nri::nriGetGraphicsAPIString(desc.graphicsAPI), desc.adapterDesc.videoMemorySize / (1024 * 1024));
}


GraphicsDevice::~GraphicsDevice() {
   // Destructors must not throw, so the result is logged rather than passed to CheckNri.
   if (const auto result = m_Nri->DeviceWaitIdle(m_Device); result != nri::Result::SUCCESS) {
      PKZL_CORE_LOG_ERROR("DeviceWaitIdle failed during shutdown: {}", ToString(result));
   }
   m_Nri->DestroyDescriptorPool(m_DescriptorPool);
   nri::nriDestroyDevice(m_Device);
}


const NriInterface&
GraphicsDevice::GetNri() const {
   return *m_Nri;
}


nri::Device&
GraphicsDevice::GetDevice() const {
   return *m_Device;
}


nri::Queue&
GraphicsDevice::GetGraphicsQueue() const {
   return *m_GraphicsQueue;
}


nri::DescriptorPool&
GraphicsDevice::GetDescriptorPool() const {
   return *m_DescriptorPool;
}


nri::DescriptorSet&
GraphicsDevice::AllocateDescriptorSet(const nri::PipelineLayout& pipelineLayout, const uint32_t setIndex) {
   // Counted here because Vulkan does not require a driver to refuse sets beyond the pool's size.
   // Some allow them (Mesa's software driver, for one), and NRI, which has room for only as many
   // as the pool was made for, would then write past the end of its array.
   if (m_DescriptorSetCount.fetch_add(1) >= s_MaxDescriptorSets) {
      m_DescriptorSetCount.fetch_sub(1);
      throw std::runtime_error(std::format("The graphics device's descriptor pool is full: all {} sets are in use", s_MaxDescriptorSets));
   }
   nri::DescriptorSet* set = nullptr;
   try {
      CheckNri(m_Nri->AllocateDescriptorSets(*m_DescriptorPool, pipelineLayout, setIndex, &set, 1, 0), "AllocateDescriptorSets");
   } catch (...) {
      m_DescriptorSetCount.fetch_sub(1);
      throw;
   }
   return *set;
}


DescriptorSetRecycler&
GraphicsDevice::GetDescriptorSetRecycler() {
   return m_DescriptorSetRecycler;
}


void
GraphicsDevice::RunCommands(const std::function<void(CommandList&)>& record, const DescriptorPool* descriptorPool) {
   const auto& nri = *m_Nri;
   nri::CommandAllocator* allocator = nullptr;
   nri::CommandBuffer* commandBuffer = nullptr;
   nri::Fence* fence = nullptr;
   const auto release = [&] {
      nri.DestroyFence(fence);
      nri.DestroyCommandBuffer(commandBuffer);
      nri.DestroyCommandAllocator(allocator);
   };

   try {
      CheckNri(nri.CreateCommandAllocator(*m_GraphicsQueue, allocator), "CreateCommandAllocator");
      CheckNri(nri.CreateCommandBuffer(*allocator, commandBuffer), "CreateCommandBuffer");
      CheckNri(nri.CreateFence(*m_Device, {.initialValue = 0}, fence), "CreateFence");

      CheckNri(nri.BeginCommandBuffer(*commandBuffer, descriptorPool ? &descriptorPool->GetNriDescriptorPool() : m_DescriptorPool), "BeginCommandBuffer");
      CommandList commandList(nri, *commandBuffer);
      record(commandList);
      CheckNri(nri.EndCommandBuffer(*commandBuffer), "EndCommandBuffer");

      // The fence goes from 0 to 1 when the GPU has finished the commands.
      const nri::FenceSubmitDesc signal = {.fence = fence, .value = 1};
      nri::QueueSubmitDesc submitDesc = {};
      submitDesc.commandBuffers = &commandBuffer;
      submitDesc.commandBufferNum = 1;
      submitDesc.signalFences = &signal;
      submitDesc.signalFenceNum = 1;
      CheckNri(nri.QueueSubmit(*m_GraphicsQueue, submitDesc), "QueueSubmit");
      nri.Wait(*fence, 1);
   } catch (...) {
      // Every step that can throw comes before or is the submission itself, so nothing is
      // left running on the GPU.
      release();
      throw;
   }
   release();
}


void
GraphicsDevice::WaitIdle() const {
   CheckNri(m_Nri->DeviceWaitIdle(m_Device), "DeviceWaitIdle");
}


GraphicsApi
GraphicsDevice::GetApi() const {
   return m_Api;
}


uint32_t
GraphicsDevice::GetTextureCopyRowAlignment() const {
   return m_Nri->GetDeviceDesc(*m_Device).memoryAlignment.uploadBufferTextureRow;
}


bool
GraphicsDevice::IsIntegrated() const {
   return m_Nri->GetDeviceDesc(*m_Device).adapterDesc.architecture == nri::Architecture::INTEGRATED;
}


bool
GraphicsDevice::IsSampleCountSupported(const Format format, const uint32_t sampleCount) const {
   const nri::FormatSupportBits support = m_Nri->GetFormatSupport(*m_Device, ToNri(format));
   switch (sampleCount) {
      case 1:
         return true;
      case 2:
         return (support & nri::FormatSupportBits::MULTISAMPLE_2X) != 0;
      case 4:
         return (support & nri::FormatSupportBits::MULTISAMPLE_4X) != 0;
      case 8:
         return (support & nri::FormatSupportBits::MULTISAMPLE_8X) != 0;
      default:
         return false;
   }
}


std::optional<DepthResolveOp>
GraphicsDevice::GetDepthResolveOp() const {
   const nri::ResolveOpBits ops = m_Nri->GetDeviceDesc(*m_Device).resolve.attachment.depth;
   if (ops & nri::ResolveOpBits::SAMPLE_ZERO) {
      return DepthResolveOp::SampleZero;
   }
   if (ops & nri::ResolveOpBits::MAX) {
      return DepthResolveOp::Max;
   }
   return std::nullopt;
}

}
