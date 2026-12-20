#include "Pikzel/Audio/AudioClip.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Audio/Spatialisation.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-4f;

// A mono clip of frameCount frames, every one value.
std::shared_ptr<const pk::AudioClip>
MakeConstantClip(const int16_t value, const uint32_t frameCount) {
   auto clip = std::make_shared<pk::AudioClip>();
   clip->sampleRate = pk::Mixer::SampleRate;
   clip->channelCount = 1;
   clip->samples.assign(frameCount, value);
   return clip;
}


// A mono clip whose frames count up from 0, so a sample's value says which frame it came from.
std::shared_ptr<const pk::AudioClip>
MakeRampClip(const uint32_t frameCount) {
   auto clip = std::make_shared<pk::AudioClip>();
   clip->channelCount = 1;
   for (uint32_t i = 0; i < frameCount; ++i) {
      clip->samples.push_back(static_cast<int16_t>(i));
   }
   return clip;
}


std::vector<float>
Render(pk::Mixer& mixer, const uint32_t frameCount) {
   std::vector<float> output(frameCount * pk::Mixer::ChannelCount);
   mixer.Render(output);
   return output;
}


std::vector<pk::VoiceId>
CollectFinished(pk::Mixer& mixer) {
   std::vector<pk::VoiceId> finished;
   mixer.CollectFinishedVoices(finished);
   return finished;
}

}


TEST_CASE("A clip plays as recorded, in both channels when mono", "[audio][mixer]") {
   pk::Mixer mixer;
   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(16384, 256)}));
   const std::vector<float> output = Render(mixer, 64);
   for (const float sample : output) {
      CHECK_THAT(sample, WithinAbs(0.5f, s_Tolerance));
   }
}


TEST_CASE("Stereo clips keep their channels apart", "[audio][mixer]") {
   auto clip = std::make_shared<pk::AudioClip>();
   clip->channelCount = 2;
   for (int i = 0; i < 32; ++i) {
      clip->samples.push_back(8192);   // left: 0.25
      clip->samples.push_back(-16384); // right: -0.5
   }
   pk::Mixer mixer;
   REQUIRE(mixer.StartVoice({.clip = clip}));
   const std::vector<float> output = Render(mixer, 16);
   for (std::size_t frame = 0; frame < 16; ++frame) {
      CHECK_THAT(output[frame * 2], WithinAbs(0.25f, s_Tolerance));
      CHECK_THAT(output[frame * 2 + 1], WithinAbs(-0.5f, s_Tolerance));
   }
}


TEST_CASE("Voices add up, and the sum is clamped to full scale", "[audio][mixer]") {
   pk::Mixer mixer;
   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(8192, 64)}));
   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(8192, 64)}));
   CHECK_THAT(Render(mixer, 8)[0], WithinAbs(0.5f, s_Tolerance));

   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(32767, 64)}));
   CHECK(Render(mixer, 8)[0] == 1.0f);
}


TEST_CASE("A voice that does not loop finishes at its end, and its slot is freed once collected", "[audio][mixer]") {
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeConstantClip(16384, 10)});
   REQUIRE(voice);
   CHECK(mixer.IsPlaying(*voice));
   CHECK(mixer.GetPlayingVoiceCount() == 1);

   const std::vector<float> output = Render(mixer, 16);
   CHECK_THAT(output[9 * 2], WithinAbs(0.5f, s_Tolerance));
   CHECK(output[10 * 2] == 0.0f);

   // Playing until its end is collected: the audio thread's report has not been read yet.
   CHECK(mixer.IsPlaying(*voice));
   CHECK(CollectFinished(mixer) == std::vector{*voice});
   CHECK_FALSE(mixer.IsPlaying(*voice));
   CHECK(mixer.GetPlayingVoiceCount() == 0);
   CHECK(CollectFinished(mixer).empty());
}


TEST_CASE("A looping voice wraps around without a gap", "[audio][mixer]") {
   pk::Mixer mixer;
   REQUIRE(mixer.StartVoice({.clip = MakeRampClip(5), .isLooping = true}));
   const std::vector<float> output = Render(mixer, 12);
   const float unit = 1.0f / 32768.0f;
   for (std::size_t frame = 0; frame < 12; ++frame) {
      CHECK_THAT(output[frame * 2], WithinAbs(static_cast<float>(frame % 5) * unit, 1e-7f));
   }
   CHECK(CollectFinished(mixer).empty());
}


