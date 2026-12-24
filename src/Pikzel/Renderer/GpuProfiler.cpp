#include "Pikzel/Renderer/GpuProfiler.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/Nri.h"

#include <tracy/TracyC.h>

#include <atomic>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>

namespace Pikzel {

namespace {

// A zone uses two queries: one for its start and one for its end.
constexpr uint32_t s_QueriesPerFrame = GpuProfiler::MaxZonesPerFrame * 2;

// Tracy GPU context IDs are process-wide, so the next one is too. Tracy has room for 255.
std::atomic<uint32_t> s_NextContext = 0;

// The values of Tracy's GpuContextType for the two APIs (TracyQueue.hpp). Tracy uses the type
// only to label the context.
constexpr uint8_t s_TracyContextTypeVulkan = 2;
constexpr uint8_t s_TracyContextTypeDirect3D12 = 4;

}


GpuProfiler::GpuProfiler(GraphicsDevice& device, const uint32_t framesInFlight)
: m_Device(device) {
   // Tracy identifies a query by a 16-bit ID, which must be unique across the frames in flight.
   PKZL_CORE_ASSERT(static_cast<uint64_t>(framesInFlight) * s_QueriesPerFrame <= std::numeric_limits<uint16_t>::max() + 1ull);

   const auto& nri = device.GetNri();
   const nri::DeviceDesc& deviceDesc = nri.GetDeviceDesc(device.GetDevice());
   if (!deviceDesc.features.timestamp || deviceDesc.other.timestampFrequencyHz == 0) {
      PKZL_CORE_LOG_WARN("The graphics device has no timestamp queries, so the profiler will show no GPU zones");
      return;
   }

   const uint32_t context = s_NextContext++;
   if (context > std::numeric_limits<uint8_t>::max() - 1u) {
      PKZL_CORE_LOG_WARN("Too many GPU profiling contexts: this swap chain's GPU zones will not be shown");
      return;
   }
   m_Context = static_cast<uint8_t>(context);

   uint64_t gpuTimestamp = 0;
   try {
      m_Frames.resize(framesInFlight);
      for (FrameQueries& frame : m_Frames) {
         CheckNri(nri.CreateQueryPool(device.GetDevice(), {.queryType = nri::QueryType::TIMESTAMP, .capacity = s_QueriesPerFrame}, frame.pool), "CreateQueryPool");
         frame.readback.emplace(device, BufferSettings{.size = s_QueriesPerFrame * sizeof(uint64_t), .isHostReadable = true});
      }

      // Matches the GPU clock to the CPU's (see step 1 in GpuProfiler.h). Tracy reads its own CPU
      // clock when it is given the context, right after, so NRI's CPU timestamp is not needed.
      uint64_t cpuTimestamp = 0;
      nri.GetCalibratedTimestamps(device.GetGraphicsQueue(), gpuTimestamp, cpuTimestamp);
      if (gpuTimestamp == 0) {
         gpuTimestamp = MeasureGpuTimestamp();
         PKZL_CORE_LOG_INFO("The graphics device cannot calibrate its timestamps: the profiler's GPU zones may be slightly out of step with its CPU zones");
      }
   } catch (...) {
      Destroy();
      throw;
   }
   m_Timestamps.resize(s_QueriesPerFrame);

   const bool isD3D12 = device.GetApi() == GraphicsApi::D3D12;
   ___tracy_emit_gpu_new_context({
      .gpuTime = static_cast<int64_t>(gpuTimestamp),
      .period = 1e9f / static_cast<float>(deviceDesc.other.timestampFrequencyHz), // nanoseconds per tick
      .context = m_Context,
      .flags = 0,
      .type = isD3D12 ? s_TracyContextTypeDirect3D12 : s_TracyContextTypeVulkan,
   });
   const std::string_view name = isD3D12 ? "Graphics queue (D3D12)" : "Graphics queue (Vulkan)";
   ___tracy_emit_gpu_context_name({.context = m_Context, .name = name.data(), .len = static_cast<uint16_t>(name.size())});

   m_IsSupported = true;
}


GpuProfiler::~GpuProfiler() {
   Destroy();
}


void
GpuProfiler::Destroy() {
   const auto& nri = m_Device.GetNri();
   for (FrameQueries& frame : m_Frames) {
      nri.DestroyQueryPool(frame.pool);
      frame.pool = nullptr;
   }
   m_Frames.clear();
}


uint64_t
GpuProfiler::MeasureGpuTimestamp() {
   // The first frame's queries are free: nothing has been recorded yet.
   FrameQueries& frame = m_Frames.front();
   m_Device.RunCommands([&](CommandList& commandList) {
      const auto& nri = m_Device.GetNri();
      nri::CommandBuffer& commandBuffer = commandList.GetNriCommandBuffer();
      nri.CmdResetQueries(commandBuffer, *frame.pool, 0, s_QueriesPerFrame);
      nri.CmdEndQuery(commandBuffer, *frame.pool, 0);
      CopyQueries(commandBuffer, frame, 1);
   });
   uint64_t timestamp = 0;
   frame.readback->Read(std::as_writable_bytes(std::span(&timestamp, 1)));
   return timestamp;
}


void
GpuProfiler::BeginFrame(nri::CommandBuffer& commandBuffer, const uint32_t inFlightIndex) {
   if (!m_IsSupported) {
      return;
   }
   PKZL_CORE_ASSERT(inFlightIndex < m_Frames.size());
   m_InFlightIndex = inFlightIndex;
   FrameQueries& frame = m_Frames[inFlightIndex];

   // Step 4 in GpuProfiler.h. Only queries that zones wrote are read: a zone only takes queries
   // while a profiler is connected, so these all belong to zones Tracy was told about.
   if (frame.queryCount > 0) {
      const std::span<uint64_t> timestamps(m_Timestamps.data(), frame.queryCount);
      frame.readback->Read(std::as_writable_bytes(timestamps));
      for (uint32_t query = 0; query < frame.queryCount; ++query) {
         ___tracy_emit_gpu_time_serial({.gpuTime = static_cast<int64_t>(timestamps[query]), .queryId = GetQueryId(query), .context = m_Context});
      }
   }
   frame.queryCount = 0;

   // Vulkan requires queries to be reset before they are written again. Outside rendering, as
   // NRI requires, so here at the start of the command buffer.
   m_Device.GetNri().CmdResetQueries(commandBuffer, *frame.pool, 0, s_QueriesPerFrame);
}


void
GpuProfiler::EndFrame(nri::CommandBuffer& commandBuffer) {
   if (!m_IsSupported) {
      return;
   }
   const FrameQueries& frame = m_Frames[m_InFlightIndex];
   if (frame.queryCount == 0) {
      return;
   }

   // Step 3 in GpuProfiler.h.
   CopyQueries(commandBuffer, frame, frame.queryCount);
}


void
GpuProfiler::CopyQueries(nri::CommandBuffer& commandBuffer, const FrameQueries& frame, const uint32_t queryCount) {
   const auto& nri = m_Device.GetNri();
   nri.CmdCopyQueries(commandBuffer, *frame.pool, 0, queryCount, frame.readback->GetNriBuffer(), 0);

   // As in CommandList::CopyTextureToBuffer: on Vulkan, the copy is not visible to the CPU until
   // a barrier makes it available to the host; waiting for the frame's fence then does the rest.
   nri::GlobalBarrierDesc barrier = {};
   barrier.before = {nri::AccessBits::COPY_DESTINATION, nri::StageBits::COPY};
   barrier.after = {nri::AccessBits::HOST_READ, nri::StageBits::HOST};
   nri::BarrierDesc desc = {};
   desc.globals = &barrier;
   desc.globalNum = 1;
   nri.CmdBarrier(commandBuffer, desc);
}


std::optional<uint32_t>
GpuProfiler::BeginZone(nri::CommandBuffer& commandBuffer, const tracy::SourceLocationData& location) {
   // With TRACY_ON_DEMAND, Tracy ignores zones while no profiler is connected, so the
   // timestamps would be wasted.
   if (!m_IsSupported || !___tracy_connected()) {
      return std::nullopt;
   }
   FrameQueries& frame = m_Frames[m_InFlightIndex];
   if (frame.queryCount + 2 > s_QueriesPerFrame) {
      if (!m_HasWarnedAboutZoneCount) {
         PKZL_CORE_LOG_WARN("A frame has more than {} GPU zones. The rest are not recorded.", MaxZonesPerFrame);
         m_HasWarnedAboutZoneCount = true;
      }
      return std::nullopt;
   }
   // Both queries are taken now, so that the end always has one.
   const uint32_t query = frame.queryCount;
   frame.queryCount += 2;

   // On a timestamp query pool, NRI's CmdEndQuery writes a timestamp.
   m_Device.GetNri().CmdEndQuery(commandBuffer, *frame.pool, query);
   ___tracy_emit_gpu_zone_begin_serial({.srcloc = reinterpret_cast<uint64_t>(&location), .queryId = GetQueryId(query), .context = m_Context});
   return query;
}


void
GpuProfiler::EndZone(nri::CommandBuffer& commandBuffer, const uint32_t query) {
   m_Device.GetNri().CmdEndQuery(commandBuffer, *m_Frames[m_InFlightIndex].pool, query + 1);
   ___tracy_emit_gpu_zone_end_serial({.queryId = GetQueryId(query + 1), .context = m_Context});
}


uint16_t
GpuProfiler::GetQueryId(const uint32_t query) const {
   return static_cast<uint16_t>(m_InFlightIndex * s_QueriesPerFrame + query);
}


GpuZone::GpuZone(CommandList& commandList, const tracy::SourceLocationData& location)
: m_Profiler(commandList.GetGpuProfiler())
, m_CommandBuffer(&commandList.GetNriCommandBuffer()) {
   if (m_Profiler) {
      m_Query = m_Profiler->BeginZone(*m_CommandBuffer, location);
   }
}


GpuZone::~GpuZone() {
   if (m_Query) {
      m_Profiler->EndZone(*m_CommandBuffer, *m_Query);
   }
}

}
