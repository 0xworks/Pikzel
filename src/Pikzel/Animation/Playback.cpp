#include "Pikzel/Animation/Playback.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Pikzel {

PlaybackStep AdvancePlayback(float& normalizedTime, const float duration, const float deltaTime, const float speed, const bool isLooping) {
   // A NaN time (from a clip of zero length divided into, say) becomes the start.
   normalizedTime = normalizedTime > 0.0f ? std::min(normalizedTime, 1.0f) : 0.0f;
   const double step = static_cast<double>(deltaTime) * speed / duration;
   if (!(duration > 0.0f) || !std::isfinite(step) || step == 0.0) {
      return {};
   }

   // In double precision, so that a step of many loops still leaves an accurate fraction.
   const double time = normalizedTime + step;

   if (isLooping) {
      // floor counts the wraps either way: 2.3 has passed the end twice, and -0.25 the start
      // once, to land at 0.75.
      const double wraps = std::floor(time);
      const double wrapped = time - wraps;
      // Rounding to float can turn 0.99999999 into 1, which is the start of the next loop.
      normalizedTime = static_cast<float>(wrapped);
      if (normalizedTime >= 1.0f) {
         normalizedTime = 0.0f;
      }
      const double loopCount = std::min(std::abs(wraps), static_cast<double>(std::numeric_limits<uint32_t>::max()));
      return {.loopCount = static_cast<uint32_t>(loopCount)};
   }

   if (time >= 1.0) {
      const bool wasPlaying = normalizedTime < 1.0f;
      normalizedTime = 1.0f;
      return {.hasFinished = wasPlaying};
   }
   if (time <= 0.0) {
      const bool wasPlaying = normalizedTime > 0.0f;
      normalizedTime = 0.0f;
      return {.hasFinished = wasPlaying};
   }
   normalizedTime = static_cast<float>(time);
   return {};
}

}
