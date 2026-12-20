#pragma once

#include "Pikzel/Audio/AudioBus.h"
#include "Pikzel/Audio/AudioClip.h"
#include "Pikzel/Audio/SpscQueue.h"

#include <array>
#include <atomic>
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
// The two queues (see SpscQueue.h), and the buses' peak levels, which are atomics, are the only
// state the threads share, so neither ever waits for the other. Everything else belongs to one side: the game thread decides which voice slots
// are free, and the audio thread owns the voices' positions and gains. Render does no allocation,
// takes no locks and does no I/O, as anything that can wait can make a buffer late, which is
// heard as a click (see "The audio thread" in docs/Audio.md).
//
// The mixer knows nothing of devices: Render fills whatever buffer it is given. The device calls
// it, and tests call it directly, block by block, and check the samples. Nor does it know where
// sounds are: AudioSystem works out each spatial voice's gain, pan and pitch from the scene (see
// Spatialisation.h), and the mixer plays what it is given.
//
// Voices and their clips
// ----------------------
// A voice is one playing clip, with its own position, gain, pan and pitch. Voices live in a fixed
// pool of slots, allocated with the mixer, so starting a voice allocates nothing on the audio
// thread.
//
// A voice reads its clip's samples on the audio thread, which must never be the one to free
// them. So the mixer holds the clip's shared_ptr on the game thread for as long as the voice
// plays, and lets it go only once the audio thread has reported the voice finished (in
// CollectFinishedVoices). The audio thread sees only a plain pointer.
//
// Stealing
// --------
// No more than MaxVoices voices may play at once. Starting one more takes the place of the
// lowest-ranked voice playing (it is "stolen"): ranked by priority first, then by the gain it was
// last given, and among equals the oldest goes. A new voice that ranks below every voice playing
// is refused instead. A spatial voice's gain includes its distance attenuation, so a sound out of
// earshot is the first to go.
//
// A stolen voice fades out over FadeOutTime rather than stopping dead, and keeps its slot until
// its end has been collected, so there are more slots than voices (SlotCount): the spare ones are
// for voices fading out. Only if every slot is taken, by more voices stopped in one frame than
// there are spares, does StartVoice fail.
//
// Buses
// -----
// Each voice is mixed into the buffer of its bus (see AudioBus.h), and each bus's buffer is then
// scaled by the bus's gain and added to the Master's, which is the output. Scaling every voice by
// its bus's gain instead would sound the same without the buffers, but only a bus that exists as a
// signal can have its level measured, or (later) an effect such as reverb applied to it once
// rather than once per voice.
//
// A bus's gain also counts towards which of its voices are virtual and which are stolen, so a
// muted bus costs nothing to mix, and its voices make way for those that can be heard.
//
// The audio thread keeps the highest level each bus reaches, after its gain, until TakeBusPeaks
// asks for it: a meter drawn once a frame then misses no peak between frames.
//
// Virtual voices
// --------------
// A voice whose gain, with its bus's, is below InaudibleGain, as one beyond its maximum distance is,
// is not mixed:
// it is "virtual". Its position still moves on with time, so when it becomes audible again it
// carries on from where it would be, as if it had played all along, rather than from where it
// went silent. A virtual voice costs a few additions a block, so a scene can have many distant
// loops (a river, machinery, birds) and pay only for those within earshot.
//
// Parameters
// ----------
// A gain or pan change arrives at the start of a Render, but jumping straight to it would put a
// step in the waveform, heard as a click ("zipper noise"). So both move linearly from their old
// values to their new ones across the block, which also makes a sound moving past the listener
// sweep smoothly from one side to the other. Stopping a voice fades it out over FadeOutTime, for
// the same reason, rather than cutting it off mid-waveform. A bus's gain is ramped as a voice's is,
// except while nothing plays in the bus, when it has no waveform to step and takes its new gain at
// once: so a volume set before the first sound applies to all of that sound.
//
// Pan sets the left and right gains by an equal-power law (see ComputePanGains in
// Spatialisation.h), with the centre at unity, so an unpanned voice plays as recorded. A spatial
// voice plays its clip in mono, a stereo clip mixed down, as a sound from a point has no width; a
// voice that is not spatial plays a stereo clip's channels as they are, and pan balances them.
//
// Pitch is a playback rate: 2 plays twice as fast and an octave up. The voice's position then
// falls between the clip's samples, and the sample is interpolated linearly between its two
// neighbours. Linear interpolation is the simplest resampler that does not crackle; it dulls
// high frequencies slightly when pitched down and lets a little aliasing through when pitched up,
// which is acceptable for the small pitch changes games mostly use. miniaudio's resampler, with
// a low-pass filter, is the upgrade if that ever is not. Pitch is not ramped: a change of rate
// leaves the waveform continuous, so it cannot click.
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

