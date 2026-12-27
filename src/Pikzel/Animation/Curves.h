#pragma once

#include "Pikzel/Animation/Clip.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Curves: named numbers that change over a clip, sampled and blended beside its pose.
//
// A clip event says that something happens at a moment. A curve says how much of something there
// is all along: whether a foot is planted, how strongly a hand should reach for its target, how
// far a smile has got. Each is a name and a value per frame (ClipCurve in Clip.h), sampled at the
// clip's time as its joints are. Whatever wants the number looks it up by name on the Animator
// once the character has been posed; foot placement is the first to (see "Planted feet" in
// Scene/FootPlacementSystem.h).
//
// Blending
// --------
// Curves follow the pose they came with, so what they say stays true of the pose shown. A walk
// at 0.7 mixed with a run at 0.3 has 0.7 of the walk's curves and 0.3 of the run's, and a
// cross-fade moves from one state's curves to the other's. A curve that one side does not have
// counts as 0 there, so it fades out rather than stopping dead.
//
// Layers are the exception, as curves belong to the character rather than to any joint:
//
//  - Without a bone mask, a layer covers the whole body, and its curves are blended in by its
//    weight, like its joints.
//  - With one, the base's curves are kept and the layer's ignored, as its root motion is. A wave
//    laid over a walk's arms comes from a clip of someone standing still, whose feet are planted
//    throughout; its curves must not plant the walk's.
//
// An additive pose's curves are added to the base's by its weight, under the same rule.
//
// An inertialized transition cuts curves over to the state entered at once, since the offset it
// decays is made of joints. Something that would show the jump smooths it itself, as foot
// placement does.
//
// Names and storage
// -----------------
// A pose's curves are a list of names and values, sorted by name so that two lists can be matched
// without a table shared between clips. That compares strings while blending, which is cheap for
// the few curves a clip has. Scores of them, as morph targets would bring, would be better
// resolved to indices when a clip is loaded.
namespace Pikzel {

// One curve's value in a pose.
struct CurveValue {
   std::string name;
   float value = 0.0f;

   bool operator==(const CurveValue&) const = default;
};

// A pose's curves, sorted by name, each name once.
using CurveValues = std::vector<CurveValue>;

// The value of the curve of that name, or nothing if there is none.
std::optional<float> FindCurveValue(std::span<const CurveValue> values, std::string_view name);

// Writes the value of each of the clip's curves at time seconds into values, replacing what it
// held.
void SampleCurves(const Clip& clip, float time, CurveValues& values);

// Blends other into values by weight, from 0 (values as they are) to 1 (other's).
void BlendCurves(CurveValues& values, std::span<const CurveValue> other, float weight);

// Adds weight times additive to values.
void AddCurves(CurveValues& values, std::span<const CurveValue> additive, float weight);

// Gives each curve named for one side of the body the other side's name (see GetMirrorName in
// Skeleton.h), for a pose played mirrored: the left foot's plant becomes the right's.
void MirrorCurves(CurveValues& values);

// A curve as a person writes it: values at times in seconds, joined by straight lines, and
// holding the first and last beyond them. Clips store a value per frame instead, like their other
// tracks, so keys are resampled when a clip is imported.
struct CurveKey {
   float time = 0.0f;
   float value = 0.0f;

   bool operator==(const CurveKey&) const = default;
};

struct KeyedCurve {
   std::string name;
   // In any order.
   std::vector<CurveKey> keys;

   bool operator==(const KeyedCurve&) const = default;
};

// The curve's values at the frames of a clip of that duration and frame count. A curve without
// keys is 0 throughout.
ClipCurve MakeClipCurve(const KeyedCurve& curve, float duration, uint32_t frameCount);

// The curve as keys, for editing: one where its slope changes, so that resampling them gives the
// curve back.
KeyedCurve MakeKeyedCurve(const ClipCurve& curve, float duration);

}
