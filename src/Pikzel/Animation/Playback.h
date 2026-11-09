#pragma once

#include <cstdint>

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

}
