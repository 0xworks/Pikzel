#pragma once

#include "Pikzel/Animation/Skeleton.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Animation clips: how a skeleton's joints move over time, and sampling them into a pose.
//
// A clip is stored as frames at a fixed rate, one transform per animated joint per frame,
// in its skeleton's joint order, so that sampling writes straight into a pose with no
// lookup by name. The importer resamples glTF's keyframes, which can have any timing and
// three kinds of interpolation, into this one uniform form (see SplitModel). Sampling is
// then the same for every clip: find the two frames around the time and interpolate between
// them.
//
// Each joint has three tracks, rotation, translation and scale, and each track holds one of:
//  - no values: the clip does not animate that part of the joint, which keeps its rest pose;
//  - one value: the part is animated but does not change, so one value stands for every
//    frame;
//  - a value per frame.
// Most joints of most clips animate rotation only, so collapsing the other tracks keeps clips
// a fraction of the size they would be with a full transform per joint per frame.
//
// A clip can also carry a root track, the movement of the character as a whole that was
// taken out of one of its joints when it was imported (see RootMotion.h), events, named
// moments such as a foot touching the ground (see FindCrossedEvents in Playback.h), and warp
// windows, stretches of the root motion that gameplay may bend to reach a point in the world
// (see MotionWarping.h). And it can carry curves, named numbers that change over the clip, such as
// whether a foot is planted (see Curves.h).
//
// A clip may be additive: its tracks hold differences from a reference pose rather than poses
// (see "Additive poses" in Blend.h), made at import by MakeAdditiveClip. Such a clip means
// nothing on its own; it is added to another pose by an Additive node in an animation graph.
//
// This is the uncompressed reference form: simple, and exact at its frames. The Animation
// Compression Library is the planned next step once there are enough clips for size to
// matter, behind the same SampleClip (see docs/AnimationBrief.md).
namespace Pikzel {

// A range of one of a clip's value arrays: count is 0 (not animated), 1 (constant) or the
// clip's frame count.
struct ClipTrack {
   uint32_t first = 0;
   uint32_t count = 0;

   bool operator==(const ClipTrack&) const = default;
};

// A joint's tracks.
struct ClipJoint {
   ClipTrack rotation;
   ClipTrack translation;
   ClipTrack scale;

   bool operator==(const ClipJoint&) const = default;
};

// A named moment in a clip, such as a foot touching the ground or a weapon being released,
// reported when playback passes it (see FindCrossedEvents). Events are authored in a model's
// import settings, since glTF has no way to carry them.
struct ClipEvent {
   std::string name;
   // Seconds from the clip's start: from 0 to its duration.
   float time = 0.0f;

   bool operator==(const ClipEvent&) const = default;
};

// A stretch of a clip whose root motion may be warped (see MotionWarping.h): bent so that, at
// the window's end, the character is where gameplay asked, such as with its hands on a ledge
// measured in the world rather than where the clip was authored to put them. Like events,
// warp windows are authored in a model's import settings.
struct ClipWarpWindow {
   // The warp target the window reaches for: gameplay sets a target of this name on the
   // Animator (Animator::WarpTargets). With no target of that name, the clip plays as authored.
   std::string name;
   // Seconds from the clip's start, with startTime <= endTime, both within the clip.
   float startTime = 0.0f;
   float endTime = 0.0f;
   // Whether the window moves the character to the target's position, turns it to the
   // target's facing, or both.
   bool isTranslationWarped = true;
   bool isRotationWarped = true;
   // The joint whose contact the window reaches for, such as the foot that lands on a step, or
   // none. With one, the target says where that joint should be when the window ends, rather than
   // where the root should be: gameplay measures a step's edge, not where the character must stand
   // to put its foot on it (see "Contacts" in MotionWarping.h).
   std::string contactJoint;
   // Where contactJoint is at the window's end, relative to the root then (in the skeleton's
   // model space), measured from the clip when it is imported (MeasureWarpContacts). Zero with no
   // contact joint. Not part of import settings, which name the joint only.
   std::array<float, 3> contactOffset = {};

   bool operator==(const ClipWarpWindow&) const = default;
};

// A named number that changes over a clip (see Curves.h).
struct ClipCurve {
   std::string name;
   // One value, for a curve that does not change, or one per frame.
   std::vector<float> values;

   bool operator==(const ClipCurve&) const = default;
};

class Clip {
public:
   // An empty clip, of no joints.
   Clip() = default;