TEST_CASE("Pitch changes the playback rate, interpolating between frames", "[audio][mixer]") {
   const float unit = 1.0f / 32768.0f;
   SECTION("Half speed lands between frames") {
      pk::Mixer mixer;
      REQUIRE(mixer.StartVoice({.clip = MakeRampClip(100), .pitch = 0.5f}));
      const std::vector<float> output = Render(mixer, 6);
      for (std::size_t frame = 0; frame < 6; ++frame) {
         CHECK_THAT(output[frame * 2], WithinAbs(static_cast<float>(frame) * 0.5f * unit, 1e-7f));
      }
   }
   SECTION("Double speed skips every other frame, and ends in half the time") {
      pk::Mixer mixer;
      const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeRampClip(10), .pitch = 2.0f});
      REQUIRE(voice);
      const std::vector<float> output = Render(mixer, 8);
      for (std::size_t frame = 0; frame < 5; ++frame) {
         CHECK_THAT(output[frame * 2], WithinAbs(static_cast<float>(frame * 2) * unit, 1e-7f));
      }
      CHECK(output[5 * 2] == 0.0f);
      CHECK(CollectFinished(mixer) == std::vector{*voice});
   }
   SECTION("A clip at another rate is converted to the mixer's") {
      auto clip = std::make_shared<pk::AudioClip>(*MakeRampClip(100));
      clip->sampleRate = pk::Mixer::SampleRate / 2;
      pk::Mixer mixer;
      REQUIRE(mixer.StartVoice({.clip = clip}));
      CHECK_THAT(Render(mixer, 4)[3 * 2], WithinAbs(1.5f * unit, 1e-7f));
   }
}


TEST_CASE("Gain changes are ramped across a block, never stepped", "[audio][mixer]") {
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeConstantClip(16384, 1000), .gain = 1.0f});
   REQUIRE(voice);
   Render(mixer, 10);

   mixer.SetVoiceParameters(*voice, {.gain = 0.0f});
   const std::vector<float> output = Render(mixer, 10);
   // From full gain towards none, a tenth of the way each frame.
   for (std::size_t frame = 0; frame < 10; ++frame) {
      CHECK_THAT(output[frame * 2], WithinAbs(0.5f * (1.0f - static_cast<float>(frame) / 10.0f), s_Tolerance));
   }
   // Then held at the new gain.
   CHECK_THAT(Render(mixer, 4)[0], WithinAbs(0.0f, s_Tolerance));
}


TEST_CASE("A stopped voice fades out, then finishes", "[audio][mixer]") {
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeConstantClip(16384, 48000), .isLooping = true});
   REQUIRE(voice);
   Render(mixer, 16);
   mixer.StopVoice(*voice);

   const uint32_t fadeFrames = static_cast<uint32_t>(pk::Mixer::FadeOutTime * pk::Mixer::SampleRate);
   const std::vector<float> output = Render(mixer, fadeFrames + 16);
   CHECK_THAT(output[0], WithinAbs(0.5f, 1e-3f));
   CHECK(output[(fadeFrames / 2) * 2] < 0.3f);
   CHECK(output[(fadeFrames / 2) * 2] > 0.2f);
   // Every frame quieter than the one before: no step back up, and no cut.
   for (std::size_t frame = 1; frame < fadeFrames; ++frame) {
      CHECK(output[frame * 2] <= output[(frame - 1) * 2]);
   }
   CHECK(output[(fadeFrames + 8) * 2] == 0.0f);
   CHECK(CollectFinished(mixer) == std::vector{*voice});
}


TEST_CASE("A paused voice is silent and holds its place", "[audio][mixer]") {
   const float unit = 1.0f / 32768.0f;
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeRampClip(100)});
   REQUIRE(voice);
   Render(mixer, 4);

   mixer.SetVoicePaused(*voice, true);
   CHECK(Render(mixer, 4)[0] == 0.0f);

   mixer.SetVoicePaused(*voice, false);
   CHECK_THAT(Render(mixer, 4)[0], WithinAbs(4.0f * unit, 1e-7f));

   // Stopping a paused voice ends it at once: it has nothing to fade.
   mixer.SetVoicePaused(*voice, true);
   mixer.StopVoice(*voice);
   Render(mixer, 1);
   CHECK(CollectFinished(mixer) == std::vector{*voice});
}


