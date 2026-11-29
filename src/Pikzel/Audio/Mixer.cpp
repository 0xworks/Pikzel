#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Audio/Spatialisation.h"
#include "Pikzel/Core/Log.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace Pikzel {

namespace {

constexpr float s_SampleScale = 1.0f / 32768.0f;
constexpr float s_FadeOutStep = 1.0f / (Mixer::FadeOutTime * static_cast<float>(Mixer::SampleRate));


float
ClampPitch(const float pitch) {
   return std::isfinite(pitch) ? std::clamp(pitch, Mixer::MinPitch, Mixer::MaxPitch) : 1.0f;
}


float
ClampGain(const float gain) {
   return std::isfinite(gain) ? std::max(gain, 0.0f) : 0.0f;
}


float
ClampPan(const float pan) {
   return std::isfinite(pan) ? std::clamp(pan, -1.0f, 1.0f) : 0.0f;
}

}


std::optional<VoiceId>
Mixer::StartVoice(VoiceSettings settings) {
   if (!settings.clip || settings.clip->GetFrameCount() == 0 || settings.clip->sampleRate == 0 || settings.clip->channelCount < 1 || settings.clip->channelCount > 2) {
      return std::nullopt;
   }
   const float gain = ClampGain(settings.gain);

   // With every voice playing, one must make way, or the new one is not played.
   uint32_t stolen = SlotCount;
   if (m_PlayingCount >= MaxVoices) {
      stolen = FindVoiceToSteal(settings.priority, gain);
      if (stolen == SlotCount) {
         return std::nullopt;
      }
   }
   const auto free = std::ranges::find(m_Slots, false, &Slot::isUsed);
   if (free == m_Slots.end()) {
      PKZL_CORE_LOG_WARN("Every voice slot is in use ({}), with voices still fading out, so a voice was not started", SlotCount);
      return std::nullopt;
   }
   const uint32_t slot = static_cast<uint32_t>(free - m_Slots.begin());
   const Command command{.type = CommandType::Start, .slot = slot, .clip = settings.clip.get(), .gain = gain, .pan = ClampPan(settings.pan), .pitch = ClampPitch(settings.pitch), .flag = settings.isLooping, .isSpatial = settings.isSpatial};
   if (!m_Commands.Push(command)) {
      PKZL_CORE_LOG_WARN("The mixer's command queue is full, so a voice was not started");
      return std::nullopt;
   }
   if (stolen != SlotCount) {
      Stop(stolen);
   }
   *free = {.clip = std::move(settings.clip), .generation = free->generation + 1, .priority = settings.priority, .gain = gain, .startOrder = m_StartCount++, .isUsed = true};
   ++m_PlayingCount;
   ++m_UsedCount;
   return VoiceId{.slot = slot, .generation = free->generation};
}


void
Mixer::StopVoice(const VoiceId voice) {
   if (IsCurrent(voice)) {
      Stop(voice.slot);
   }
}


void
Mixer::SetVoiceParameters(const VoiceId voice, const VoiceParameters& parameters) {
   if (IsCurrent(voice)) {
      const float gain = ClampGain(parameters.gain);
      if (m_Commands.Push({.type = CommandType::SetParameters, .slot = voice.slot, .gain = gain, .pan = ClampPan(parameters.pan), .pitch = ClampPitch(parameters.pitch)})) {
         m_Slots[voice.slot].gain = gain;
      }
   }
}


void
Mixer::SetVoicePaused(const VoiceId voice, const bool isPaused) {
   if (IsCurrent(voice)) {
      m_Commands.Push({.type = CommandType::SetPaused, .slot = voice.slot, .flag = isPaused});
   }
}


void
Mixer::CollectFinishedVoices(std::vector<VoiceId>& finished) {
   while (const std::optional<uint32_t> slot = m_Finished.Pop()) {
      Slot& state = m_Slots[*slot];
      assert(state.isUsed && "The audio thread finished a voice that was not playing");
      finished.push_back({.slot = *slot, .generation = state.generation});
      // The audio thread has let go of the clip: it reported the voice finished after its last
      // read of it.
      state.clip.reset();
      state.isUsed = false;
      if (!state.isStopping) {
         --m_PlayingCount;
      }
      state.isStopping = false;
      --m_UsedCount;
   }
}


