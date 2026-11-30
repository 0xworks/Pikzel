#pragma once

#include "Pikzel/Renderer/Buffer.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Automatic exposure: the camera measures the image it has just rendered and chooses its
// exposure from it, as a real camera's metering does, and as the eye adapts to light and dark.
//
// How it works
// ------------
// The scene renderer draws each view in exposed values: radiance already multiplied by the
// exposure (see Exposure.h, and "HDR target" in SceneRenderer.h). That pre-exposure keeps the
// image inside half precision's range, but it means the exposure must be known before the
// frame is drawn. So the exposure is chosen from frames already rendered, not the current one:
//
//  1. After the view's surfaces are drawn, a compute pass (ExposureHistogram.slang) sorts every
//     pixel of the HDR image into a histogram of log2 luminance: 256 bins, each a fraction of a
//     stop wide, spanning the whole range half floats can hold.
//  2. The histogram, 1 KB, is copied into a buffer the CPU can read, one per frame in flight.
//  3. When the same frame-in-flight slot comes round again, the GPU has finished with it (the
//     swap chain waited for that), so the CPU reads the histogram without stalling. It is a
//     few frames old, which nobody can see: adaptation takes seconds.
//  4. ComputeHistogramMeanLog2 averages the log luminance of the pixels between two
//     percentiles, ignoring the darkest (deep shadow, black backgrounds) and the brightest (the
//     sun, specular highlights, lamps), which would otherwise drag the exposure about.
//     Averaging logarithms gives the geometric mean, which is what the eye and light meters
//     respond to: one pixel 1,000 times brighter does not outweigh 999 normal ones.
//  5. Dividing out the exposure that frame was rendered with gives the scene's average
//     luminance, and ComputeAverageLuminanceEv100 the EV100 a reflected-light meter would
//     choose for it. The settings' compensation and limits are applied.
//  6. AdaptEv100 moves the exposure towards that target over time, faster towards brighter
//     light than towards darkness, as the eye does.
//
// Why read the histogram back
// ---------------------------
// Steps 4 to 6 could run on the GPU instead, writing the exposure into a buffer the surface
// shaders read, with no readback at all. That is what most engines do. Doing them on the CPU
// keeps the exposure an ordinary float: it stays in the frame constants, where every shader
// already reads it, editors and scripts can show it, and the algorithm is plain C++ that the
// unit tests exercise directly. The cost is a 1 KB copy per view per frame, and a measurement a
// few frames old.
//
// The histogram is used rather than a mipmapped average of the image because it is what makes
// the percentiles possible: a plain average cannot leave out the sun.
namespace Pikzel {

class GraphicsDevice;

// The histogram's layout, which ExposureHistogram.slang is given through its push constants.
// The bins cover log2 of exposed luminance from s_MinLog2 to s_MaxLog2: from about the smallest
// value half floats hold (2^-24) to above the largest (65504, just under 2^16). Every value the
// HDR image can hold therefore lands in a bin of its own, however far the exposure is from
// right, and the first measurement can be trusted at once. 256 bins over 40 stops are about a
// sixth of a stop each: the target moves in steps that size, which adaptation smooths away.
constexpr uint32_t ExposureHistogramBinCount = 256;
constexpr float ExposureHistogramMinLog2 = -24.0f;
constexpr float ExposureHistogramMaxLog2 = 16.0f;

struct AutoExposureSettings {
   // Stops added to the measured exposure: positive brightens the image, negative darkens it.
   // The meter aims to show the scene's average at about 0.1 (see
   // ComputeAverageLuminanceEv100), which suits most scenes; a snowfield or a dark cave may want
   // a correction, as photographers make.
   float compensation = 0.0f;
   // The range the exposure stays within, in EV100. Without limits, a night scene would be
   // brightened until it looked like day, and a white wall darkened to grey. About -2 is
   // moonlight, 7 a lit room, 15 sunshine, and 17 sunlit snow.
   float minEv100 = -2.0f;
   float maxEv100 = 18.0f;
   // How quickly the exposure follows the scene, as rates per second: after 1 / speed seconds it
   // has moved about two thirds of the way (see AdaptEv100). The eye adapts to brighter light
   // in a second or so, and to darkness more slowly.
   float brighteningSpeed = 3.0f;
   float darkeningSpeed = 1.0f;
   // The fraction of pixels, darkest first, left out of the average below lowPercentile and
   // above highPercentile (see ComputeHistogramMeanLog2).
   float lowPercentile = 0.1f;
   float highPercentile = 0.9f;
};

// The bin a luminance (exposed, so as stored in the HDR image) falls into. Matches BinOf in
// ExposureHistogram.slang. Zero, negative and NaN luminance fall into bin 0.
uint32_t GetExposureHistogramBin(float exposedLuminance);

// The log2 luminance at the centre of a bin.
float GetExposureHistogramBinLog2(uint32_t bin);

// The mean of the log2 luminance of the pixels the histogram counts, leaving out the darkest
// lowPercentile of them and the brightest 1 - highPercentile. Each pixel counts as its bin's
// centre. A bin that straddles a percentile counts in part. Nothing for an empty histogram.
std::optional<float> ComputeHistogramMeanLog2(std::span<const uint32_t> histogram, float lowPercentile, float highPercentile);

// The EV100 a reflected-light meter chooses for a scene of average luminance (cd/m^2):
// log2(L * 100 / K), with the ISO standard's calibration constant K = 12.5 (Lagarde and de
// Rousiers 2014). The average then shows at L * exposure = 12.5 / (100 * 1.2), about 0.1 before
// tone mapping. A sunlit landscape, averaging about 4,000 cd/m^2, gets EV100 15, the sunny day
// the engine's manual exposure defaults to.
float ComputeAverageLuminanceEv100(float averageLuminance);

// The exposure deltaTime seconds on from current, moving towards target. Exponential, so it
// slows as it approaches: each second leaves a fraction exp(-speed) of the remaining gap, with
// the settings' brightening speed when the target is higher (the scene grew brighter) and the
// darkening speed when it is lower. The result does not depend on how the time is divided into
// frames.
float AdaptEv100(float current, float target, float deltaTime, const AutoExposureSettings& settings);

// What one view's automatic exposure remembers from frame to frame: the exposure it has adapted
// to, and, per frame in flight, the buffer its histogram is read back through and the exposure
// that frame was rendered with.
//
// The renderer itself remembers nothing between frames about a view (views are whatever the
// caller asks for, each frame), so this state belongs to the caller, one per camera that
// adapts: an editor's viewport, a game's view. Give it to the view (SceneView::autoExposure)
// every frame. It must be used for at most one view per frame, and outlive the frames in
// flight that use it.
class AutoExposure {
public:
   // framesInFlight is the swap chain's (SwapChain::GetFramesInFlight).
   AutoExposure(GraphicsDevice& device, uint32_t framesInFlight);