TEST_CASE("Ids of finished voices go stale, and their slots are reused", "[audio][mixer]") {
   pk::Mixer mixer;
   const auto clip = MakeConstantClip(1, 4);
   std::vector<pk::VoiceId> voices;
   for (uint32_t i = 0; i < pk::Mixer::MaxVoices; ++i) {
      const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = clip});
      REQUIRE(voice);
      voices.push_back(*voice);
   }

   // Once they finish and are collected, their slots are reused, by voices of a new generation.
   Render(mixer, 8);
   CHECK(CollectFinished(mixer).size() == pk::Mixer::MaxVoices);
   CHECK(mixer.GetUsedSlotCount() == 0);
   const std::optional<pk::VoiceId> reused = mixer.StartVoice({.clip = clip});
   REQUIRE(reused);
   CHECK(reused->slot == voices[0].slot);
   CHECK_FALSE(mixer.IsPlaying(voices[0]));

   // Commands for a stale id do not reach the voice now in its slot.
   mixer.StopVoice(voices[0]);
   mixer.SetVoiceParameters(voices[0], {.gain = 0.0f});
   CHECK_THAT(Render(mixer, 1)[0], WithinAbs(1.0f / 32768.0f, 1e-7f));
}


TEST_CASE("Clips the mixer cannot play are refused, and nonsense parameters made safe", "[audio][mixer]") {
   pk::Mixer mixer;
   CHECK_FALSE(mixer.StartVoice({}));
   CHECK_FALSE(mixer.StartVoice({.clip = std::make_shared<pk::AudioClip>()}));
   auto surround = std::make_shared<pk::AudioClip>();
   surround->channelCount = 6;
   surround->samples.assign(12, 0);
   CHECK_FALSE(mixer.StartVoice({.clip = surround}));

   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(16384, 100), .gain = std::nanf(""), .pitch = -3.0f}));
   const std::vector<float> output = Render(mixer, 4);
   CHECK(output[0] == 0.0f);
}


TEST_CASE("The mixer holds a clip until its voice's end is collected", "[audio][mixer]") {
   pk::Mixer mixer;
   std::shared_ptr<const pk::AudioClip> clip = MakeConstantClip(1, 4);
   const std::weak_ptr<const pk::AudioClip> watcher = clip;
   REQUIRE(mixer.StartVoice({.clip = std::move(clip)}));
   CHECK_FALSE(watcher.expired());

   Render(mixer, 8);
   // Finished on the audio thread, but not yet collected: still held.
   CHECK_FALSE(watcher.expired());
   CollectFinished(mixer);
   CHECK(watcher.expired());
}


TEST_CASE("Pan sets the channel gains by an equal-power law, unity at the centre", "[audio][mixer]") {
   const float sample = 0.25f;
   for (const float pan : {-1.0f, -0.5f, 0.0f, 0.3f, 1.0f}) {
      pk::Mixer mixer;
      REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(8192, 64), .pan = pan}));
      const std::vector<float> output = Render(mixer, 4);
      const std::array<float, 2> gains = pk::ComputePanGains(pan);
      CHECK_THAT(output[0], WithinAbs(sample * gains[0], s_Tolerance));
      CHECK_THAT(output[1], WithinAbs(sample * gains[1], s_Tolerance));
      // The power is the same wherever the sound is: twice a channel's at the centre.
      CHECK_THAT(output[0] * output[0] + output[1] * output[1], WithinAbs(2.0f * sample * sample, s_Tolerance));
   }

   // Hard right is silent on the left, and 3 dB up on the right.
   pk::Mixer mixer;
   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(8192, 64), .pan = 1.0f}));
   const std::vector<float> output = Render(mixer, 4);
   CHECK_THAT(output[0], WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(output[1], WithinAbs(sample * std::numbers::sqrt2_v<float>, s_Tolerance));
}


