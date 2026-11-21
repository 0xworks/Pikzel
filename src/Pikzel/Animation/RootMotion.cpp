#include "Pikzel/Animation/RootMotion.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

namespace Pikzel {

namespace {

// The twist of a rotation about +y: the part of it that turns about the up axis.
//
// A quaternion (x, y, z, w) rotates by angle a about axis n with (x, y, z) = n sin(a/2) and
// w = cos(a/2). Keeping only the component along the twist axis, (0, y, 0, w), and
// renormalizing, gives the rotation about that axis that the original is closest to, with the
// remainder (the swing) a rotation about a horizontal axis. Whether the swing comes before or
// after the twist makes no difference to the twist.
rtm::quatf
ExtractYaw(const rtm::quatf rotation) {
   const float y = rtm::quat_get_y(rotation);
   const float w = rtm::quat_get_w(rotation);
   const float length = std::sqrt(y * y + w * w);
   if (length < 1e-6f) {
      // A half turn about a horizontal axis, upside down: no way of telling which way it faces.
      return rtm::quat_identity();
   }
   return rtm::quat_set(0.0f, y / length, 0.0f, w / length);
}


// The part of a model space transform that the mask says is root motion.
rtm::vqvf
ApplyMask(const rtm::vqvf& model, const RootMotionMask& mask) {
   rtm::quatf rotation = rtm::quat_identity();
   switch (mask.rotation) {
      case RootMotionRotation::None:
         break;
      case RootMotionRotation::Yaw:
         rotation = ExtractYaw(model.rotation);
         break;
      case RootMotionRotation::Full:
         rotation = rtm::quat_normalize(model.rotation);
         break;
   }
   const auto& axes = mask.translationAxes;
   const rtm::vector4f translation = rtm::vector_set(
      axes[0] ? rtm::vector_get_x(model.translation) : 0.0f,
      axes[1] ? rtm::vector_get_y(model.translation) : 0.0f,
      axes[2] ? rtm::vector_get_z(model.translation) : 0.0f,
      0.0f
   );
   return rtm::vqv_set(rotation, translation, rtm::vector_set(1.0f));
}


// How far the root track moves from one normalized time to another: R[to] then inverse(R[from]).
rtm::vqvf
GetMotionBetween(const Clip& clip, const float from, const float to) {
   const float duration = clip.GetDuration();
   return rtm::vqv_mul(SampleRootMotion(clip, to * duration), rtm::vqv_inverse(SampleRootMotion(clip, from * duration)));
}

}


std::vector<rtm::vqvf>
ExtractRootMotion(const std::span<rtm::vqvf> jointFrames, const std::span<const rtm::vqvf> parentFrames, const RootMotionMask& mask) {
   if (jointFrames.size() != parentFrames.size()) {
      throw std::invalid_argument(std::format("Extracting root motion from {} frames of a joint with {} of its parent; they must be the same", jointFrames.size(), parentFrames.size()));
   }
   std::vector<rtm::vqvf> track;
   if (jointFrames.empty()) {
      return track;
   }
   track.reserve(jointFrames.size());

   const rtm::vqvf inverseStart = rtm::vqv_inverse(ApplyMask(rtm::vqv_mul(jointFrames[0], parentFrames[0]), mask));
   for (std::size_t frame = 0; frame < jointFrames.size(); ++frame) {
      const rtm::vqvf model = rtm::vqv_mul(jointFrames[frame], parentFrames[frame]);
      const rtm::vqvf root = rtm::vqv_normalize(rtm::vqv_mul(inverseStart, ApplyMask(model, mask)));
      const rtm::vqvf inPlace = rtm::vqv_mul(model, rtm::vqv_inverse(root));
      jointFrames[frame] = rtm::vqv_normalize(rtm::vqv_mul(inPlace, rtm::vqv_inverse(parentFrames[frame])));
      track.push_back(root);
   }
   return track;
}


rtm::vqvf
GetRootMotion(const Clip& clip, const PlaybackSpan& span) {
   if (!clip.HasRootMotion()) {
      return rtm::vqv_identity();
   }
   const float start = ClampNormalizedTime(span.startTime);
   const float end = ClampNormalizedTime(span.endTime);
   const uint32_t loopCount = std::min(span.loopCount, MaxSpanLoops);
   if (loopCount == 0) {
      // A span of no length (paused, or just scrubbed) is exactly no movement, rather than a
      // transform and its inverse multiplied together, which would only be close to it.
      if (start == end) {
         return rtm::vqv_identity();
      }
      return rtm::vqv_normalize(GetMotionBetween(clip, start, end));
   }

   // Where playback leaves the clip when it wraps, and where it comes back in.
   const float exit = span.isBackwards ? 0.0f : 1.0f;
   const float entry = 1.0f - exit;

   // Each piece is relative to where the character was when it began, so each later piece is
   // applied before (on the left of) everything so far.
   rtm::vqvf motion = GetMotionBetween(clip, start, exit);
   const rtm::vqvf wholeClip = GetMotionBetween(clip, entry, exit);
   for (uint32_t loop = 1; loop < loopCount; ++loop) {
      motion = rtm::vqv_mul(wholeClip, motion);
   }
   motion = rtm::vqv_mul(GetMotionBetween(clip, entry, end), motion);
   return rtm::vqv_normalize(motion);
}


rtm::vector4f
GetRootMotionVelocity(const Clip& clip) {
   const float duration = clip.GetDuration();
   if (!clip.HasRootMotion() || duration <= 0.0f) {
      return rtm::vector_zero();
   }
   // The root track starts at identity, so where it is at the end is how far it has gone.
   return rtm::vector_mul(SampleRootMotion(clip, duration).translation, 1.0f / duration);
}

}