// What can change while a voice plays.
struct VoiceParameters {
   // A linear factor: 1 plays the clip as recorded, 0.5 about 6 dB quieter.
   float gain = 1.0f;
   // -1 for hard left, 0 for centre, 1 for hard right.
   float pan = 0.0f;
   // A rate multiplier: 2 is twice as fast and an octave up.
   float pitch = 1.0f;

   bool operator==(const VoiceParameters&) const = default;
};

struct VoiceSettings {
   // At the mixer's rate, or any other: the mixer converts. Held until the voice finishes.
   std::shared_ptr<const AudioClip> clip;
   // As in VoiceParameters.
   float gain = 1.0f;
   float pan = 0.0f;
   float pitch = 1.0f;
   // Higher-priority voices are kept, and lower ones stolen, when too many play (see Stealing).
   uint32_t priority = 0;
   bool isLooping = false;
   // Played as a point in space: a stereo clip is mixed down to mono before it is panned.
   bool isSpatial = false;
   AudioBus bus = AudioBus::Effects;
};

class Mixer {
public:
   static constexpr uint32_t SampleRate = 48000;
   static constexpr uint32_t ChannelCount = 2;
   // The most voices that can play at once (see Stealing).
   static constexpr uint32_t MaxVoices = 64;
   // The pool: room for the playing voices, and as many again fading out.
   static constexpr uint32_t SlotCount = MaxVoices * 2;
   // Below this gain (-80 dB) a voice is virtual: inaudible, and not mixed.
   static constexpr float InaudibleGain = 1e-4f;
   // How long a stopped voice takes to fade out, in seconds.
   static constexpr float FadeOutTime = 0.01f;
   // The highest pitch a voice can play at. A rate above this would skip so many samples per
   // frame that the result is mostly aliasing.
   static constexpr float MaxPitch = 8.0f;
   // The lowest. A rate near zero would hold one sample, a constant offset rather than a sound.
   static constexpr float MinPitch = 1.0f / MaxPitch;
   // The most frames mixed at once: the size of the buses' buffers. Render mixes a longer buffer in
   // several blocks. Devices ask for less, usually 480 (10 ms).
   static constexpr uint32_t MaxBlockFrames = 1024;

   Mixer();

   // The device must be stopped first: destroying the mixer frees the clips its voices hold.
   ~Mixer() = default;

   Mixer(const Mixer&) = delete;
   Mixer& operator=(const Mixer&) = delete;

   // --- Game thread ---

   // Starts a voice playing a clip from its beginning, stealing the lowest-ranked voice if
   // MaxVoices are playing (see Stealing). Empty if the voice ranks below every voice playing, if
   // every slot is taken, if the command queue is full, or if the clip is empty.
   std::optional<VoiceId> StartVoice(VoiceSettings settings);
   // Fades the voice out over FadeOutTime, and then it finishes. Does nothing for a voice that has
   // already finished.
   void StopVoice(VoiceId voice);
   // Changes a playing voice's gain and pan (ramped across the next block) and pitch. Clamped to a
   // gain of at least 0, a pan within [-1, 1] and a pitch within [MinPitch, MaxPitch].
   void SetVoiceParameters(VoiceId voice, const VoiceParameters& parameters);
   // Holds a voice where it is, silent, or carries it on from there.
   void SetVoicePaused(VoiceId voice, bool isPaused);

   // Sets a bus's gain (ramped across the next block), clamped to at least 0. Does nothing if it
   // is the bus's gain already, so it may be called every frame.
   void SetBusGain(AudioBus bus, float gain);
   float GetBusGain(AudioBus bus) const;
   // Whether a voice of gain on the bus would be virtual, as the buses' gains are now.
   bool IsInaudible(AudioBus bus, float gain) const;
   // The highest levels the bus's left and right channels have reached since this was last called,
   // after its gain: 1 is full scale, above which the Master is clipped.
   std::array<float, ChannelCount> TakeBusPeaks(AudioBus bus);

   // Appends the voices that have finished since the last call (played to their end, stopped or
   // stolen), and lets go of their clips. Their ids are no longer playing, and their slots are free
   // for new voices. Call it regularly, such as once a frame: a slot stays in use until its
   // voice's end has been collected.
   void CollectFinishedVoices(std::vector<VoiceId>& finished);