TEST_CASE("Pan changes are ramped across a block", "[audio][mixer]") {
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeConstantClip(16384, 1000)});
   REQUIRE(voice);
   Render(mixer, 10);

   mixer.SetVoiceParameters(*voice, {.pan = 1.0f});
   const std::vector<float> output = Render(mixer, 10);
   // The left channel falls from unity towards silence a tenth of the way each frame, never in a
   // step.
   for (std::size_t frame = 0; frame < 10; ++frame) {
      CHECK_THAT(output[frame * 2], WithinAbs(0.5f * (1.0f - static_cast<float>(frame) / 10.0f), s_Tolerance));
   }
   CHECK_THAT(Render(mixer, 4)[0], WithinAbs(0.0f, s_Tolerance));
}


TEST_CASE("A spatial voice mixes a stereo clip down to mono before panning", "[audio][mixer]") {
   auto clip = std::make_shared<pk::AudioClip>();
   clip->channelCount = 2;
   for (int i = 0; i < 32; ++i) {
      clip->samples.push_back(16384); // left: 0.5
      clip->samples.push_back(0);     // right: 0
   }
   pk::Mixer mixer;
   REQUIRE(mixer.StartVoice({.clip = clip, .isSpatial = true}));
   const std::vector<float> output = Render(mixer, 4);
   CHECK_THAT(output[0], WithinAbs(0.25f, s_Tolerance));
   CHECK_THAT(output[1], WithinAbs(0.25f, s_Tolerance));
}


TEST_CASE("An inaudible voice is virtual: silent, but its position moves on", "[audio][mixer]") {
   const float unit = 1.0f / 32768.0f;
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeRampClip(100), .gain = 0.0f});
   REQUIRE(voice);
   CHECK(Render(mixer, 10)[0] == 0.0f);

   // Audible again, it carries on from where it would be had it played all along: frame 10, and
   // frame 11 after the block that ramps its gain up.
   mixer.SetVoiceParameters(*voice, {.gain = 1.0f});
   Render(mixer, 1);
   CHECK_THAT(Render(mixer, 4)[0], WithinAbs(11.0f * unit, 1e-7f));

   SECTION("One that does not loop ends when it would have ended") {
      // At frame 15, going silent across one block (to 16), then virtual.
      mixer.SetVoiceParameters(*voice, {.gain = 0.0f});
      Render(mixer, 1);
      Render(mixer, 80);
      CHECK(CollectFinished(mixer).empty());
      Render(mixer, 10);
      CHECK(CollectFinished(mixer) == std::vector{*voice});
   }
   SECTION("Stopping one ends it at once: it has nothing audible to fade") {
      mixer.SetVoiceParameters(*voice, {.gain = 0.0f});
      Render(mixer, 1);
      mixer.StopVoice(*voice);
      Render(mixer, 1);
      CHECK(CollectFinished(mixer) == std::vector{*voice});
   }
}


TEST_CASE("Past the voice limit, the lowest-ranked voice is stolen", "[audio][mixer]") {
   pk::Mixer mixer;
   const auto clip = MakeConstantClip(1, 48000);
   std::vector<pk::VoiceId> voices;
   for (uint32_t i = 0; i < pk::Mixer::MaxVoices; ++i) {
      // Every voice at full gain and of priority 1, but for one quieter and one of priority 0.
      const float gain = i == 10 ? 0.5f : 1.0f;
      const uint32_t priority = i == 20 ? 0 : 1;
      const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = clip, .gain = gain, .priority = priority, .isLooping = true});
      REQUIRE(voice);
      voices.push_back(*voice);
   }
   REQUIRE(mixer.GetPlayingVoiceCount() == pk::Mixer::MaxVoices);

   // Lowest priority first, then the quietest, then the oldest.
   REQUIRE(mixer.StartVoice({.clip = clip, .priority = 1, .isLooping = true}));
   CHECK(mixer.GetPlayingVoiceCount() == pk::Mixer::MaxVoices);
   CHECK(mixer.GetUsedSlotCount() == pk::Mixer::MaxVoices + 1);
   REQUIRE(mixer.StartVoice({.clip = clip, .priority = 1, .isLooping = true}));
   REQUIRE(mixer.StartVoice({.clip = clip, .priority = 1, .isLooping = true}));
   CHECK(mixer.GetPlayingVoiceCount() == pk::Mixer::MaxVoices);

   // The stolen voices fade out and finish.
   Render(mixer, 1024);
   std::vector<pk::VoiceId> finished = CollectFinished(mixer);
   std::ranges::sort(finished, {}, &pk::VoiceId::slot);
   CHECK(finished == std::vector{voices[0], voices[10], voices[20]});
   CHECK(mixer.GetUsedSlotCount() == pk::Mixer::MaxVoices);

   SECTION("A voice that ranks below every voice playing is refused") {
      CHECK_FALSE(mixer.StartVoice({.clip = clip, .priority = 0}));
      CHECK_FALSE(mixer.StartVoice({.clip = clip, .gain = 0.5f, .priority = 1}));
   }
   SECTION("Among equals, the newest is heard, and the oldest goes") {
      CHECK(mixer.StartVoice({.clip = clip, .priority = 1}));
      Render(mixer, 1024);
      CHECK(CollectFinished(mixer) == std::vector{voices[1]});
   }
   SECTION("A voice gone quiet is stolen first") {
      mixer.SetVoiceParameters(voices[40], {.gain = 0.0f});
      CHECK(mixer.StartVoice({.clip = clip, .priority = 1}));
      Render(mixer, 1024);
      CHECK(CollectFinished(mixer) == std::vector{voices[40]});
   }
}


