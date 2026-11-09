#include "Pikzel/Animation/Playback.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Pikzel {

float ClampNormalizedTime(const float normalizedTime) {
   // A NaN time (from a clip of zero length divided into, say) becomes the start.
   return normalizedTime > 0.0f ? std::min(normalizedTime, 1.0f) : 0.0f;
}


PlaybackStep AdvancePlayback(float& normalizedTime, const float duration, const float deltaTime, const float speed, const bool isLooping) {
   normalizedTime = ClampNormalizedTime(normalizedTime);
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


void FindCrossedEvents(const Clip& clip, const PlaybackSpan& span, std::vector<uint32_t>& events) {
   const std::span<const ClipEvent> clipEvents = clip.GetEvents();
   const double duration = clip.GetDuration();
   if (clipEvents.empty() || !(duration > 0.0)) {
      return;
   }

   // Unwrap the span into a stretch of one continuous time line, on which loop n of the clip
   // covers [n, n + 1], and an event at normalized time e happens at e + n for every n. A step
   // forwards from 0.75, looping twice, to 0.25 covers (0.75, 2.25]. An event fires once for
   // each of its times in the stretch, which counts every loop, and an event at 0 or 1 once at
   // each wrap.
   const uint32_t loopCount = std::min(span.loopCount, MaxSpanLoops);
   const double start = ClampNormalizedTime(span.startTime);
   const double end = ClampNormalizedTime(span.endTime);
   if (!span.isBackwards) {
      const double last = end + loopCount;
      for (uint32_t loop = 0; loop <= loopCount; ++loop) {
         for (uint32_t i = 0; i < clipEvents.size(); ++i) {
            const double time = clipEvents[i].time / duration + loop;
            if (time > start && time <= last) {
               events.push_back(i);
            }
         }
      }
   } else {
      // The mirror image: the stretch runs down from start, through loop -n of the clip, to
      // end - loopCount, and events are passed latest first.
      const double last = end - loopCount;
      for (uint32_t loop = 0; loop <= loopCount; ++loop) {
         for (uint32_t i = static_cast<uint32_t>(clipEvents.size()); i-- > 0;) {
            const double time = clipEvents[i].time / duration - loop;
            if (time < start && time >= last) {
               events.push_back(i);
            }
         }
      }
   }
}

}
