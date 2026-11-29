#pragma once

#include "Pikzel/Audio/AudioClip.h"
#include "Pikzel/Audio/SpscQueue.h"

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// The mixer: plays voices and adds them together into the buffer the audio device sends to the
// speakers.
//
// It is used from two threads, and every function says which:
//
//  - The game thread starts and stops voices and changes their parameters. These calls never
//    touch a voice's playing state; they put a command in a queue.
//  - The audio thread, the one the platform calls when it wants more samples (see AudioDevice.h),
//    calls Render. Render takes the commands, mixes every playing voice into the buffer, and
//    reports the voices that finished through a second queue.
//
// The two queues (see SpscQueue.h) are the only state the threads share, so neither ever waits
// for the other. Everything else belongs to one side: the game thread decides which voice slots
// are free, and the audio thread owns the voices' positions and gains. Render does no allocation,
// takes no locks and does no I/O, as anything that can wait can make a buffer late, which is
// heard as a click (see "The audio thread" in docs/Audio.md).
//
// The mixer knows nothing of devices: Render fills whatever buffer it is given. The device calls
// it, and tests call it directly, block by block, and check the samples.
//
// Voices and their clips
// ----------------------
// A voice is one playing clip, with its own position, gain and pitch. There is a fixed pool of
// them, MaxVoices, allocated with the mixer, so starting a voice allocates nothing on the audio
// thread. When every voice is in use, StartVoice fails; choosing a voice to give up instead
// ("stealing") comes with spatial audio, which says which voices matter least.
//
// A voice reads its clip's samples on the audio thread, which must never be the one to free
// them. So the mixer holds the clip's shared_ptr on the game thread for as long as the voice
// plays, and lets it go only once the audio thread has reported the voice finished (in
// CollectFinishedVoices). The audio thread sees only a plain pointer.
//
// Parameters
// ----------
// A gain change arrives at the start of a Render, but jumping straight to it would put a step in
// the waveform, heard as a click ("zipper noise"). So the gain moves linearly from its old value
// to its new one across the block. Stopping a voice fades it out over FadeOutTime, for the same
// reason, rather than cutting it off mid-waveform.
//
// Pitch is a playback rate: 2 plays twice as fast and an octave up. The voice's position then
// falls between the clip's samples, and the sample is interpolated linearly between its two
// neighbours. Linear interpolation is the simplest resampler that does not crackle; it dulls
// high frequencies slightly when pitched down and lets a little aliasing through when pitched up,
// which is acceptable for the small pitch changes games mostly use. miniaudio's resampler, with
// a low-pass filter, is the upgrade if that ever is not.
//
// Output is 32-bit float stereo at SampleRate. A mono clip plays equally in both channels.
namespace Pikzel {

// A voice, as the game thread refers to it. The generation tells apart successive voices that
// use the same slot, so that an id kept after its voice finished does not affect the next voice
// in the slot.
struct VoiceId {
   uint32_t slot = std::numeric_limits<uint32_t>::max();
   uint32_t generation = 0;

   bool IsValid() const {
      return slot != std::numeric_limits<uint32_t>::max();
   }
   bool operator==(const VoiceId&) const = default;
};

struct VoiceSettings {
   // At the mixer's rate, or any other: the mixer converts. Held until the voice finishes.
   std::shared_ptr<const AudioClip> clip;
   // A linear factor: 1 plays the clip as recorded, 0.5 about 6 dB quieter.
   float gain = 1.0f;
   // A rate multiplier: 2 is twice as fast and an octave up.
   float pitch = 1.0f;
   bool isLooping = false;
};

class Mixer {
public:
   static constexpr uint32_t SampleRate = 48000;
   static constexpr uint32_t ChannelCount = 2;
   static constexpr uint32_t MaxVoices = 64;
   // How long a stopped voice takes to fade out, in seconds.
   static constexpr float FadeOutTime = 0.01f;
   // The highest pitch a voice can play at. A rate above this would skip so many samples per
   // frame that the result is mostly aliasing.
   static constexpr float MaxPitch = 8.0f;
   // The lowest. A rate near zero would hold one sample, a constant offset rather than a sound.
   static constexpr float MinPitch = 1.0f / MaxPitch;