TEST_CASE("A bus's gain applies to its own voices, and the Master's to all", "[audio][mixer][bus]") {
   pk::Mixer mixer;
   const auto clip = MakeConstantClip(8192, 4096); // 0.25
   REQUIRE(mixer.StartVoice({.clip = clip, .bus = pk::AudioBus::Music}));
   REQUIRE(mixer.StartVoice({.clip = clip, .bus = pk::AudioBus::Effects}));
   REQUIRE(mixer.StartVoice({.clip = clip, .bus = pk::AudioBus::Master}));
   CHECK_THAT(Render(mixer, 8)[0], WithinAbs(0.75f, s_Tolerance));

   mixer.SetBusGain(pk::AudioBus::Music, 0.5f);
   Render(mixer, 8);
   CHECK_THAT(Render(mixer, 8)[0], WithinAbs(0.625f, s_Tolerance));

   mixer.SetBusGain(pk::AudioBus::Master, 0.5f);
   Render(mixer, 8);
   CHECK_THAT(Render(mixer, 8)[0], WithinAbs(0.3125f, s_Tolerance));
}


TEST_CASE("A bus's gain is ramped while it plays, and set at once while it does not", "[audio][mixer][bus]") {
   pk::Mixer mixer;
   mixer.SetBusGain(pk::AudioBus::Music, 0.5f);
   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(16384, 4096), .bus = pk::AudioBus::Music}));
   // Set before the voice began, so the voice begins at it.
   CHECK_THAT(Render(mixer, 10)[0], WithinAbs(0.25f, s_Tolerance));

   mixer.SetBusGain(pk::AudioBus::Music, 1.0f);
   const std::vector<float> output = Render(mixer, 10);
   for (uint32_t frame = 0; frame < 10; ++frame) {
      CHECK_THAT(output[frame * 2], WithinAbs(0.25f + 0.025f * static_cast<float>(frame), s_Tolerance));
   }
   CHECK_THAT(Render(mixer, 10)[0], WithinAbs(0.5f, s_Tolerance));
}


TEST_CASE("Voices on a muted bus are virtual: they keep time, and can be stopped", "[audio][mixer][bus]") {
   constexpr float unit = 1.0f / 32768.0f;
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeRampClip(4096), .isLooping = true, .bus = pk::AudioBus::Music});
   REQUIRE(voice);
   Render(mixer, 8);

   // Muted by its own bus, or by the Master above it.
   const pk::AudioBus muted = GENERATE(pk::AudioBus::Music, pk::AudioBus::Master);
   mixer.SetBusGain(muted, 0.0f);
   CHECK(mixer.IsInaudible(pk::AudioBus::Music, 1.0f));
   Render(mixer, 8); // ramps down
   CHECK(std::ranges::all_of(Render(mixer, 100), [](const float sample) {
      return sample == 0.0f;
   }));

   SECTION("Unmuted, it is where it would have been") {
      mixer.SetBusGain(muted, 1.0f);
      Render(mixer, 8); // ramps up
      CHECK_THAT(Render(mixer, 1)[0], WithinAbs(124.0f * unit, 1e-7f));
   }
   SECTION("Stopped while silent, it finishes") {
      mixer.StopVoice(*voice);
      Render(mixer, 8);
      CHECK(CollectFinished(mixer) == std::vector{*voice});
   }
}