   // Whether the voice is playing, as far as the game thread knows: true from StartVoice until its
   // end is collected, including while it fades out.
   bool IsPlaying(VoiceId voice) const;
   // The voices playing: started, and neither stopped nor stolen. At most MaxVoices.
   uint32_t GetPlayingVoiceCount() const;
   // The slots in use: the voices playing, and those fading out until their ends are collected.
   uint32_t GetUsedSlotCount() const;

   // --- Audio thread ---

   // Mixes every playing voice into output, which it overwrites: interleaved stereo frames, so
   // output.size() must be a multiple of ChannelCount. "Block" above means the whole of output, or
   // each MaxBlockFrames of one longer than that.
   void Render(std::span<float> output);

private:
   enum class CommandType : uint8_t {
      Start,
      Stop,
      SetParameters,
      SetPaused,
      SetBusGain,
   };

   struct Command {
      CommandType type = CommandType::Start;
      uint32_t slot = 0;
      const AudioClip* clip = nullptr;
      float gain = 1.0f;
      float pan = 0.0f;
      float pitch = 1.0f;
      bool flag = false; // isLooping for Start, isPaused for SetPaused
      bool isSpatial = false;
      AudioBus bus = AudioBus::Effects; // for Start and SetBusGain
   };

   // A voice's playing state, owned by the audio thread.
   struct Voice {
      const AudioClip* clip = nullptr;
      // In the clip's frames, with the fraction between two frames, as pitch makes the position
      // fall between them. A double keeps sub-sample precision for hours of playback.
      double position = 0.0;
      float gain = 1.0f;
      float targetGain = 1.0f;
      // The pan's left and right gains, and those they are ramping to.
      std::array<float, 2> panGains{1.0f, 1.0f};
      std::array<float, 2> targetPanGains{1.0f, 1.0f};
      float pitch = 1.0f;
      // 1 while playing, falling to 0 as a stopped voice fades out.
      float fade = 1.0f;
      bool isActive = false;
      bool isLooping = false;
      bool isSpatial = false;
      bool isPaused = false;
      bool isStopping = false;
      AudioBus bus = AudioBus::Effects;
   };

   // A bus's state on the audio thread.
   struct Bus {
      float gain = 1.0f;
      float targetGain = 1.0f;
      // Whether any voice was playing in it, heard or not, in the last block.
      bool hasVoices = false;
      // Interleaved frames, MaxBlockFrames of them. Allocated with the mixer, and empty for the
      // Master, which is mixed in Render's output.
      std::vector<float> buffer;
      // See TakeBusPeaks. Written by the audio thread, and reset to 0 by the game thread.
      std::array<std::atomic<float>, ChannelCount> peaks{};
   };

   // A voice's slot, as the game thread sees it.
   struct Slot {
      std::shared_ptr<const AudioClip> clip;
      uint32_t generation = 0;
      // What the voice is ranked by when one must be stolen: its priority, the gain it was last
      // given, and when it started.
      uint32_t priority = 0;
      float gain = 0.0f;
      uint64_t startOrder = 0;
      bool isUsed = false;
      // Stopped or stolen, and fading out: no longer counted as playing.
      bool isStopping = false;
      AudioBus bus = AudioBus::Effects;
   };

   bool IsCurrent(VoiceId voice) const;
   // The slot of the playing voice to steal for a new one of priority and gain (with its bus's), or
   // SlotCount if the new one ranks below them all.
   uint32_t FindVoiceToSteal(uint32_t priority, float gain) const;
   bool Stop(uint32_t slot);
   void Apply(const Command& command);
   // Whether the voice is too quiet to be heard throughout the coming block.
   bool IsVirtual(const Voice& voice) const;
   void RenderBlock(std::span<float> output);
   void MixVoice(Voice& voice, std::span<float> output, uint32_t frameCount);
   // Scales a bus's samples by its gain, ramping it, and records their peaks.
   static void ApplyBusGain(Bus& bus, std::span<float> samples);
   void AdvanceVirtualVoice(Voice& voice, uint32_t frameCount);
   void Finish(uint32_t slot);

   // Enough for every voice to be started, changed and stopped several times in one frame.
   SpscQueue<Command, 1024> m_Commands;
   // A slot is not reused until its end has been collected, so no more than SlotCount ends can be
   // waiting, and the audio thread never finds this full.
   SpscQueue<uint32_t, SlotCount> m_Finished;

   // Game thread.
   std::array<Slot, SlotCount> m_Slots;
   uint32_t m_PlayingCount = 0;
   uint32_t m_UsedCount = 0;
   uint64_t m_StartCount = 0;
   // As last sent to the audio thread.
   std::array<float, AudioBusCount> m_BusGains = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};

   // Audio thread.
   std::array<Voice, SlotCount> m_Voices;
   std::array<Bus, AudioBusCount> m_Buses;
};

}