bool
Mixer::IsPlaying(const VoiceId voice) const {
   return IsCurrent(voice);
}


uint32_t
Mixer::GetPlayingVoiceCount() const {
   return m_PlayingCount;
}


uint32_t
Mixer::GetUsedSlotCount() const {
   return m_UsedCount;
}


bool
Mixer::IsCurrent(const VoiceId voice) const {
   return voice.slot < SlotCount && m_Slots[voice.slot].isUsed && m_Slots[voice.slot].generation == voice.generation;
}


// The lowest-ranked voice playing: the lowest priority, then the quietest, then the oldest. The
// new voice takes its place if it ranks at least as high, so that among equals the newest sound
// is heard: the latest footstep, not the one before last.
uint32_t
Mixer::FindVoiceToSteal(const uint32_t priority, const float gain) const {
   uint32_t lowest = SlotCount;
   for (uint32_t slot = 0; slot < SlotCount; ++slot) {
      const Slot& candidate = m_Slots[slot];
      if (!candidate.isUsed || candidate.isStopping) {
         continue;
      }
      if (lowest == SlotCount) {
         lowest = slot;
         continue;
      }
      const Slot& current = m_Slots[lowest];
      if (candidate.priority != current.priority) {
         if (candidate.priority < current.priority) {
            lowest = slot;
         }
      } else if (candidate.gain != current.gain) {
         if (candidate.gain < current.gain) {
            lowest = slot;
         }
      } else if (candidate.startOrder < current.startOrder) {
         lowest = slot;
      }
   }
   if (lowest == SlotCount) {
      return SlotCount;
   }
   const Slot& victim = m_Slots[lowest];
   const bool isOutranked = priority > victim.priority || (priority == victim.priority && gain >= victim.gain);
   return isOutranked ? lowest : SlotCount;
}


bool
Mixer::Stop(const uint32_t slot) {
   Slot& state = m_Slots[slot];
   if (state.isStopping) {
      return true;
   }
   // A stop that does not fit is not retried: a full queue means far more commands than the game
   // sends in a frame, and the voice will still end when its clip does (or, looping, when the next
   // stop gets through).
   if (!m_Commands.Push({.type = CommandType::Stop, .slot = slot})) {
      return false;
   }
   state.isStopping = true;
   --m_PlayingCount;
   return true;
}


void
Mixer::Render(const std::span<float> output) {
   assert(output.size() % ChannelCount == 0 && "Render's output must be whole stereo frames");
   std::ranges::fill(output, 0.0f);

   // Commands are applied at the start of the block, so a block is the finest timing the game
   // has: about 10 ms at the usual device period, finer than a frame.
   while (const std::optional<Command> command = m_Commands.Pop()) {
      Apply(*command);
   }

   const uint32_t frameCount = static_cast<uint32_t>(output.size() / ChannelCount);
   for (Voice& voice : m_Voices) {
      if (!voice.isActive || voice.isPaused) {
         continue;
      }
      if (voice.IsVirtual()) {
         AdvanceVirtualVoice(voice, frameCount);
      } else {
         MixVoice(voice, output, frameCount);
      }
   }

   // Several loud voices can add up to more than full scale. Clamping keeps the output within
   // what the device accepts; a limiter on the master bus, which turns the whole mix down
   // smoothly instead, is the better fix once buses exist.
   for (float& sample : output) {
      sample = std::clamp(sample, -1.0f, 1.0f);
   }
}


void
Mixer::Apply(const Command& command) {
   Voice& voice = m_Voices[command.slot];
   switch (command.type) {
      case CommandType::Start: {
         const std::array<float, 2> panGains = ComputePanGains(command.pan);
         voice = {.clip = command.clip, .gain = command.gain, .targetGain = command.gain, .panGains = panGains, .targetPanGains = panGains, .pitch = command.pitch, .isActive = true, .isLooping = command.flag, .isSpatial = command.isSpatial};
         break;
      }
      case CommandType::Stop:
         // Commands for a voice that has already finished arrive after it ended, and are ignored:
         // its slot cannot have been reused yet, as the game thread has not collected its end.
         if (voice.isActive) {
            voice.isStopping = true;
            // A paused or virtual voice has nothing audible to fade, so it ends at once.
            if (voice.isPaused || voice.IsVirtual()) {
               voice.isActive = false;
               Finish(command.slot);
            }
         }
         break;
      case CommandType::SetParameters:
         voice.targetGain = command.gain;
         voice.targetPanGains = ComputePanGains(command.pan);
         voice.pitch = command.pitch;
         break;
      case CommandType::SetPaused:
         voice.isPaused = command.flag;
         break;
   }
}


