#include "Pikzel/Animation/Clip.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

void
CheckTrack(const ClipTrack& track, const uint32_t frameCount, const std::size_t valueCount, const std::size_t joint, const std::string_view what) {
   if (track.count != 0 && track.count != 1 && track.count != frameCount) {
      throw std::invalid_argument(std::format("Joint {}'s {} track has {} values, but a clip of {} frames needs 0, 1 or {}", joint, what, track.count, frameCount, frameCount));
   }
   if (std::size_t{track.first} + track.count > valueCount) {
      throw std::invalid_argument(std::format("Joint {}'s {} track reads values {} to {}, but there are only {}", joint, what, track.first, std::size_t{track.first} + track.count, valueCount));
   }
}


// Where a time falls between frames: the frame before it, the frame after it, and how far
// it is from the one to the other.
struct FramePosition {
   uint32_t before = 0;
   uint32_t after = 0;
   float alpha = 0.0f;
};


FramePosition
FindFrames(const Clip& clip, const float time) {
   const uint32_t lastFrame = clip.GetFrameCount() - 1;
   if (lastFrame == 0 || !(time > 0.0f)) {
      // A single frame, or a time at or before the start (or not a number).
      return {};
   }
   const float frame = std::min(time / clip.GetDuration(), 1.0f) * static_cast<float>(lastFrame);
   const auto before = std::min(static_cast<uint32_t>(frame), lastFrame);
   return {.before = before, .after = std::min(before + 1, lastFrame), .alpha = frame - static_cast<float>(before)};
}


template<typename T, typename Interpolate>
void
SampleTrack(const ClipTrack& track, const std::span<const T> values, const FramePosition& position, T& result, Interpolate interpolate) {
   if (track.count == 0) {
      return;
   }
   const T* first = values.data() + track.first;
   if (track.count == 1) {
      result = first[0];
      return;
   }
   result = interpolate(first[position.before], first[position.after], position.alpha);
}


template<typename T>
std::vector<T>
ToVector(const std::span<const T> values) {
   return std::vector<T>(values.begin(), values.end());
}


// A copy of clip with the root track, warp windows and curves given in place of its own.
Clip
CopyClip(const Clip& clip, const std::span<const rtm::vqvf> rootMotion, std::vector<ClipWarpWindow> warpWindows, std::vector<ClipCurve> curves) {
   return Clip(clip.GetDuration(), clip.GetFrameCount(), ToVector(clip.GetJoints()), ToVector(clip.GetRotations()), ToVector(clip.GetTranslations()), ToVector(clip.GetScales()), ToVector(rootMotion), ToVector(clip.GetEvents()), clip.IsAdditive(), std::move(warpWindows), std::move(curves));
}

}


Clip::Clip(const float duration, const uint32_t frameCount, std::vector<ClipJoint> joints, std::vector<rtm::quatf> rotations, std::vector<rtm::vector4f> translations, std::vector<rtm::vector4f> scales, std::vector<rtm::vqvf> rootMotion, std::vector<ClipEvent> events, const bool isAdditive, std::vector<ClipWarpWindow> warpWindows, std::vector<ClipCurve> curves)
: m_Duration(duration)
, m_FrameCount(frameCount)
, m_Joints(std::move(joints))
, m_Rotations(std::move(rotations))
, m_Translations(std::move(translations))
, m_Scales(std::move(scales))
, m_RootMotion(std::move(rootMotion))
, m_Events(std::move(events))
, m_IsAdditive(isAdditive)
, m_WarpWindows(std::move(warpWindows))
, m_Curves(std::move(curves)) {
   if (m_FrameCount == 0) {
      throw std::invalid_argument("A clip must have at least one frame");
   }
   if (!std::isfinite(m_Duration) || m_Duration < 0.0f || (m_FrameCount == 1) != (m_Duration == 0.0f)) {
      throw std::invalid_argument(std::format("A clip of {} frames cannot last {} seconds: one frame lasts no time, and several some", m_FrameCount, m_Duration));
   }
   if (m_Joints.size() > MaxJointCount) {
      throw std::invalid_argument(std::format("A clip has {} joints, more than the {} allowed", m_Joints.size(), MaxJointCount));
   }
   for (std::size_t i = 0; i < m_Joints.size(); ++i) {
      CheckTrack(m_Joints[i].rotation, m_FrameCount, m_Rotations.size(), i, "rotation");
      CheckTrack(m_Joints[i].translation, m_FrameCount, m_Translations.size(), i, "translation");
      CheckTrack(m_Joints[i].scale, m_FrameCount, m_Scales.size(), i, "scale");
   }
   if (!m_RootMotion.empty() && m_RootMotion.size() != m_FrameCount) {
      throw std::invalid_argument(std::format("A clip of {} frames has a root track of {}; it needs one per frame, or none", m_FrameCount, m_RootMotion.size()));
   }
   for (const ClipEvent& event : m_Events) {
      if (!(event.time >= 0.0f && event.time <= m_Duration)) {
         throw std::invalid_argument(std::format("Event '{}' is at {} seconds, outside a clip of {}", event.name, event.time, m_Duration));
      }
   }
   // Stable, so that events at the same time keep the order they were authored in.
   std::ranges::stable_sort(m_Events, {}, &ClipEvent::time);
   for (const ClipWarpWindow& window : m_WarpWindows) {
      if (!(window.startTime >= 0.0f && window.startTime <= window.endTime && window.endTime <= m_Duration)) {
         throw std::invalid_argument(std::format("Warp window '{}' runs from {} to {} seconds, which is not a stretch of a clip of {}", window.name, window.startTime, window.endTime, m_Duration));
      }
   }
   std::ranges::stable_sort(m_WarpWindows, {}, &ClipWarpWindow::startTime);
   for (const ClipCurve& curve : m_Curves) {
      if (curve.values.size() != 1 && curve.values.size() != m_FrameCount) {
         throw std::invalid_argument(std::format("Curve '{}' has {} values, but a clip of {} frames needs 1 or {}", curve.name, curve.values.size(), m_FrameCount, m_FrameCount));
      }
      if (!std::ranges::all_of(curve.values, [](const float value) {
             return std::isfinite(value);
          })) {
         throw std::invalid_argument(std::format("Curve '{}' has a value that is not finite", curve.name));
      }
   }
   std::ranges::sort(m_Curves, {}, &ClipCurve::name);
   if (const auto repeated = std::ranges::adjacent_find(m_Curves, {}, &ClipCurve::name); repeated != m_Curves.end()) {
      throw std::invalid_argument(std::format("A clip has more than one curve named '{}'", repeated->name));
   }
}