   Mixer() = default;

   // The device must be stopped first: destroying the mixer frees the clips its voices hold.
   ~Mixer() = default;

   Mixer(const Mixer&) = delete;
   Mixer& operator=(const Mixer&) = delete;

   // --- Game thread ---

   // Starts a voice playing a clip from its beginning. Empty if every voice is in use, if the
   // command queue is full, or if the clip is empty.
   std::optional<VoiceId> StartVoice(VoiceSettings settings);
   // Fades the voice out over FadeOutTime, and then it finishes. Does nothing for a voice that has
   // already finished.
   void StopVoice(VoiceId voice);
   // Changes a playing voice's gain (ramped across the next block) and pitch. Clamped to
   // [MinPitch, MaxPitch] and to a gain of at least 0.
   void SetVoiceParameters(VoiceId voice, float gain, float pitch);
   // Holds a voice where it is, silent, or carries it on from there.
   void SetVoicePaused(VoiceId voice, bool isPaused);

   // Appends the voices that have finished since the last call (played to their end, or stopped),
   // and lets go of their clips. Their ids are no longer playing, and their slots are free for new
   // voices. Call it regularly, such as once a frame: a slot stays in use until its voice's end
   // has been collected.
   void CollectFinishedVoices(std::vector<VoiceId>& finished);

   // Whether the voice is playing, as far as the game thread knows: true from StartVoice until its
   // end is collected.
   bool IsPlaying(VoiceId voice) const;
   uint32_t GetPlayingVoiceCount() const;

   // --- Audio thread ---

   // Mixes every playing voice into output, which it overwrites: interleaved stereo frames, so
   // output.size() must be a multiple of ChannelCount.
   void Render(std::span<float> output);

private:
   enum class CommandType : uint8_t {
      Start,
      Stop,
      SetParameters,
      SetPaused,
   };

   struct Command {
      CommandType type = CommandType::Start;
      uint32_t slot = 0;
      const AudioClip* clip = nullptr;
      float gain = 1.0f;
      float pitch = 1.0f;
      bool flag = false; // isLooping for Start, isPaused for SetPaused
   };

   // A voice's playing state, owned by the audio thread.
   struct Voice {
      const AudioClip* clip = nullptr;
      // In the clip's frames, with the fraction between two frames, as pitch makes the position
      // fall between them. A double keeps sub-sample precision for hours of playback.
      double position = 0.0;
      float gain = 1.0f;
      float targetGain = 1.0f;
      float pitch = 1.0f;
      // 1 while playing, falling to 0 as a stopped voice fades out.
      float fade = 1.0f;
      bool isActive = false;
      bool isLooping = false;
      bool isPaused = false;
      bool isStopping = false;
   };

   // A voice's slot, as the game thread sees it.
   struct Slot {
      std::shared_ptr<const AudioClip> clip;
      uint32_t generation = 0;
      bool isUsed = false;
   };

   bool IsCurrent(VoiceId voice) const;
   void Apply(const Command& command);
   void MixVoice(Voice& voice, std::span<float> output, uint32_t frameCount);
   void Finish(uint32_t slot);

   // Enough for every voice to be started, changed and stopped several times in one frame.
   SpscQueue<Command, 1024> m_Commands;
   // A slot is not reused until its end has been collected, so no more than MaxVoices ends can be
   // waiting, and the audio thread never finds this full.
   SpscQueue<uint32_t, MaxVoices> m_Finished;

   // Game thread.
   std::array<Slot, MaxVoices> m_Slots;
   uint32_t m_PlayingCount = 0;

   // Audio thread.
   std::array<Voice, MaxVoices> m_Voices;
};

}
