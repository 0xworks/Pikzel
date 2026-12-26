#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Audio/AudioBus.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Audio/Spatialisation.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/types.h>

#include <array>
#include <span>
#include <unordered_map>
#include <vector>

namespace Pikzel {

class CameraSystem;
class Scene;
struct AudioEmitter;

// A voice playing, for tools to list.
struct AudioVoiceInfo {
   Entity emitter;
   AssetId clip;
   AudioBus bus = AudioBus::Effects;
   // Its gain, with its emitter's and the listener's, distance and all, but not its bus's.
   float gain = 0.0f;
   // Too quiet to be mixed, its buses' gains included (see "Virtual voices" in Audio/Mixer.h).
   bool isVirtual = false;
};

// Plays a scene's AudioEmitters through a mixer: the bridge between the scene, on the game thread,
// and the mixer, whose voices play on the audio thread (see Audio/Mixer.h and docs/Audio.md).
//
// Each frame, once the world's transforms are final, Update
//
//  - collects the voices the mixer has finished, and forgets them;
//  - finds the listener, and where it is and how fast it is moving;
//  - starts the voices asked for (Play, PlayOneShot, and emitters playing on start) whose clips
//    have loaded;
//  - stops the voices of emitters that have gone, whether the entity was destroyed or the
//    component removed;
//  - works out each emitter's gain, pan and pitch, from its Volume and Pitch and, if it is
//    spatial, from where it is relative to the listener and how the two are moving (see
//    Audio/Spatialisation.h), and sends them to its voices when they change;
//  - pauses or resumes every voice with the world, but for those on the Interface bus, as an
//    interface is used while the game behind it is paused.
//
// Spatialisation is worked out here, once a frame per emitter, rather than on the audio thread:
// it needs the scene's transforms, which belong to the game thread, and once a frame is often
// enough, as the mixer ramps gain and pan across each block. All of an emitter's voices share its
// position, so they share the result, each scaled by the volume and pitch it was started with
// (1 for Play; PlayOneShot's own, for variation).
//
// The listener is the AudioListener on the active camera's entity, if it has one, or else the
// first in the scene (see FindListener). Without one, spatial sounds are heard from the origin,
// facing down -Z, and a warning is logged once. Velocities, of the listener and of each emitter
// playing, come from their positions differenced between frames, so anything that moves, by
// physics, animation or a script, is doppler-shifted without saying how fast it goes.
//
// The audio system knows nothing of animation. A footstep plays because a script, told of the
// animation event, decides it should and calls Play (see "Animation events" in docs/Scripting.md).
//
// A world without a mixer (SetMixer(nullptr), the default) is silent: a program running headless
// has no audio device to render one. Play still accepts requests, and drops them, so gameplay that
// plays sounds runs unchanged.
//
// Clips are loaded through the asset manager when an emitter first asks for one, and kept while
// the system lives (ReleaseAssets lets them go), so the second footstep does not load its clip
// again. A voice asked for while its clip is loading starts once it has loaded. The mixer holds
// each playing clip itself until its voice has finished (see "Voices and their clips" in
// Mixer.h), so letting go here never frees samples the audio thread is reading.
//
// When a clip is recompiled (InvalidateAssets), voices started from then on play the new version.
// One already playing goes on with the old: its position means nothing in the new samples, and most
// sounds are over in a moment. A loop may never be, so an emitter's loop starts again from the
// beginning with the new version, once that has loaded.
//
// Buses (see Audio/AudioBus.h) have the project's volumes (SetMix) multiplied by the game's
// (SetBusVolume), or none if the game has muted them. The game's are its player's options, so
// changing scene, which is part of playing, keeps them (as Clear does); they go back to 1 when play
// stops (ResetBuses).
class AudioSystem {
public:
   // assets must outlive the system.
   explicit AudioSystem(AssetManager& assets);
   // Stops the voices still playing.
   ~AudioSystem();

   AudioSystem(const AudioSystem&) = delete;
   AudioSystem& operator=(const AudioSystem&) = delete;

   // The mixer to play through, or nullptr for silence. It must outlive the system, or be replaced
   // before it goes. Replacing it stops the voices playing on the old one.
   void SetMixer(Mixer* mixer);
   Mixer* GetMixer() const;

   // Starts loading the clips of the scene's emitters, so that the first sounds do not wait for
   // them. Does not wait.
   void LoadAssets(const Scene& scene);
   void ReleaseAssets();
   // Forgets the given clips, which have been recompiled, so that they are loaded again when next
   // played, and has emitters looping one start it again (see above).
   void InvalidateAssets(std::span<const AssetId> ids);