void
Mixer::MixVoice(Voice& voice, const std::span<float> output, const uint32_t frameCount) {
   const AudioClip& clip = *voice.clip;
   const uint64_t clipFrameCount = clip.GetFrameCount();
   const bool isStereo = clip.channelCount == 2;
   // How far through the clip one output frame moves: the pitch, and the conversion from the
   // clip's rate to the mixer's, which is 1 for a compiled clip.
   const double step = static_cast<double>(voice.pitch) * clip.sampleRate / SampleRate;
   // Gain and pan are ramped from where they were to where they are going, across the block.
   const float frames = static_cast<float>(frameCount);
   const float gainStep = (voice.targetGain - voice.gain) / frames;
   const float leftStep = (voice.targetPanGains[0] - voice.panGains[0]) / frames;
   const float rightStep = (voice.targetPanGains[1] - voice.panGains[1]) / frames;

   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      if (voice.position >= static_cast<double>(clipFrameCount)) {
         if (!voice.isLooping) {
            voice.isActive = false;
            break;
         }
         voice.position = std::fmod(voice.position, static_cast<double>(clipFrameCount));
      }

      // The two frames around the position, and how far between them it is. Past the last frame
      // a looping clip continues into its first; one that does not loop holds its last.
      const uint64_t index = static_cast<uint64_t>(voice.position);
      const float fraction = static_cast<float>(voice.position - static_cast<double>(index));
      const uint64_t next = index + 1 < clipFrameCount ? index + 1 : (voice.isLooping ? 0 : index);

      float left = 0.0f;
      float right = 0.0f;
      if (isStereo) {
         left = std::lerp(static_cast<float>(clip.samples[index * 2]), static_cast<float>(clip.samples[next * 2]), fraction);
         right = std::lerp(static_cast<float>(clip.samples[index * 2 + 1]), static_cast<float>(clip.samples[next * 2 + 1]), fraction);
         // A point in space has no width: a spatial voice plays the average of the channels.
         if (voice.isSpatial) {
            left = (left + right) * 0.5f;
            right = left;
         }
      } else {
         left = std::lerp(static_cast<float>(clip.samples[index]), static_cast<float>(clip.samples[next]), fraction);
         right = left;
      }

      const float t = static_cast<float>(frame);
      const float gain = (voice.gain + gainStep * t) * voice.fade * s_SampleScale;
      output[frame * 2] += left * gain * (voice.panGains[0] + leftStep * t);
      output[frame * 2 + 1] += right * gain * (voice.panGains[1] + rightStep * t);

      voice.position += step;
      if (voice.isStopping) {
         voice.fade -= s_FadeOutStep;
         if (voice.fade <= 0.0f) {
            voice.isActive = false;
            break;
         }
      }
   }
   voice.gain = voice.targetGain;
   voice.panGains = voice.targetPanGains;

   if (!voice.isActive) {
      Finish(static_cast<uint32_t>(&voice - m_Voices.data()));
   }
}


// A virtual voice moves through its clip as if it were playing, without reading it: a block's
// worth of frames in one step. One that does not loop ends where it would have ended.
void
Mixer::AdvanceVirtualVoice(Voice& voice, const uint32_t frameCount) {
   const AudioClip& clip = *voice.clip;
   const double clipFrameCount = static_cast<double>(clip.GetFrameCount());
   const double step = static_cast<double>(voice.pitch) * clip.sampleRate / SampleRate;
   voice.position += step * frameCount;
   voice.panGains = voice.targetPanGains;
   if (voice.position >= clipFrameCount) {
      if (voice.isLooping) {
         voice.position = std::fmod(voice.position, clipFrameCount);
      } else {
         voice.isActive = false;
         Finish(static_cast<uint32_t>(&voice - m_Voices.data()));
      }
   }
}


void
Mixer::Finish(const uint32_t slot) {
   m_Voices[slot].clip = nullptr;
   const bool isPushed = m_Finished.Push(slot);
   assert(isPushed && "The finished queue holds every slot, so cannot be full");
   (void)isPushed;
}

}