float
Clip::GetDuration() const {
   return m_Duration;
}


uint32_t
Clip::GetFrameCount() const {
   return m_FrameCount;
}


uint32_t
Clip::GetJointCount() const {
   return static_cast<uint32_t>(m_Joints.size());
}


std::span<const ClipJoint>
Clip::GetJoints() const {
   return m_Joints;
}


std::span<const rtm::quatf>
Clip::GetRotations() const {
   return m_Rotations;
}


std::span<const rtm::vector4f>
Clip::GetTranslations() const {
   return m_Translations;
}


std::span<const rtm::vector4f>
Clip::GetScales() const {
   return m_Scales;
}


std::span<const rtm::vqvf>
Clip::GetRootMotion() const {
   return m_RootMotion;
}


bool
Clip::HasRootMotion() const {
   return !m_RootMotion.empty();
}


std::span<const ClipEvent>
Clip::GetEvents() const {
   return m_Events;
}


std::span<const ClipWarpWindow>
Clip::GetWarpWindows() const {
   return m_WarpWindows;
}


std::span<const ClipCurve>
Clip::GetCurves() const {
   return m_Curves;
}


bool
Clip::IsAdditive() const {
   return m_IsAdditive;
}


void
SampleClip(const Clip& clip, const Skeleton& skeleton, const float time, const std::span<rtm::vqvf> pose) {
   if (clip.GetJointCount() != skeleton.GetJointCount() || pose.size() != skeleton.GetJointCount()) {
      throw std::invalid_argument(std::format("Sampling a clip of {} joints for a skeleton of {} into a pose of {}; they must all be the same", clip.GetJointCount(), skeleton.GetJointCount(), pose.size()));
   }

   if (clip.IsAdditive()) {
      std::ranges::fill(pose, rtm::vqv_identity());
   } else {
      std::ranges::copy(skeleton.GetRestPose(), pose.begin());
   }

   const FramePosition position = FindFrames(clip, time);
   const auto lerpVector = [](const rtm::vector4f a, const rtm::vector4f b, const float alpha) {
      return rtm::vector_lerp(a, b, alpha);
   };
   // quat_lerp takes the shorter way round (negating one end if they are more than half a turn
   // apart) and normalizes the result.
   const auto lerpRotation = [](const rtm::quatf a, const rtm::quatf b, const float alpha) {
      return rtm::quat_lerp(a, b, alpha);
   };
   const std::span<const ClipJoint> joints = clip.GetJoints();
   for (std::size_t i = 0; i < joints.size(); ++i) {
      SampleTrack(joints[i].rotation, clip.GetRotations(), position, pose[i].rotation, lerpRotation);
      SampleTrack(joints[i].translation, clip.GetTranslations(), position, pose[i].translation, lerpVector);
      SampleTrack(joints[i].scale, clip.GetScales(), position, pose[i].scale, lerpVector);
   }
}


