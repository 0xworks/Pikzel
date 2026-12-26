#pragma once

#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/DescriptorSetRecycler.h"
#include "Pikzel/Renderer/Format.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace nri {
struct DescriptorPool;
struct DescriptorSet;
struct Device;
struct PipelineLayout;
struct Queue;
}

namespace Pikzel {

class CommandList;
class DescriptorPool;
struct NriInterface;

// The low-level graphics API the renderer runs on. Vulkan is always available. D3D12 is
// available on Windows when the engine is built with PKZL_ENABLE_D3D12.
enum class GraphicsApi : uint8_t {
   Vulkan,
   D3D12,
};

std::string_view ToString(GraphicsApi api);

// Whether support for the given API was compiled into the engine. This says nothing about
// whether the computer's GPU and driver support it; creating a device finds that out.
bool IsGraphicsApiAvailable(GraphicsApi api);

struct GraphicsDeviceSettings {
   GraphicsApi api = GraphicsApi::Vulkan;

   // Validation catches incorrect API usage at a significant CPU cost, so it is on by
   // default only in debug builds. NRI validation is built into NRI. API validation needs
   // extra components: for Vulkan the validation layers, which come with the Vulkan SDK;
   // for D3D12 the debug layer, which comes with the Windows "Graphics Tools" optional
   // feature. Without them the device is still created, just without API validation.
#ifdef NDEBUG
   bool isApiValidationEnabled = false;
   bool isNriValidationEnabled = false;
#else
   bool isApiValidationEnabled = true;
   bool isNriValidationEnabled = true;
#endif

   // Vulkan only, and only with API validation. Synchronisation validation tracks every
   // read and write of every resource across commands and submissions, and reports
   // hazards: a texture sampled while it may still be being written, written while an
   // earlier read may not have finished, used in the wrong layout, and so on. Missing or
   // wrong barriers often work by luck on one GPU and fail on another, so this is the only
   // reliable way to find them. It is slower than the rest of validation put together, so
   // it can be turned off for heavy scenes in debug builds.
   //
   // It includes accesses shaders make through descriptors (sampled and storage textures),
   // which the layer otherwise ignores. See RequestVulkanSyncValidation() in the .cpp.
   //
   // It can also be overridden from outside, without rebuilding: if the environment
   // variables VK_KHRONOS_VALIDATION_VALIDATE_SYNC or
   // VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC are already set, their values
   // are used.
   //
   // D3D12's debug layer has no equivalent at this level of detail. Its GPU-based
   // validation checks resource states, but is not enabled by the engine yet.
#ifdef NDEBUG
   bool isSyncValidationEnabled = false;
#else
   bool isSyncValidationEnabled = true;
#endif
};

// Thrown by any GPU operation that finds the device lost: the driver crashed or was updated, or
// the GPU was removed or reset. Nothing made from the device works again, so unlike other
// failures (one texture too many for memory, say), there is no carrying on without whatever was
// being done.
class DeviceLostError : public std::runtime_error {
public:
   using std::runtime_error::runtime_error;
};

// The GPU device: the root object from which all other GPU objects are created.
//
// GraphicsDevice owns the NRI device, the interface tables used to call into NRI, and the
// graphics queue that command buffers are submitted to. It does not need a window, so it
// can also be used for off-screen work; presenting to a window is the job of SwapChain.
//
// Every GPU object created from a device must be destroyed before the device itself.
// Engine classes that own GPU objects keep a reference to their GraphicsDevice, which
// makes that ordering the natural one in C++ (members and locals are destroyed in reverse
// order of construction).
//
// The graphics API is chosen when the device is created and is fixed for its lifetime.
// Almost nothing above the renderer needs to know which one is in use; the exception is
// loading compiled shaders, which differ per API (see Shader).
//
// The device also owns the descriptor pool that every DescriptorSet is allocated from.
// There is a single pool because D3D12 can only have one shader-visible descriptor heap
// of each kind bound at a time, and NRI backs a pool with such heaps: descriptor sets used
// together in one command buffer must come from the same pool. Sets cannot be returned to
// the pool one at a time, so the device also keeps those of destroyed DescriptorSets for reuse
// (see DescriptorSetRecycler).
class GraphicsDevice {
public:
   // Throws std::runtime_error if the requested API was not compiled in, or if no GPU
   // supports it.
   explicit GraphicsDevice(const GraphicsDeviceSettings& settings = {});
   ~GraphicsDevice();

   GraphicsDevice(const GraphicsDevice&) = delete;
   GraphicsDevice& operator=(const GraphicsDevice&) = delete;
   GraphicsDevice(GraphicsDevice&&) = delete;
   GraphicsDevice& operator=(GraphicsDevice&&) = delete;

   // Blocks until the GPU has finished all submitted work. Needed before destroying or
   // recreating objects the GPU may still be using; too slow to call every frame.
   void WaitIdle() const;

   // Records commands with record, submits them to the graphics queue and waits for the
   // GPU to finish them. For one-off work outside the frame loop, such as precomputing
   // textures with compute shaders at load time. It waits for the GPU and creates and
   // destroys its own command buffer each time, so it is too slow to use every frame.
   //
   // The commands bind descriptor sets from descriptorPool if one is given (see
   // DescriptorPool), or else from the device's pool.
   void RunCommands(const std::function<void(CommandList&)>& record, const DescriptorPool* descriptorPool = nullptr);

   GraphicsApi GetApi() const;

   // Whether the GPU is part of the CPU's chip, sharing its memory and power, rather than a
   // graphics card.
   bool IsIntegrated() const;

   // The alignment, in bytes, of each row of texels in a buffer that a texture is copied to
   // (see CommandList::CopyTextureToBuffer). 256 on D3D12; usually smaller on Vulkan.
   uint32_t GetTextureCopyRowAlignment() const;

   // Whether textures of format can have sampleCount samples (see "Multisampling" in
   // Texture.h). Every format supports 1. A colour format that can be rendered into can also
   // be resolved, unless it is an integer one; for depth, see GetDepthResolveOp.
   bool IsSampleCountSupported(Format format, uint32_t sampleCount) const;

   // How a multisampled depth target can be resolved at the end of a pass (see
   // RenderPassSettings): SampleZero where supported, as on Vulkan, else Max, the nearest
   // sample under reversed-Z, as on D3D12. Nothing if the device cannot resolve depth there.
   std::optional<DepthResolveOp> GetDepthResolveOp() const;

   // Renderer internal: used by the other renderer classes to call into NRI.
   const NriInterface& GetNri() const;
   nri::Device& GetDevice() const;
   nri::Queue& GetGraphicsQueue() const;
   nri::DescriptorPool& GetDescriptorPool() const;
   // Allocates set number setIndex of a pipeline layout from the device's pool. Throws if the pool
   // is full.
   nri::DescriptorSet& AllocateDescriptorSet(const nri::PipelineLayout& pipelineLayout, uint32_t setIndex);
   DescriptorSetRecycler& GetDescriptorSetRecycler();

private:
   // Held by pointer so that this header does not need NRI's definitions.
   std::unique_ptr<NriInterface> m_Nri;
   nri::Device* m_Device = nullptr;
   nri::Queue* m_GraphicsQueue = nullptr;
   nri::DescriptorPool* m_DescriptorPool = nullptr;
   // How many sets have been allocated from the pool. It only grows, as sets are recycled rather
   // than freed.
   std::atomic<uint32_t> m_DescriptorSetCount = 0;
   DescriptorSetRecycler m_DescriptorSetRecycler;
   GraphicsApi m_Api = GraphicsApi::Vulkan;
};

}
