#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Audio/AudioBus.h"

#include <cstdint>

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
// A spatial emitter is heard from where it is, by the scene's AudioListener: quieter with
// distance, from the side it is on, and higher or lower in pitch as it moves towards or away from
// the listener (see Audio/Spatialisation.h). One that is not spatial, for music or an interface
// sound, plays as recorded wherever it is.
//
// Volume, Pitch and the spatial settings apply to every voice the emitter is playing, as they
// change. IsLooping, IsSpatial, Bus and Priority apply to voices started after they change.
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
   // Positioned in the world: attenuated, panned and doppler-shifted by where it is relative to
   // the listener. Off for music and interface sounds.
   bool IsSpatial = true;
   // Full volume within this distance, in metres.
   float MinDistance = 1.0f;
   // Silent beyond this distance, in metres, where its voices go virtual (see Audio/Mixer.h).
   float MaxDistance = 50.0f;
   // Scales the doppler shift: 0 for none, 1 for what physics says. A shift can be distracting on
   // sounds that move fast but are not meant to sound it, such as a camera-mounted ambience.
   float DopplerFactor = 1.0f;
   // The group the sound is mixed in, whose volume applies to it (see Audio/AudioBus.h).
   AudioBus Bus = AudioBus::Effects;
   // When too many voices play, those of higher-priority emitters are kept and lower ones stolen
   // (see "Stealing" in Audio/Mixer.h).
   uint32_t Priority = 0;

   // Runtime state, written by AudioSystem::Update and not saved.

   // Whether the emitter has started running, and so played on start if it does. An emitter added
   // while the game runs (in a prefab instance, say) starts in the frame it first appears.
   bool IsStarted = false;
};

}
