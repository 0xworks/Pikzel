#pragma once

// GPU profiling, for the Tracy profiler (see docs/Profiling.md).
//
// CPU zones (Core/Profiler.h) time code on the thread that runs it. GPU work cannot be timed
// that way: recording a command list only describes the work, and the GPU runs it later, a frame
// or two behind. So a GPU zone asks the GPU to write a timestamp where it starts and another
// where it ends, in the command list itself. The timestamps are timestamp queries: slots in a
// query pool that the GPU fills in as it reaches them. Once the frame has finished on the GPU,
// they are copied back to the CPU and given to Tracy, which lines them up with the CPU timeline.
//
// Tracy ships GPU integrations for Vulkan and D3D12 (TracyVulkan.hpp, TracyD3D12.hpp), but each
// needs the native API's objects and calls, which NRI keeps out of the engine. NRI's own timestamp
// queries work on both APIs, so the engine uses those, and feeds the results to Tracy through
// its C API's GPU functions, which is what Tracy's own integrations do underneath:
//
//  1. When the profiler is made, it asks NRI for a GPU timestamp and creates a Tracy GPU
//     context with it. Tracy takes the CPU time at that moment as the same instant, which is how
//     it maps GPU ticks onto its CPU timeline. Where the driver cannot provide one, as some for
//     integrated GPUs cannot, the GPU writes a timestamp in commands of its own instead, which the
//     CPU waits for: a little earlier than the CPU time it is matched with, so the GPU's zones
//     show slightly late, but their lengths are as accurate.
//  2. A zone writes a timestamp into the next free query, and tells Tracy a zone began, giving the
//     query's ID; at its end, the same with the next query. Tracy holds the zone open until it
//     hears what the timestamps were.
//  3. At the end of the frame, the frame's queries are copied into a buffer the CPU can read.
//  4. When the same frame-in-flight slot comes round again, the swap chain has waited for the GPU
//     to finish it, so the buffer holds the timestamps. Each is given to Tracy with its query ID.
//
// Each frame in flight has its own query pool and readback buffer, so the GPU can fill in one
// frame's while the CPU reads back an earlier one's, without waiting.
//
// The swap chain owns the profiler, and gives it to the command lists of its frames. Zones in
// other command lists (GraphicsDevice::RunCommands, used for uploads and one-off bakes) do
// nothing.
//
// Limitations: the GPU and CPU clocks are matched once, when the profiler is made, so over a
// long capture they can drift apart slightly (Tracy's own integrations recalibrate now and then).
// A frame has a fixed number of queries (MaxZonesPerFrame zones); zones beyond that are not
// recorded.

#if defined(PKZL_ENABLE_PROFILING)

   #include "Pikzel/Renderer/Buffer.h"

   #include <tracy/Tracy.hpp>

   #include <cstdint>
   #include <optional>
   #include <vector>

namespace nri {
struct CommandBuffer;
struct QueryPool;
}

namespace Pikzel {

class CommandList;
class GraphicsDevice;

class GpuProfiler {
public:
   static constexpr uint32_t MaxZonesPerFrame = 128;

   // Creates the Tracy GPU context for the device's graphics queue. If the device cannot provide
   // timestamps, logs a warning, and every zone does nothing.
   GpuProfiler(GraphicsDevice& device, uint32_t framesInFlight);
   ~GpuProfiler();

   GpuProfiler(const GpuProfiler&) = delete;
   GpuProfiler& operator=(const GpuProfiler&) = delete;
   GpuProfiler(GpuProfiler&&) = delete;
   GpuProfiler& operator=(GpuProfiler&&) = delete;

   // Called by the swap chain at the start of each frame, once the GPU has finished the frame
   // that last used inFlightIndex's queries: hands their timestamps to Tracy, and resets the
   // queries for this frame.
   void BeginFrame(nri::CommandBuffer& commandBuffer, uint32_t inFlightIndex);
   // Called by the swap chain before it ends the frame's command buffer: copies the frame's
   // timestamps into its readback buffer.
   void EndFrame(nri::CommandBuffer& commandBuffer);

   // Writes a zone's starting timestamp, and returns the zone's first query, or nothing if the
   // zone is not recorded (no profiler connected, no timestamps, or the frame's queries are used
   // up). location must be static: Tracy keeps its address.
   std::optional<uint32_t> BeginZone(nri::CommandBuffer& commandBuffer, const tracy::SourceLocationData& location);
   // Writes the ending timestamp of the zone that BeginZone returned query for.
   void EndZone(nri::CommandBuffer& commandBuffer, uint32_t query);

private:
   struct FrameQueries {
      nri::QueryPool* pool = nullptr;
      std::optional<Buffer> readback;
      uint32_t queryCount = 0;
   };

   // The GPU's clock now, for a device that cannot calibrate its timestamps: has the GPU write one,
   // and waits for it.
   uint64_t MeasureGpuTimestamp();
   // Copies the frame's first queryCount timestamps into its readback buffer.
   void CopyQueries(nri::CommandBuffer& commandBuffer, const FrameQueries& frame, uint32_t queryCount);
   uint16_t GetQueryId(uint32_t query) const;
   void Destroy();

   GraphicsDevice& m_Device;
   std::vector<FrameQueries> m_Frames;
   std::vector<uint64_t> m_Timestamps;
   uint32_t m_InFlightIndex = 0;
   uint8_t m_Context = 0;
   bool m_IsSupported = false;
   bool m_HasWarnedAboutZoneCount = false;
};

// A GPU zone over the commands recorded into a command list from here to the end of the scope.
// Use PKZL_PROFILE_GPU_SCOPE rather than making one directly.
class GpuZone {
public:
   GpuZone(CommandList& commandList, const tracy::SourceLocationData& location);
   ~GpuZone();

   GpuZone(const GpuZone&) = delete;
   GpuZone& operator=(const GpuZone&) = delete;
   GpuZone(GpuZone&&) = delete;
   GpuZone& operator=(GpuZone&&) = delete;

private:
   GpuProfiler* m_Profiler = nullptr;
   nri::CommandBuffer* m_CommandBuffer = nullptr;
   std::optional<uint32_t> m_Query;
};

}

   // A GPU zone, named by a string literal, over the commands recorded into commandList from here to
   // the end of the enclosing scope. Like the CPU zones, one per scope. The source location is a
   // static, as Tracy refers to it by address.
   #define PKZL_PROFILE_GPU_SCOPE(commandList, name)                                                                                        \
   static constexpr ::tracy::SourceLocationData TracyConcat(pkzlGpuZoneLocation, TracyLine) = {name, TracyFunction, TracyFile, static_cast<uint32_t>(TracyLine), 0}; \
   const ::Pikzel::GpuZone pkzlGpuZone(commandList, TracyConcat(pkzlGpuZoneLocation, TracyLine))

#else

   #define PKZL_PROFILE_GPU_SCOPE(commandList, name) static_cast<void>(0)

#endif
