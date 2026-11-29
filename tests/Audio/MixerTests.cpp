#include "Pikzel/Audio/AudioClip.h"
#include "Pikzel/Audio/Mixer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstdint>
#include <memory>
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

   mixer.SetVoiceParameters(*voice, 0.0f, 1.0f);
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


TEST_CASE("Starting fails when every voice is in use, and ids of finished voices go stale", "[audio][mixer]") {
   pk::Mixer mixer;
   const auto clip = MakeConstantClip(1, 4);
   std::vector<pk::VoiceId> voices;
   for (uint32_t i = 0; i < pk::Mixer::MaxVoices; ++i) {
      const std::optional<pk::VoiceId> voice = mixer.StartVoice({.clip = clip});
      REQUIRE(voice);
      voices.push_back(*voice);
   }
   CHECK_FALSE(mixer.StartVoice({.clip = clip}));

   // Once they finish and are collected, their slots are reused, by voices of a new generation.
   Render(mixer, 8);
   CHECK(CollectFinished(mixer).size() == pk::Mixer::MaxVoices);
   const std::optional<pk::VoiceId> reused = mixer.StartVoice({.clip = clip});
   REQUIRE(reused);
   CHECK(reused->slot == voices[0].slot);
   CHECK_FALSE(mixer.IsPlaying(voices[0]));

   // Commands for a stale id do not reach the voice now in its slot.
   mixer.StopVoice(voices[0]);
   mixer.SetVoiceParameters(voices[0], 0.0f, 1.0f);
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