TEST_CASE("A looping voice still fading out when its bus falls silent finishes", "[audio][mixer][bus]") {
   pk::Mixer mixer;
   const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = MakeConstantClip(16384, 64), .isLooping = true});
   REQUIRE(voice);
   Render(mixer, 8);
   mixer.StopVoice(*voice);
   mixer.SetBusGain(pk::AudioBus::Effects, 0.0f);
   Render(mixer, 8); // far shorter than the fade
   CHECK(CollectFinished(mixer).empty());
   Render(mixer, 8);
   CHECK(CollectFinished(mixer) == std::vector{*voice});
}


TEST_CASE("Voices on a quiet bus are stolen first", "[audio][mixer][bus]") {
   pk::Mixer mixer;
   const auto clip = MakeConstantClip(16, 48000);
   mixer.SetBusGain(pk::AudioBus::Music, 0.1f);
   // The loudest voice as played, but the quietest as heard.
   const std::optional<pk::VoiceId> music = mixer.StartVoice({.clip = clip, .gain = 2.0f, .bus = pk::AudioBus::Music});
   for (uint32_t i = 1; i < pk::Mixer::MaxVoices; ++i) {
      REQUIRE(mixer.StartVoice({.clip = clip}));
   }
   Render(mixer, 8);
   REQUIRE(mixer.StartVoice({.clip = clip}));
   Render(mixer, 1024);
   CHECK(CollectFinished(mixer) == std::vector{*music});
}


TEST_CASE("Buses report their peaks since last asked, after their gain", "[audio][mixer][bus]") {
   pk::Mixer mixer;
   mixer.SetBusGain(pk::AudioBus::Music, 0.5f);
   REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(-16384, 16), .pan = -1.0f, .bus = pk::AudioBus::Music}));
   Render(mixer, 8);
   Render(mixer, 64); // the clip ends, and the rest is silent

   const std::array<float, 2> peaks = mixer.TakeBusPeaks(pk::AudioBus::Music);
   CHECK_THAT(peaks[0], WithinAbs(0.25f * std::numbers::sqrt2_v<float>, s_Tolerance));
   CHECK_THAT(peaks[1], WithinAbs(0.0f, s_Tolerance));
   CHECK(mixer.TakeBusPeaks(pk::AudioBus::Master) == peaks);
   CHECK(mixer.TakeBusPeaks(pk::AudioBus::Effects) == std::array{0.0f, 0.0f});

   Render(mixer, 8);
   CHECK(mixer.TakeBusPeaks(pk::AudioBus::Music) == std::array{0.0f, 0.0f});
}


TEST_CASE("The Master's peak shows how far over full scale a clipped mix is", "[audio][mixer][bus]") {
   pk::Mixer mixer;
   for (int i = 0; i < 4; ++i) {
      REQUIRE(mixer.StartVoice({.clip = MakeConstantClip(16384, 64)}));
   }
   CHECK(Render(mixer, 8)[0] == 1.0f);
   CHECK_THAT(mixer.TakeBusPeaks(pk::AudioBus::Master)[0], WithinAbs(2.0f, s_Tolerance));
}


TEST_CASE("A buffer longer than a block is mixed without a seam", "[audio][mixer][bus]") {
   constexpr float unit = 1.0f / 32768.0f;
   constexpr uint32_t frameCount = pk::Mixer::MaxBlockFrames * 2 + 100;
   pk::Mixer mixer;
   REQUIRE(mixer.StartVoice({.clip = MakeRampClip(frameCount)}));
   const std::vector<float> output = Render(mixer, frameCount);
   bool isContinuous = true;
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      isContinuous = isContinuous && std::abs(output[frame * 2] - static_cast<float>(frame) * unit) < 1e-7f;
   }
   CHECK(isContinuous);
}
