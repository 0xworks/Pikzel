#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Scene/Entity.h"

#include <unordered_map>
#include <vector>

namespace Pikzel {

class Scene;

// Plays a scene's AudioEmitters through a mixer: the bridge between the scene, on the game thread,
// and the mixer, whose voices play on the audio thread (see Audio/Mixer.h and docs/Audio.md).
//
// Each frame, once the world's transforms are final, Update
//
//  - collects the voices the mixer has finished, and forgets them;
//  - starts the voices asked for (Play, and emitters playing on start) whose clips have loaded;
//  - stops the voices of emitters that have gone, whether the entity was destroyed or the
//    component removed;
//  - sends each emitter's Volume and Pitch to its voices when they change;
//  - pauses or resumes every voice with the world.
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

   // Starts a new voice of the emitter's clip in the next Update, overlapping any it is already
   // playing. Does nothing for an entity with no AudioEmitter, or no clip, when that Update comes.
   void Play(Entity emitter);
   // Fades out every voice the emitter is playing.
   void Stop(Entity emitter);
   // Whether the emitter has a voice playing, or asked for and not yet started.
   bool IsPlaying(Entity emitter) const;

   // See above. isRunning is whether the game is running (simulating, and not paused); emitters
   // start, and voices play, only while it is. While paused, voices hold where they are.
   void Update(Scene& scene, bool isRunning);

   // Stops every voice, forgets every request and lets go of the clips: what playing a scene
   // started is over.
   void Clear();

private:
   struct EmitterVoices {
      std::vector<VoiceId> voices;
      // The last values sent to the voices, to send only changes.
      float volume = 1.0f;
      float pitch = 1.0f;
   };

   const AudioClipAsset* FindClip(AssetId id, bool& isFailed);
   void StartPending(Scene& scene);
   void StopAll();

   AssetManager& m_Assets;
   Mixer* m_Mixer = nullptr;
   std::unordered_map<AssetId, AssetHandle<AudioClipAsset>> m_Clips;
   std::unordered_map<Entity, EmitterVoices> m_Emitters;
   // Emitters asked to play, in the order asked, one entry per voice.
   std::vector<Entity> m_Pending;
   std::vector<VoiceId> m_Finished;
   bool m_IsPaused = false;
};

}
