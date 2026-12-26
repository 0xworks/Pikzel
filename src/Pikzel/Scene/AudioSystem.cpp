#include "Pikzel/Scene/AudioSystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Scene/CameraSystem.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/AudioListener.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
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
      ApplyBuses();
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
AudioSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      m_Clips.erase(id);
   }
   for (auto& [entity, state] : m_Emitters) {
      for (PlayingVoice& voice : state.voices) {
         voice.isOutdated |= voice.isLooping && std::ranges::contains(ids, voice.clip);
      }
   }
}


void
AudioSystem::Play(const Entity emitter) {
   if (m_Mixer != nullptr) {
      m_Pending.push_back({.emitter = emitter});
   }
}


void
AudioSystem::PlayOneShot(const Entity emitter, const AssetId clip, const float volume, const float pitch) {
   if (m_Mixer != nullptr && !clip.IsNull()) {
      m_Pending.push_back({.emitter = emitter, .clip = clip, .volume = volume, .pitch = pitch});
   }
}


void
AudioSystem::Stop(const Entity emitter) {
   std::erase_if(m_Pending, [emitter](const PlayRequest& request) {
      return request.emitter == emitter;
   });
   if (const auto found = m_Emitters.find(emitter); found != m_Emitters.end() && m_Mixer != nullptr) {
      for (PlayingVoice& voice : found->second.voices) {
         m_Mixer->StopVoice(voice.id);
         // Still listed while it fades out, when it must not be started again.
         voice.isOutdated = false;
         voice.isLooping = false;
      }
   }
}


bool
AudioSystem::IsPlaying(const Entity emitter) const {
   if (std::ranges::contains(m_Pending, emitter, &PlayRequest::emitter)) {
      return true;
   }
   const auto found = m_Emitters.find(emitter);
   return found != m_Emitters.end() && !found->second.voices.empty();
}


void
AudioSystem::SetMix(const AudioMix& mix) {
   m_Mix = mix;
   ApplyBuses();
}


void
AudioSystem::SetBusVolume(const AudioBus bus, const float volume) {
   m_Buses[GetBusIndex(bus)].volume = std::isfinite(volume) ? std::max(volume, 0.0f) : 0.0f;
   ApplyBuses();
}


float
AudioSystem::GetBusVolume(const AudioBus bus) const {
   return m_Buses[GetBusIndex(bus)].volume;
}


void
AudioSystem::SetBusMuted(const AudioBus bus, const bool isMuted) {
   m_Buses[GetBusIndex(bus)].isMuted = isMuted;
   ApplyBuses();
}


bool
AudioSystem::IsBusMuted(const AudioBus bus) const {
   return m_Buses[GetBusIndex(bus)].isMuted;
}


void
AudioSystem::ResetBuses() {
   m_Buses = {};
   ApplyBuses();
}


void
AudioSystem::ApplyBuses() {
   if (m_Mixer == nullptr) {
      return;
   }
   for (std::size_t index = 0; index < AudioBusCount; ++index) {
      const BusState& bus = m_Buses[index];
      m_Mixer->SetBusGain(static_cast<AudioBus>(index), bus.isMuted ? 0.0f : m_Mix.volumes[index] * bus.volume);
   }
}


std::vector<AudioVoiceInfo>
AudioSystem::ListVoices() const {
   std::vector<AudioVoiceInfo> voices;
   if (m_Mixer != nullptr) {
      for (const auto& [entity, state] : m_Emitters) {
         for (const PlayingVoice& voice : state.voices) {
            const float gain = ScaleParameters(state.parameters, voice).gain;
            voices.push_back({.emitter = entity, .clip = voice.clip, .bus = voice.bus, .gain = gain, .isVirtual = m_Mixer->IsInaudible(voice.bus, gain)});
         }
      }
   }
   return voices;
}