   // A clip of joints.size() joints, whose frameCount frames are spread evenly over duration
   // seconds: frame i is at i * duration / (frameCount - 1), so the first frame is at 0 and
   // the last at duration. A clip of one frame has a duration of 0, and holds a single pose.
   // Each joint's tracks are ranges of the value arrays (rotations, translations, scales);
   // translations' and scales' w is ignored.
   //
   // rootMotion is the root track, one transform per frame (see RootMotion.h), or empty for a
   // clip with no root motion. events are sorted by time here, so they can be given in any
   // order, and so are warpWindows, by their start. isAdditive says that the tracks hold
   // differences from a reference pose (see MakeAdditiveClip). curves are sorted by name.
   //
   // Throws std::invalid_argument if there are no frames, the duration is negative, not
   // finite or does not match the frame count (zero for one frame, more for several), a
   // track's count is not 0, 1 or frameCount, a track's range is outside its array, the root
   // track is neither empty nor one per frame, an event's time is outside the clip, a warp
   // window is outside the clip or ends before it starts, or a curve has neither one value nor
   // one per frame, a value that is not finite, or another's name.
   Clip(float duration, uint32_t frameCount, std::vector<ClipJoint> joints, std::vector<rtm::quatf> rotations, std::vector<rtm::vector4f> translations, std::vector<rtm::vector4f> scales, std::vector<rtm::vqvf> rootMotion = {}, std::vector<ClipEvent> events = {}, bool isAdditive = false, std::vector<ClipWarpWindow> warpWindows = {}, std::vector<ClipCurve> curves = {});

   float GetDuration() const;
   uint32_t GetFrameCount() const;
   uint32_t GetJointCount() const;

   std::span<const ClipJoint> GetJoints() const;
   std::span<const rtm::quatf> GetRotations() const;
   std::span<const rtm::vector4f> GetTranslations() const;
   std::span<const rtm::vector4f> GetScales() const;

   // The root track: where the character is at each frame, relative to where it was at the
   // first. Empty if the clip has no root motion.
   std::span<const rtm::vqvf> GetRootMotion() const;
   bool HasRootMotion() const;

   // Sorted by time.
   std::span<const ClipEvent> GetEvents() const;

   // Sorted by start time.
   std::span<const ClipWarpWindow> GetWarpWindows() const;

   // Sorted by name.
   std::span<const ClipCurve> GetCurves() const;

   // Whether the tracks hold differences from a reference pose, to be added to another pose,
   // rather than a pose.
   bool IsAdditive() const;

private:
   float m_Duration = 0.0f;
   uint32_t m_FrameCount = 1;
   std::vector<ClipJoint> m_Joints;
   std::vector<rtm::quatf> m_Rotations;
   std::vector<rtm::vector4f> m_Translations;
   std::vector<rtm::vector4f> m_Scales;
   std::vector<rtm::vqvf> m_RootMotion;
   std::vector<ClipEvent> m_Events;
   bool m_IsAdditive = false;
   std::vector<ClipWarpWindow> m_WarpWindows;
   std::vector<ClipCurve> m_Curves;
};

// Writes the clip's pose at time seconds into pose, one joint-local transform per joint of
// skeleton, the skeleton the clip was made for.
//
// The pose starts as the skeleton's rest pose, and the clip's tracks are written over it: a
// part of a joint the clip does not animate keeps its rest value. Resetting is done here, in
// the one place every clip is sampled, so that no caller can forget it and be left with
// values from whatever the pose held before. An additive clip's pose starts at identity
// instead, which adds nothing (see Blend.h), so a joint it does not animate is left as it is
// by adding it.
//
// Between frames, translation and scale are interpolated linearly and rotation by normalized
// linear interpolation along the shorter way round. Times outside the clip are clamped to
// it: looping is the player's job (see Playback.h).
//
// Throws std::invalid_argument if the clip, skeleton and pose do not all have the same
// number of joints.
void SampleClip(const Clip& clip, const Skeleton& skeleton, float time, std::span<rtm::vqvf> pose);

// The clip's root track at time seconds: where the character is then, relative to where it was
// at the clip's start, interpolated between frames as SampleClip does. Identity for a clip
// with no root motion. Times outside the clip are clamped to it.
rtm::vqvf SampleRootMotion(const Clip& clip, float time);

// The value at time seconds of curve, one of clip's, interpolated linearly between frames. Times
// outside the clip are clamped to it.
float SampleCurve(const Clip& clip, const ClipCurve& curve, float time);

// The additive clip that adds clip's movement away from reference: each value of each track
// with the reference pose's taken out of it (see "Additive poses" in Blend.h), so that adding
// the result to the reference pose gives clip back. reference holds one joint-local
// transform per joint, such as a skeleton's rest pose, or a frame of the clip itself or of
// another clip of the same skeleton (an idle, for a lean meant to be added to it).
//
// Only the tracks clip has are made differences: a part of a joint it does not animate stays
// unanimated, adding nothing, rather than becoming the difference between the rest pose and
// the reference. The root track, events, warp windows and curves are kept as they
// are.
//
// Throws std::invalid_argument if clip is already additive, or reference does not have one
// transform per joint of clip.
Clip MakeAdditiveClip(const Clip& clip, std::span<const rtm::vqvf> reference);

// A copy of clip with other warp windows, which are checked as the Clip constructor checks them.
Clip ReplaceWarpWindows(const Clip& clip, std::vector<ClipWarpWindow> warpWindows);

// A copy of clip with other curves, likewise.
Clip ReplaceCurves(const Clip& clip, std::vector<ClipCurve> curves);

// A copy of clip without its root track.
Clip RemoveRootMotion(const Clip& clip);

}