   // Starts a new voice of the emitter's clip in the next Update, overlapping any it is already
   // playing. Does nothing for an entity with no AudioEmitter, or no clip, when that Update comes.
   void Play(Entity emitter);
   // Starts a new voice of another clip from the emitter in the next Update: its position,
   // distances and priority, with volume and pitch multiplying the emitter's own, for this voice
   // only. Never looped. This is how one emitter plays a character's footsteps, landings and
   // breaths, each step a different clip at a slightly different pitch, without an emitter for
   // each. The first one-shot of a clip not loaded yet waits for it to load.
   void PlayOneShot(Entity emitter, AssetId clip, float volume = 1.0f, float pitch = 1.0f);
   // Fades out every voice the emitter is playing.
   void Stop(Entity emitter);
   // Whether the emitter has a voice playing, or asked for and not yet started.
   bool IsPlaying(Entity emitter) const;

   // The project's volume for each bus. Takes effect at once, as do the functions below.
   void SetMix(const AudioMix& mix);
   // The game's volume for a bus, 1 until it is set. A volume that is negative or not finite is
   // taken as 0.
   void SetBusVolume(AudioBus bus, float volume);
   float GetBusVolume(AudioBus bus) const;
   // Silences a bus, keeping its volume for when it is heard again.
   void SetBusMuted(AudioBus bus, bool isMuted);
   bool IsBusMuted(AudioBus bus) const;
   // Puts every bus's game volume back to 1, unmuted.
   void ResetBuses();

   // The voices playing, as of the last Update, for tools.
   std::vector<AudioVoiceInfo> ListVoices() const;

   // See above. deltaTime is the frame's scaled time, which velocities are measured in, so that
   // slow motion does not change pitch. isRunning is whether the game is running (simulating, and
   // not paused); emitters start, and voices play, only while it is. While paused, voices hold
   // where they are.
   void Update(Scene& scene, const CameraSystem& cameras, float deltaTime, bool isRunning);

   // Stops every voice, forgets every request and lets go of the clips: what playing a scene
   // started is over. The buses keep their volumes (see above).
   void Clear();

   // The entity whose AudioListener hears the scene: the active camera's, if it has one, or else
   // the first found. Null if there is none.
   static Entity FindListener(const Scene& scene, const CameraSystem& cameras);

private:
   // A voice asked for: of the emitter's clip (clip null, from Play) or of another (PlayOneShot).
   struct PlayRequest {
      Entity emitter;
      AssetId clip;
      float volume = 1.0f;
      float pitch = 1.0f;
   };

   // A voice playing, and the factors it was started with, which scale its emitter's parameters.
   struct PlayingVoice {
      VoiceId id;
      float volume = 1.0f;
      float pitch = 1.0f;
      AssetId clip;
      AudioBus bus = AudioBus::Effects;
      bool isLooping = false;
      // Looping a version of its clip that has been recompiled since.
      bool isOutdated = false;
   };

   struct EmitterVoices {
      // In world space, as of the last Update. First, so that their alignment pads only the end.
      rtm::vector4f position;
      rtm::vector4f velocity;
      std::vector<PlayingVoice> voices;
      // The emitter's parameters as last sent to its voices (before each voice's own factors), to
      // send only changes.
      VoiceParameters parameters;
   };

   const AudioClipAsset* FindClip(AssetId id, bool& isFailed);
   void UpdateListener(const Scene& scene, const CameraSystem& cameras, float deltaTime);
   VoiceParameters ComputeParameters(const AudioEmitter& emitter, const EmitterVoices& state) const;
   static VoiceParameters ScaleParameters(VoiceParameters parameters, const PlayingVoice& voice);
   void StartPending(Scene& scene);
   // Starts the emitter's outdated loops again, if the new version of its clip has loaded.
   void RestartOutdatedLoops(Entity entity, const AudioEmitter& emitter, EmitterVoices& state);
   void StopAll();
   // Sends the buses' gains to the mixer, which ignores those that have not changed.
   void ApplyBuses();

   AssetManager& m_Assets;
   Mixer* m_Mixer = nullptr;
   std::unordered_map<AssetId, AssetHandle<AudioClipAsset>> m_Clips;
   std::unordered_map<Entity, EmitterVoices> m_Emitters;
   // Voices asked for, in the order asked.
   std::vector<PlayRequest> m_Pending;
   std::vector<VoiceId> m_Finished;
   // The listener as of the last Update: its entity (null for none), where it is and how fast it
   // is moving, and its volume.
   Entity m_ListenerEntity;
   SpatialListener m_Listener;
   float m_ListenerVolume = 1.0f;
   bool m_IsListenerWarned = false;
   bool m_IsPaused = false;

   struct BusState {
      float volume = 1.0f;
      bool isMuted = false;
   };
   AudioMix m_Mix;
   std::array<BusState, AudioBusCount> m_Buses;
};

}
