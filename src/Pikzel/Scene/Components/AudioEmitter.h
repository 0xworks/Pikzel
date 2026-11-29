#pragma once

#include "Pikzel/Asset/AssetId.h"

namespace Pikzel {

// Plays sounds from an entity: a looping ambience, a prop's hum, a character's footsteps (see
// docs/Audio.md and Scene/AudioSystem.h).
//
// Unlike an Animator, which produces one pose, an emitter often has several sounds playing at
// once, as one footstep or gunshot outlasts the gap before the next. So playing is an action on
// the emitter, not a state of it: each AudioSystem::Play starts a new voice of the emitter's clip,
// and the voices overlap. IsPlayingOnStart plays once when the emitter starts running, which with
// IsLooping is an ambience.
//
// Volume and Pitch apply to every voice the emitter is playing, as they change. IsLooping applies
// to voices started after it changes.
struct AudioEmitter {
   // The sound to play (an AudioClipAsset). Null for none.
   AssetId Clip;
   // A linear factor: 1 plays the clip as recorded, 0.5 about 6 dB quieter.
   float Volume = 1.0f;
   // A rate multiplier: 2 plays twice as fast and an octave up, 0.5 half as fast and an octave
   // down.
   float Pitch = 1.0f;
   bool IsLooping = false;
   bool IsPlayingOnStart = true;

   // Runtime state, written by AudioSystem::Update and not saved.

   // Whether the emitter has started running, and so played on start if it does. An emitter added
   // while the game runs (in a prefab instance, say) starts in the frame it first appears.
   bool IsStarted = false;
};

}