rtm::vqvf
SampleRootMotion(const Clip& clip, const float time) {
   const std::span<const rtm::vqvf> track = clip.GetRootMotion();
   if (track.empty()) {
      return rtm::vqv_identity();
   }
   const FramePosition position = FindFrames(clip, time);
   const rtm::vqvf& before = track[position.before];
   const rtm::vqvf& after = track[position.after];
   return rtm::vqv_set(rtm::quat_lerp(before.rotation, after.rotation, position.alpha), rtm::vector_lerp(before.translation, after.translation, position.alpha), rtm::vector_set(1.0f));
}


float
SampleCurve(const Clip& clip, const ClipCurve& curve, const float time) {
   if (curve.values.size() == 1) {
      return curve.values.front();
   }
   const FramePosition position = FindFrames(clip, time);
   return std::lerp(curve.values[position.before], curve.values[position.after], position.alpha);
}


// Each value of a track becomes its difference from the reference's value for that part of
// that joint. The tracks keep their ranges, so a track that was constant stays constant.
Clip
MakeAdditiveClip(const Clip& clip, const std::span<const rtm::vqvf> reference) {
   if (clip.IsAdditive()) {
      throw std::invalid_argument("The clip is already additive");
   }
   if (reference.size() != clip.GetJointCount()) {
      throw std::invalid_argument(std::format("Making a clip of {} joints additive against a reference pose of {}", clip.GetJointCount(), reference.size()));
   }
   std::vector<rtm::quatf> rotations(clip.GetRotations().begin(), clip.GetRotations().end());
   std::vector<rtm::vector4f> translations(clip.GetTranslations().begin(), clip.GetTranslations().end());
   std::vector<rtm::vector4f> scales(clip.GetScales().begin(), clip.GetScales().end());

   const std::span<const ClipJoint> joints = clip.GetJoints();
   for (std::size_t joint = 0; joint < joints.size(); ++joint) {
      const rtm::vqvf& r = reference[joint];
      // a * inverse(r): rtm::quat_mul(x, y) applies x, then y.
      const rtm::quatf inverseRotation = rtm::quat_conjugate(rtm::quat_normalize(r.rotation));
      for (uint32_t i = 0; i < joints[joint].rotation.count; ++i) {
         rtm::quatf& value = rotations[joints[joint].rotation.first + i];
         value = rtm::quat_normalize(rtm::quat_mul(inverseRotation, value));
      }
      for (uint32_t i = 0; i < joints[joint].translation.count; ++i) {
         rtm::vector4f& value = translations[joints[joint].translation.first + i];
         value = rtm::vector_sub(value, r.translation);
      }
      // A reference scale of 0 on an axis has no ratio to take: that axis is left unscaled.
      const auto ratio = [](const float a, const float b) {
         return b != 0.0f ? a / b : 1.0f;
      };
      for (uint32_t i = 0; i < joints[joint].scale.count; ++i) {
         rtm::vector4f& value = scales[joints[joint].scale.first + i];
         value = rtm::vector_set(ratio(rtm::vector_get_x(value), rtm::vector_get_x(r.scale)), ratio(rtm::vector_get_y(value), rtm::vector_get_y(r.scale)), ratio(rtm::vector_get_z(value), rtm::vector_get_z(r.scale)), 0.0f);
      }
   }

   std::vector<rtm::vqvf> rootMotion(clip.GetRootMotion().begin(), clip.GetRootMotion().end());
   std::vector<ClipEvent> events(clip.GetEvents().begin(), clip.GetEvents().end());
   std::vector<ClipWarpWindow> warpWindows(clip.GetWarpWindows().begin(), clip.GetWarpWindows().end());
   return Clip(clip.GetDuration(), clip.GetFrameCount(), std::vector<ClipJoint>(joints.begin(), joints.end()), std::move(rotations), std::move(translations), std::move(scales), std::move(rootMotion), std::move(events), true, std::move(warpWindows), std::vector<ClipCurve>(clip.GetCurves().begin(), clip.GetCurves().end()));
}


Clip
ReplaceWarpWindows(const Clip& clip, std::vector<ClipWarpWindow> warpWindows) {
   return CopyClip(clip, clip.GetRootMotion(), std::move(warpWindows), ToVector(clip.GetCurves()));
}


Clip
ReplaceCurves(const Clip& clip, std::vector<ClipCurve> curves) {
   return CopyClip(clip, clip.GetRootMotion(), ToVector(clip.GetWarpWindows()), std::move(curves));
}


Clip
RemoveRootMotion(const Clip& clip) {
   return CopyClip(clip, {}, ToVector(clip.GetWarpWindows()), ToVector(clip.GetCurves()));
}

}
