#include "Pikzel/Renderer/AutoExposure.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/GraphicsDevice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace Pikzel {

namespace {

constexpr float s_BinWidthLog2 = (ExposureHistogramMaxLog2 - ExposureHistogramMinLog2) / static_cast<float>(ExposureHistogramBinCount);

// A long hitch (a breakpoint, a scene load) should not count as seconds of adaptation, which
// would snap the exposure to the target in one frame.
constexpr float s_MaxDeltaTime = 0.25f;

}


uint32_t
GetExposureHistogramBin(const float exposedLuminance) {
   // Written so that NaN, which fails every comparison, lands in bin 0 too.
   if (!(exposedLuminance > 0.0f)) {
      return 0;
   }
   const float position = (std::log2(exposedLuminance) - ExposureHistogramMinLog2) / s_BinWidthLog2;
   return static_cast<uint32_t>(std::clamp(position, 0.0f, static_cast<float>(ExposureHistogramBinCount - 1)));
}


float
GetExposureHistogramBinLog2(const uint32_t bin) {
   return ExposureHistogramMinLog2 + (static_cast<float>(bin) + 0.5f) * s_BinWidthLog2;
}


// The pixels, sorted from darkest to brightest, make a line of total length N; bin i covers the
// stretch from the count of the bins before it to that plus its own. Only the stretch from
// lowPercentile * N to highPercentile * N is averaged, so each bin counts by how much of it lies
// inside that window.
std::optional<float>
ComputeHistogramMeanLog2(const std::span<const uint32_t> histogram, const float lowPercentile, const float highPercentile) {
   double total = 0.0;
   for (const uint32_t count : histogram) {
      total += count;
   }
   if (total == 0.0) {
      return std::nullopt;
   }

   const double low = std::clamp(static_cast<double>(lowPercentile), 0.0, 1.0) * total;
   // An empty window (equal or crossed percentiles) is widened to a single pixel at the low
   // end, so the result is still the luminance there.
   const double high = std::max(std::clamp(static_cast<double>(highPercentile), 0.0, 1.0) * total, std::min(low + 1.0, total));

   double weightedSum = 0.0;
   double weight = 0.0;
   double start = 0.0;
   for (std::size_t bin = 0; bin < histogram.size(); ++bin) {
      const double end = start + histogram[bin];
      const double inside = std::min(end, high) - std::max(start, low);
      if (inside > 0.0) {
         weightedSum += inside * GetExposureHistogramBinLog2(static_cast<uint32_t>(bin));
         weight += inside;
      }
      start = end;
   }
   return static_cast<float>(weightedSum / weight);
}


float
ComputeAverageLuminanceEv100(const float averageLuminance) {
   constexpr float meterCalibration = 12.5f;
   return std::log2(averageLuminance * 100.0f / meterCalibration);
}


float
AdaptEv100(const float current, const float target, const float deltaTime, const AutoExposureSettings& settings) {
   const float speed = target > current ? settings.brighteningSpeed : settings.darkeningSpeed;
   const float remaining = std::exp(-std::max(speed, 0.0f) * std::max(deltaTime, 0.0f));
   return target + (current - target) * remaining;
}


AutoExposure::AutoExposure(GraphicsDevice& device, const uint32_t framesInFlight) {
   // One row of 4-byte counts, padded to the alignment texture copies need.
   const uint32_t alignment = device.GetTextureCopyRowAlignment();
   const uint32_t rowSize = ExposureHistogramBinCount * static_cast<uint32_t>(sizeof(uint32_t));
   m_RowPitch = (rowSize + alignment - 1) / alignment * alignment;
   for (uint32_t i = 0; i < framesInFlight; ++i) {
      m_Slots.push_back({.histogram = Buffer(device, BufferSettings{.size = m_RowPitch, .isHostReadable = true})});
   }
}


std::optional<float>
AutoExposure::GetEv100() const {
   return m_Ev100;
}


void
AutoExposure::Reset() {
   m_Ev100.reset();
   m_TargetEv100.reset();
   for (Slot& slot : m_Slots) {
      slot.isPending = false;
   }
}


float
AutoExposure::BeginView(const uint32_t inFlightIndex, const AutoExposureSettings& settings, const float initialEv100) {
   PKZL_CORE_ASSERT(inFlightIndex < m_Slots.size(), "inFlightIndex is beyond the frames in flight the AutoExposure was made for");
   const auto now = std::chrono::steady_clock::now();
   const float deltaTime = m_LastViewTime ? std::min(std::chrono::duration<float>(now - *m_LastViewTime).count(), s_MaxDeltaTime) : 0.0f;
   m_LastViewTime = now;

   // The minimum wins if the limits are crossed.
   const auto limit = [&](const float ev100) {
      return std::max(std::min(ev100, settings.maxEv100), settings.minEv100);
   };

   Slot& slot = m_Slots[inFlightIndex];
   if (slot.isPending) {
      slot.isPending = false;
      std::array<uint32_t, ExposureHistogramBinCount> histogram = {};
      slot.histogram.Read(std::as_writable_bytes(std::span(histogram)));
      if (const std::optional<float> meanLog2 = ComputeHistogramMeanLog2(histogram, settings.lowPercentile, settings.highPercentile)) {
         // Exposed luminance is scene luminance times the exposure, so in logarithms the
         // exposure's log is subtracted to get the scene's back.
         const float sceneLog2 = *meanLog2 - std::log2(ComputeExposure(slot.ev100));
         const float target = limit(ComputeAverageLuminanceEv100(std::exp2(sceneLog2)) - settings.compensation);
         // The first measurement since a reset is taken as it is: adapting from the manual
         // exposure would fade every scene in from it.
         if (!m_TargetEv100) {
            m_Ev100 = target;
         }
         m_TargetEv100 = target;
      }
   }

   if (!m_Ev100) {
      m_Ev100 = initialEv100;
   }
   if (m_TargetEv100) {
      m_Ev100 = limit(AdaptEv100(*m_Ev100, *m_TargetEv100, deltaTime, settings));
   }

   slot.ev100 = *m_Ev100;
   slot.isPending = true;
   return *m_Ev100;
}


const Buffer&
AutoExposure::GetHistogramBuffer(const uint32_t inFlightIndex) const {
   return m_Slots[inFlightIndex].histogram;
}


uint32_t
AutoExposure::GetHistogramRowPitch() const {
   return m_RowPitch;
}

}