   AutoExposure(const AutoExposure&) = delete;
   AutoExposure& operator=(const AutoExposure&) = delete;
   AutoExposure(AutoExposure&&) noexcept = default;
   AutoExposure& operator=(AutoExposure&&) noexcept = default;

   // The EV100 the view was last rendered with, or nothing before its first frame.
   std::optional<float> GetEv100() const;

   // Forgets what has been measured, so that the exposure jumps to the next measurement rather
   // than adapting to it: for a cut to another camera, or another scene. Until then, the view is
   // rendered with its manual exposure.
   void Reset();

   // Renderer internal. Reads the histogram the GPU finished for this frame-in-flight slot,
   // if any, adapts the exposure, and returns the EV100 to render the view with. initialEv100
   // is the view's manual exposure, used until there is a measurement. Time is measured between
   // calls, in real time, so the camera adapts at the same pace whatever the frame rate, and
   // even while a game is paused.
   float BeginView(uint32_t inFlightIndex, const AutoExposureSettings& settings, float initialEv100);
   // The buffer this slot's histogram is copied into, and the bytes between its rows.
   const Buffer& GetHistogramBuffer(uint32_t inFlightIndex) const;
   uint32_t GetHistogramRowPitch() const;

private:
   struct Slot {
      Buffer histogram;
      // The EV100 the frame that wrote the histogram was rendered with, needed to turn its
      // exposed luminance back into the scene's.
      float ev100 = 0.0f;
      // Whether a histogram was copied into the buffer and has not been read yet.
      bool isPending = false;
   };

   std::vector<Slot> m_Slots;
   uint32_t m_RowPitch = 0;
   std::optional<float> m_Ev100;
   // The exposure the latest measurement asks for, once there is one.
   std::optional<float> m_TargetEv100;
   std::optional<std::chrono::steady_clock::time_point> m_LastViewTime;
};

}
