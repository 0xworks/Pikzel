#include "Pikzel/Scene/AudioSystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Scene.h"

#include <algorithm>
#include <memory>

namespace Pikzel {

AudioSystem::AudioSystem(AssetManager& assets)
: m_Assets(assets) {}


AudioSystem::~AudioSystem() {
   StopAll();
}


void
AudioSystem::SetMixer(Mixer* mixer) {
   if (mixer != m_Mixer) {
      StopAll();
      m_Mixer = mixer;
   }
}


Mixer*
AudioSystem::GetMixer() const {
   return m_Mixer;
}


void
AudioSystem::LoadAssets(const Scene& scene) {
   scene.Each<const AudioEmitter>([this](Entity, const AudioEmitter& emitter) {
      if (!emitter.Clip.IsNull() && !m_Clips.contains(emitter.Clip)) {
         m_Clips.emplace(emitter.Clip, m_Assets.Load<AudioClipAsset>(emitter.Clip));
      }
   });
}


void
AudioSystem::ReleaseAssets() {
   m_Clips.clear();
}


void
AudioSystem::Play(const Entity emitter) {
   if (m_Mixer != nullptr) {
      m_Pending.push_back(emitter);
   }
}


void
AudioSystem::Stop(const Entity emitter) {
   std::erase(m_Pending, emitter);
   if (const auto found = m_Emitters.find(emitter); found != m_Emitters.end() && m_Mixer != nullptr) {
      for (const VoiceId voice : found->second.voices) {
         m_Mixer->StopVoice(voice);
      }
   }
}


bool
AudioSystem::IsPlaying(const Entity emitter) const {
   if (std::ranges::contains(m_Pending, emitter)) {
      return true;
   }
   const auto found = m_Emitters.find(emitter);
   return found != m_Emitters.end() && !found->second.voices.empty();
}


void
AudioSystem::Update(Scene& scene, const bool isRunning) {
   PKZL_PROFILE_SCOPE("AudioSystem::Update");
   if (m_Mixer == nullptr) {
      m_Pending.clear();
      return;
   }

   // Voices the mixer has finished are no longer the emitters' to stop or change.
   m_Finished.clear();
   m_Mixer->CollectFinishedVoices(m_Finished);
   for (auto& [entity, state] : m_Emitters) {
      std::erase_if(state.voices, [this](const VoiceId voice) {
         return std::ranges::contains(m_Finished, voice);
      });
   }

   if (isRunning) {
      // An emitter that has not started yet starts now: when play starts for those in the scene,
      // or in the frame it first appears for one added while playing.
      scene.Each<AudioEmitter>([this](const Entity entity, AudioEmitter& emitter) {
         if (!emitter.IsStarted) {
            emitter.IsStarted = true;
            if (emitter.IsPlayingOnStart) {
               m_Pending.push_back(entity);
            }
         }
      });
      StartPending(scene);
   }

   // Follow the emitters: stop the voices of those that have gone, and send changes to the rest.
   for (auto it = m_Emitters.begin(); it != m_Emitters.end();) {
      auto& [entity, state] = *it;
      const AudioEmitter* emitter = scene.IsValid(entity) ? scene.TryGet<AudioEmitter>(entity) : nullptr;
      if (emitter == nullptr) {
         for (const VoiceId voice : state.voices) {
            m_Mixer->StopVoice(voice);
         }
         state.voices.clear();
      } else if (emitter->Volume != state.volume || emitter->Pitch != state.pitch) {
         state.volume = emitter->Volume;
         state.pitch = emitter->Pitch;
         for (const VoiceId voice : state.voices) {
            m_Mixer->SetVoiceParameters(voice, state.volume, state.pitch);
         }
      }
      // Stopped voices finish within a block or two; the entry goes once they have.
      it = state.voices.empty() ? m_Emitters.erase(it) : std::next(it);
   }

   // Paused, voices hold where they are, to carry on when the game resumes.
   if (const bool isPaused = !isRunning; isPaused != m_IsPaused) {
      m_IsPaused = isPaused;
      for (const auto& [entity, state] : m_Emitters) {
         for (const VoiceId voice : state.voices) {
            m_Mixer->SetVoicePaused(voice, isPaused);
         }
      }
   }
}


void
AudioSystem::Clear() {
   StopAll();
   m_Pending.clear();
   m_IsPaused = false;
   // Let go of the clips too, so that the next play loads them afresh, picking up any compiled
   // again since (the editor recompiles sources as they change).
   ReleaseAssets();
}


const AudioClipAsset*
AudioSystem::FindClip(const AssetId id, bool& isFailed) {
   auto found = m_Clips.find(id);
   if (found == m_Clips.end()) {
      found = m_Clips.emplace(id, m_Assets.Load<AudioClipAsset>(id)).first;
   }
   isFailed = found->second.IsFailed();
   return found->second.Get();
}


void
AudioSystem::StartPending(Scene& scene) {
   // Requests whose clips are still loading stay for a later frame, in order.
   std::erase_if(m_Pending, [&](const Entity entity) {
      const AudioEmitter* emitter = scene.IsValid(entity) ? scene.TryGet<AudioEmitter>(entity) : nullptr;
      if (emitter == nullptr || emitter->Clip.IsNull()) {
         return true;
      }
      bool isFailed = false;
      const AudioClipAsset* clip = FindClip(emitter->Clip, isFailed);
      if (clip == nullptr) {
         // Loading, or failed to load, which the asset manager has already reported.
         return isFailed;
      }

      // The mixer keeps the clip alive while the voice plays. A copy of the handle owns it, and the
      // shared_ptr points at the clip inside the asset (shared_ptr's aliasing constructor), so the
      // mixer holds the asset without knowing about assets.
      const auto owner = std::make_shared<const AssetHandle<AudioClipAsset>>(m_Clips.at(emitter->Clip));
      std::shared_ptr<const AudioClip> samples(owner, &clip->clip);
      const std::optional<VoiceId> voice = m_Mixer->StartVoice({.clip = std::move(samples), .gain = emitter->Volume, .pitch = emitter->Pitch, .isLooping = emitter->IsLooping});
      if (!voice) {
         PKZL_CORE_LOG_WARN("Every voice is in use ({}), so '{}' was not played", Mixer::MaxVoices, clip->name);
         return true;
      }
      EmitterVoices& state = m_Emitters[entity];
      if (state.voices.empty()) {
         state.volume = emitter->Volume;
         state.pitch = emitter->Pitch;
      }
      state.voices.push_back(*voice);
      return true;
   });
}


void
AudioSystem::StopAll() {
   if (m_Mixer != nullptr) {
      for (const auto& [entity, state] : m_Emitters) {
         for (const VoiceId voice : state.voices) {
            m_Mixer->StopVoice(voice);
         }
      }
   }
   m_Emitters.clear();
}

}
