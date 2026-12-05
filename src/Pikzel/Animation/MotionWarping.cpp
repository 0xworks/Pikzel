#include "Pikzel/Animation/MotionWarping.h"
#include "Pikzel/Animation/Mirror.h"

#include <rtm/packing/quatf.h>
#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <stdexcept>
#include <vector>

namespace Pikzel {

namespace {

// How far the root track travels over a stretch of a clip: the distance along each axis
// (each axis's movement added up regardless of direction, so a step up and back down counts
// twice), and the angle turned through, in radians.
struct RootPath {
   std::array<float, 3> distance = {};
   float angle = 0.0f;
};


// The angle between two rotations, in radians, from 0 to pi.
float
AngleBetween(const rtm::quatf a, const rtm::quatf b) {
   const float dot = std::min(std::abs(rtm::vector_dot(rtm::quat_to_vector(a), rtm::quat_to_vector(b))), 1.0f);
   return 2.0f * std::acos(dot);
}


// The root track's path from one time to another (seconds, from <= to), measured in the space
// given by inverseStart (the inverse of the root track at the start of the update), so that
// its axes are the character's as it stood then. The track is followed frame by frame, as
// that is the detail it holds: sampling only the two ends would miss movement that comes back
// on itself.
RootPath
MeasureRootPath(const Clip& clip, const rtm::vqvf& inverseStart, const float from, const float to) {
   RootPath path;
   const float frameTime = clip.GetDuration() / static_cast<float>(clip.GetFrameCount() - 1);
   rtm::vqvf previous = rtm::vqv_mul(SampleRootMotion(clip, from), inverseStart);
   for (auto frame = static_cast<uint32_t>(std::floor(from / frameTime)) + 1;; ++frame) {
      const float time = std::min(static_cast<float>(frame) * frameTime, to);
      const rtm::vqvf next = rtm::vqv_mul(SampleRootMotion(clip, time), inverseStart);
      const rtm::vector4f step = rtm::vector_abs(rtm::vector_sub(next.translation, previous.translation));
      path.distance[0] += rtm::vector_get_x(step);
      path.distance[1] += rtm::vector_get_y(step);
      path.distance[2] += rtm::vector_get_z(step);
      path.angle += AngleBetween(previous.rotation, next.rotation);
      previous = next;
      if (time >= to) {
         return path;
      }
   }
}


// The share of the error left that this update makes up (see "How the error is shared out" in
// MotionWarping.h): the clip's movement in this update plus the error spread over time, out of
// the movement left in the window plus the whole error.
float
GetShare(const float stepMovement, const float remainingMovement, const float error, const float timeShare) {
   const float total = remainingMovement + error;
   if (!(total > 0.0f)) {
      return timeShare;
   }
   return std::clamp((stepMovement + error * timeShare) / total, 0.0f, 1.0f);
}

}


std::optional<uint32_t>
FindWarpWindow(const Clip& clip, const PlaybackSpan& span) {
   const float duration = clip.GetDuration();
   if (span.isBackwards || span.loopCount != 0 || !(duration > 0.0f)) {
      return std::nullopt;
   }
   const float start = ClampNormalizedTime(span.startTime) * duration;
   const float end = ClampNormalizedTime(span.endTime) * duration;
   if (!(end > start)) {
      return std::nullopt;
   }
   const std::span<const ClipWarpWindow> windows = clip.GetWarpWindows();
   for (uint32_t i = 0; i < windows.size(); ++i) {
      if (start < windows[i].endTime && end >= windows[i].startTime) {
         return i;
      }
   }
   return std::nullopt;
}


rtm::vqvf
WarpRootMotion(const Clip& clip, const ClipWarpWindow& window, const PlaybackSpan& span, const rtm::vqvf& motion, const rtm::vqvf& target, const bool isMirrored) {
   const float duration = clip.GetDuration();
   if (!clip.HasRootMotion() || span.isBackwards || span.loopCount != 0 || !(duration > 0.0f)) {
      return motion;
   }
   const float start = ClampNormalizedTime(span.startTime) * duration;
   const float end = ClampNormalizedTime(span.endTime) * duration;
   if (!(end > start) || !(start < window.endTime && end >= window.startTime)) {
      return motion;
   }

   // The part of the window still to play, and the part of it this update plays. A span that
   // starts before the window has its motion up to the window's start left as authored (the
   // shares below count from the window's start), but the error is measured from where the
   // character is now, as that is what the target is relative to.
   const float from = std::max(start, window.startTime);
   const float stepEnd = std::min(end, window.endTime);
   const float to = window.endTime;
   const bool isLastStep = end >= to;
   const float timeShare = isLastStep || !(to > from) ? 1.0f : (stepEnd - from) / (to - from);

   // Where the rest of the window, played as authored, would leave the character, relative to
   // where it is now.
   const rtm::vqvf inverseStart = rtm::vqv_inverse(SampleRootMotion(clip, start));
   // Mirroring changes neither the distances nor the angle MeasureRootPath measures below, only
   // which way they go.
   const rtm::vqvf asAuthored = rtm::vqv_mul(SampleRootMotion(clip, to), inverseStart);
   const rtm::vqvf authored = isMirrored ? MirrorTransform(asAuthored) : asAuthored;

   // A contact's target is where the joint lands: the root must end its offset back from there,
   // as the character will then face (see "Contacts" in MotionWarping.h).
   rtm::vector4f targetTranslation = target.translation;
   if (!window.contactJoint.empty()) {
      const rtm::quatf facing = window.isRotationWarped ? rtm::quat_normalize(target.rotation) : authored.rotation;
      const rtm::vector4f offset = rtm::vector_set(isMirrored ? -window.contactOffset[0] : window.contactOffset[0], window.contactOffset[1], window.contactOffset[2], 0.0f);
      targetTranslation = rtm::vector_sub(targetTranslation, rtm::quat_mul_vector3(offset, facing));
   }
   const RootPath remainingPath = MeasureRootPath(clip, inverseStart, from, to);
   const RootPath stepPath = MeasureRootPath(clip, inverseStart, from, stepEnd);

   rtm::vector4f translation = motion.translation;
   if (window.isTranslationWarped) {
      const rtm::vector4f error = rtm::vector_sub(targetTranslation, authored.translation);
      const std::array<float, 3> errors = {rtm::vector_get_x(error), rtm::vector_get_y(error), rtm::vector_get_z(error)};
      std::array<float, 3> shares = {};
      for (std::size_t axis = 0; axis < 3; ++axis) {
         shares[axis] = isLastStep ? 1.0f : GetShare(stepPath.distance[axis], remainingPath.distance[axis], std::abs(errors[axis]), timeShare);
      }
      translation = rtm::vector_add(translation, rtm::vector_set(errors[0] * shares[0], errors[1] * shares[1], errors[2] * shares[2], 0.0f));
   }

   rtm::quatf rotation = motion.rotation;
   if (window.isRotationWarped) {
      // The turn that takes where the clip would leave the character facing to where the target
      // faces: authored then correction = target, so correction = inverse(authored) then target.
      // With w positive it is the shorter way round, which is the way to turn.
      const rtm::quatf correction = rtm::quat_ensure_positive_w(rtm::quat_normalize(rtm::quat_mul(rtm::quat_conjugate(authored.rotation), rtm::quat_normalize(target.rotation))));
      const float share = isLastStep ? 1.0f : GetShare(stepPath.angle, remainingPath.angle, rtm::quat_get_angle(correction), timeShare);
      rotation = rtm::quat_normalize(rtm::quat_mul(motion.rotation, rtm::quat_slerp(rtm::quat_identity(), correction, share)));
   }

   return rtm::vqv_set(rotation, translation, rtm::vector_set(1.0f));
}


Clip
MeasureWarpContacts(const Clip& clip, const Skeleton& skeleton) {
   if (clip.GetJointCount() != skeleton.GetJointCount()) {
      throw std::invalid_argument("The clip was not made for the skeleton: they have different numbers of joints");
   }
   std::vector<ClipWarpWindow> windows(clip.GetWarpWindows().begin(), clip.GetWarpWindows().end());
   std::vector<rtm::vqvf> local(skeleton.GetJointCount());
   std::vector<rtm::vqvf> model(skeleton.GetJointCount());
   for (ClipWarpWindow& window : windows) {
      window.contactOffset = {};
      if (window.contactJoint.empty()) {
         continue;
      }
      const std::optional<uint16_t> joint = skeleton.FindJoint(window.contactJoint);
      if (!joint) {
         throw std::invalid_argument(std::format("Warp window '{}' reaches for the contact of joint '{}', which the skeleton does not have", window.name, window.contactJoint));
      }
      SampleClip(clip, skeleton, window.endTime, local);
      LocalToModel(skeleton, local, model);
      const rtm::vector4f offset = model[*joint].translation;
      window.contactOffset = {rtm::vector_get_x(offset), rtm::vector_get_y(offset), rtm::vector_get_z(offset)};
   }
   return ReplaceWarpWindows(clip, std::move(windows));
}

}