void
AudioSystem::Update(Scene& scene, const CameraSystem& cameras, const float deltaTime, const bool isRunning) {
   PKZL_PROFILE_SCOPE("AudioSystem::Update");
   if (m_Mixer == nullptr) {
      m_Pending.clear();
      return;
   }

   // Sent when they change, and again here in case the mixer's queue was full.
   ApplyBuses();

   // Voices the mixer has finished are no longer the emitters' to stop or change.
   m_Finished.clear();
   m_Mixer->CollectFinishedVoices(m_Finished);
   for (auto& [entity, state] : m_Emitters) {
      std::erase_if(state.voices, [this](const PlayingVoice& voice) {
         return std::ranges::contains(m_Finished, voice.id);
      });
   }

   UpdateListener(scene, cameras, deltaTime);

   if (isRunning) {
      // An emitter that has not started yet starts now: when play starts for those in the scene,
      // or in the frame it first appears for one added while playing.
      scene.Each<AudioEmitter>([this](const Entity entity, AudioEmitter& emitter) {
         if (!emitter.IsStarted) {
            emitter.IsStarted = true;
            if (emitter.IsPlayingOnStart) {
               m_Pending.push_back({.emitter = entity});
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
         for (const PlayingVoice& voice : state.voices) {
            m_Mixer->StopVoice(voice.id);
         }
         state.voices.clear();
      } else {
         const rtm::vector4f position = scene.Get<WorldTransform>(entity).Matrix.w_axis;
         state.velocity = EstimateVelocity(state.velocity, state.position, position, deltaTime);
         state.position = position;
         if (const VoiceParameters parameters = ComputeParameters(*emitter, state); parameters != state.parameters) {
            state.parameters = parameters;
            for (const PlayingVoice& voice : state.voices) {
               m_Mixer->SetVoiceParameters(voice.id, ScaleParameters(parameters, voice));
            }
         }
         if (isRunning) {
            RestartOutdatedLoops(entity, *emitter, state);
         }
      }
      // Stopped voices finish within a block or two; the entry goes once they have.
      it = state.voices.empty() ? m_Emitters.erase(it) : std::next(it);
   }

   // Paused, voices hold where they are, to carry on when the game resumes, all but the interface's.
   if (const bool isPaused = !isRunning; isPaused != m_IsPaused) {
      m_IsPaused = isPaused;
      for (const auto& [entity, state] : m_Emitters) {
         for (const PlayingVoice& voice : state.voices) {
            if (voice.bus != AudioBus::Interface) {
               m_Mixer->SetVoicePaused(voice.id, isPaused);
            }
         }
      }
   }
}


void
AudioSystem::Clear() {
   StopAll();
   m_Pending.clear();
   m_IsPaused = false;
   m_ListenerEntity = {};
   m_Listener = {};
   m_ListenerVolume = 1.0f;
   m_IsListenerWarned = false;
   // Let go of the clips too, so that the next play loads them afresh, picking up any compiled
   // again since (the editor recompiles sources as they change).
   ReleaseAssets();
}


Entity
AudioSystem::FindListener(const Scene& scene, const CameraSystem& cameras) {
   if (const Entity camera = cameras.GetActiveCamera(scene); !camera.IsNull() && scene.Has<AudioListener>(camera)) {
      return camera;
   }
   Entity first;
   scene.Each<const AudioListener>([&](const Entity entity, const AudioListener&) {
      if (first.IsNull()) {
         first = entity;
      }
   });
   return first;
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
AudioSystem::UpdateListener(const Scene& scene, const CameraSystem& cameras, const float deltaTime) {
   const Entity entity = FindListener(scene, cameras);
   if (entity.IsNull()) {
      m_ListenerEntity = {};
      m_Listener = {};
      m_ListenerVolume = 1.0f;
      return;
   }
   const rtm::matrix3x4f& transform = scene.Get<WorldTransform>(entity).Matrix;
   // A listener that has just become the listener has no previous position to measure from, and
   // starts out still: switching cameras is a cut, not a movement.
   m_Listener.velocity = entity == m_ListenerEntity ? EstimateVelocity(m_Listener.velocity, m_Listener.transform.w_axis, transform.w_axis, deltaTime) : rtm::vector_zero();
   m_Listener.transform = transform;
   m_ListenerEntity = entity;
   m_ListenerVolume = scene.Get<AudioListener>(entity).Volume;
}


VoiceParameters
AudioSystem::ComputeParameters(const AudioEmitter& emitter, const EmitterVoices& state) const {
   VoiceParameters parameters{.gain = emitter.Volume * m_ListenerVolume, .pitch = emitter.Pitch};
   if (emitter.IsSpatial) {
      const Spatialisation spatial = Spatialise(m_Listener, {.position = state.position, .velocity = state.velocity, .minDistance = emitter.MinDistance, .maxDistance = emitter.MaxDistance, .dopplerFactor = emitter.DopplerFactor});
      parameters.gain *= spatial.attenuation;
      parameters.pan = spatial.pan;
      parameters.pitch *= spatial.pitch;
   }
   return parameters;
}


VoiceParameters
AudioSystem::ScaleParameters(VoiceParameters parameters, const PlayingVoice& voice) {
   parameters.gain *= voice.volume;
   parameters.pitch *= voice.pitch;
   return parameters;
}


void
AudioSystem::StartPending(Scene& scene) {
   // Requests whose clips are still loading stay for a later frame, in order.
   std::erase_if(m_Pending, [&](const PlayRequest& request) {
      const Entity entity = request.emitter;
      const AudioEmitter* emitter = scene.IsValid(entity) ? scene.TryGet<AudioEmitter>(entity) : nullptr;
      if (emitter == nullptr) {
         return true;
      }
      // A one-shot plays its own clip, once; Play plays the emitter's, as the emitter says.
      const bool isOneShot = !request.clip.IsNull();
      const AssetId clipId = isOneShot ? request.clip : emitter->Clip;
      if (clipId.IsNull()) {
         return true;
      }
      bool isFailed = false;
      const AudioClipAsset* clip = FindClip(clipId, isFailed);
      if (clip == nullptr) {
         // Loading, or failed to load, which the asset manager has already reported.
         return isFailed;
      }

      // The mixer keeps the clip alive while the voice plays. A copy of the handle owns it, and the
      // shared_ptr points at the clip inside the asset (shared_ptr's aliasing constructor), so the
      // mixer holds the asset without knowing about assets.
      const auto owner = std::make_shared<const AssetHandle<AudioClipAsset>>(m_Clips.at(clipId));
      std::shared_ptr<const AudioClip> samples(owner, &clip->clip);

      // An emitter starting its first voice starts out still, as it has no previous position to
      // measure a velocity from. The voice starts with the emitter's parameters as they are now,
      // so that a distant sound does not begin at full volume and ramp down.
      const auto [found, isNew] = m_Emitters.try_emplace(entity);
      EmitterVoices& state = found->second;
      if (isNew) {
         state.position = scene.Get<WorldTransform>(entity).Matrix.w_axis;
         state.velocity = rtm::vector_zero();
         state.parameters = ComputeParameters(*emitter, state);
      }
      if (emitter->IsSpatial && m_ListenerEntity.IsNull() && !m_IsListenerWarned) {
         PKZL_CORE_LOG_WARN("The scene has no AudioListener, so spatial sounds are heard from its origin. Add one to the camera's entity.");
         m_IsListenerWarned = true;
      }
      const PlayingVoice playing{.volume = request.volume, .pitch = request.pitch};
      const VoiceParameters parameters = ScaleParameters(state.parameters, playing);
      const std::optional<VoiceId> voice = m_Mixer->StartVoice({.clip = std::move(samples), .gain = parameters.gain, .pan = parameters.pan, .pitch = parameters.pitch, .priority = emitter->Priority, .isLooping = !isOneShot && emitter->IsLooping, .isSpatial = emitter->IsSpatial, .bus = emitter->Bus});
      if (!voice) {
         // Outranked by every voice playing (see "Stealing" in Mixer.h): with too many sounds, the
         // least important are not heard, which is the point, so this is not worth a warning.
         if (state.voices.empty()) {
            m_Emitters.erase(found);
         }
         return true;
      }
      state.voices.push_back({.id = *voice, .volume = request.volume, .pitch = request.pitch, .clip = clipId, .bus = emitter->Bus, .isLooping = !isOneShot && emitter->IsLooping});
      return true;
   });
}


// The old version plays until the new one has loaded, so that there is no gap, and goes on playing if
// the new one fails to load. Nothing is started for an emitter given another clip since, as Play
// would start that one.
void
AudioSystem::RestartOutdatedLoops(const Entity entity, const AudioEmitter& emitter, EmitterVoices& state) {
   for (PlayingVoice& voice : state.voices) {
      if (!voice.isOutdated) {
         continue;
      }
      if (emitter.Clip != voice.clip) {
         voice.isOutdated = false;
         continue;
      }
      bool isFailed = false;
      if (FindClip(voice.clip, isFailed) != nullptr) {
         m_Mixer->StopVoice(voice.id);
         m_Pending.push_back({.emitter = entity});
         voice.isOutdated = false;
         voice.isLooping = false;
      } else if (isFailed) {
         voice.isOutdated = false;
      }
   }
}


void
AudioSystem::StopAll() {
   if (m_Mixer != nullptr) {
      for (const auto& [entity, state] : m_Emitters) {
         for (const PlayingVoice& voice : state.voices) {
            m_Mixer->StopVoice(voice.id);
         }
      }
   }
   m_Emitters.clear();
}

}
