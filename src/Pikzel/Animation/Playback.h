#pragma once

#include "Pikzel/Animation/Clip.h"

#include <cstdint>
#include <vector>

// Moving a clip's time along as it plays.
//
// A player keeps its time as normalized time: the fraction of the clip played, from 0 at its
// start to 1 at its end, rather than seconds. Looping is then a wrap of [0, 1), whatever the
// clip's length, and so is comparing or carrying time between clips of different lengths,
// which synchronised blending will do (see docs/AnimationBrief.md). A clip's time in seconds
// is its normalized time times its duration.
namespace Pikzel {

// What happened in one step of playback.
struct PlaybackStep {
   // How many times the time wrapped round (past the end playing forwards, or past the start
   // playing backwards). Usually 0 or 1, but a long step through a short clip can loop
   // several times, and each loop counts: events at the loop point fire for every one.
   uint32_t loopCount = 0;
   // Whether a clip that does not loop reached its end (its start, playing backwards) in this
   // step. Reported once, on the step that gets there; after that the time stays at the end.
   bool hasFinished = false;

   bool operator==(const PlaybackStep&) const = default;
};

// Advances normalizedTime by deltaTime seconds of a clip lasting duration seconds, played at
// speed (1 is as authored, 2 twice as fast, negative backwards).
//
// A looping clip's time wraps to stay in [0, 1). One that does not loop stops at 1 (or at 0,
// playing backwards). A clip of no duration is a single pose, with nowhere to move to: its
// time is left as it is, and it never loops or finishes.
//
// normalizedTime is clamped to [0, 1] first, so that a time set from outside (scrubbing, or
// a clip changed for a shorter one) is always valid.
PlaybackStep AdvancePlayback(float& normalizedTime, float duration, float deltaTime, float speed, bool isLooping);

// normalizedTime clamped to [0, 1], as AdvancePlayback clamps it before moving it; a time that
// is not a number becomes 0.
float ClampNormalizedTime(float normalizedTime);

// The stretch of a clip that one step of playback passed over, for working out what happened
// along the way: how far the character moved (GetRootMotion in RootMotion.h), and which events
// it passed (FindCrossedEvents).
//
// Playing forwards from startTime, the span runs to the end, wraps to the start loopCount
// times (passing the whole clip loopCount - 1 times in between), and ends at endTime; with no
// loops, it runs straight from startTime to endTime. Backwards is the mirror image. A time set
// directly, by scrubbing, is not playback: the span of a step that started from it starts
// where it was set, so scrubbing itself neither moves the character nor fires events.
struct PlaybackSpan {
   // Normalized, both clamped to [0, 1].
   float startTime = 0.0f;
   float endTime = 0.0f;
   uint32_t loopCount = 0;
   bool isBackwards = false;
};

// The most loops of one span that root motion and events are worked out for. AdvancePlayback
// counts every loop, however many, but a step that loops a thousand times is not playback
// anyone can see, and the cost of following it is proportional to the loops.
inline constexpr uint32_t MaxSpanLoops = 1000;

// Appends to events the index (into clip.GetEvents()) of each of the clip's events that the
// span passes, in the order it passes them. An event is passed when playback moves onto or
// past its time from before it: playing forwards from a to b, an event at e fires if
// a < e <= b. So an event at the time playback starts from does not fire (it fired on the
// step that arrived there), and one at the time it stops does. A loop passes every event, an
// event at the very start or end once per wrap, as the clip's two ends are the same moment of
// a loop.
void FindCrossedEvents(const Clip& clip, const PlaybackSpan& span, std::vector<uint32_t>& events);

}
