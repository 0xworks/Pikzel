#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Audio/Mixer.h"
#include "PikzelAssetPipeline/AudioImport.h"

#include "Audio/WavFile.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace pk = Pikzel;

TEST_CASE("WAV files decode at their own rate unchanged, keeping their channels", "[audio][import]") {
   SECTION("Mono") {
      const std::vector<int16_t> samples = {0, 1000, -1000, 32767, -32768};
      const pk::AudioClip clip = pk::DecodeAudio(MakeWav(48000, 1, samples), 48000);
      CHECK(clip.sampleRate == 48000);
      CHECK(clip.channelCount == 1);
      CHECK(clip.samples == samples);
   }
   SECTION("Stereo") {
      const std::vector<int16_t> samples = {100, -100, 200, -200};
      const pk::AudioClip clip = pk::DecodeAudio(MakeWav(48000, 2, samples), 48000);
      CHECK(clip.channelCount == 2);
      CHECK(clip.GetFrameCount() == 2);
      CHECK(clip.samples == samples);
   }
}


TEST_CASE("WAV files at another rate are converted to the one asked for", "[audio][import]") {
   // A second of a 441 Hz sine at 44.1 kHz: 441 cycles of exactly 100 samples.
   std::vector<int16_t> samples(44100);
   for (std::size_t i = 0; i < samples.size(); ++i) {
      samples[i] = static_cast<int16_t>(10000.0 * std::sin(2.0 * std::numbers::pi * 441.0 * static_cast<double>(i) / 44100.0));
   }
   const pk::AudioClip clip = pk::DecodeAudio(MakeWav(44100, 1, samples), pk::Mixer::SampleRate);
   CHECK(clip.sampleRate == pk::Mixer::SampleRate);
   // Still a second long, give or take the converter's filter.
   CHECK(std::abs(static_cast<int64_t>(clip.GetFrameCount()) - 48000) < 100);
   // Still 441 cycles, now about 109 samples each: count the upward zero crossings.
   int crossings = 0;
   for (std::size_t i = 1; i < clip.samples.size(); ++i) {
      if (clip.samples[i - 1] < 0 && clip.samples[i] >= 0) {
         ++crossings;
      }
   }
   CHECK(std::abs(crossings - 441) <= 2);
}


TEST_CASE("Files that are not sound are refused", "[audio][import]") {
   CHECK_THROWS_AS(pk::DecodeAudio({}, 48000), std::runtime_error);
   const std::vector<std::byte> text = {std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'}, std::byte{'o'}};
   CHECK_THROWS_AS(pk::DecodeAudio(text, 48000), std::runtime_error);
   CHECK_THROWS_AS(pk::DecodeAudio(MakeWav(48000, 1, {}), 48000), std::runtime_error);
}


TEST_CASE("Compiled audio clips round-trip, and are checked", "[audio][asset][file]") {
   const pk::AssetId id{.High = 1, .Low = 2};
   pk::AudioClipAsset asset{.name = "Footstep", .clip = {.sampleRate = 48000, .channelCount = 2, .samples = {1, 2, 3, 4}}};
   const pk::AudioClipAsset loaded = pk::DeserializeAsset<pk::AudioClipAsset>(pk::SerializeAsset(id, asset), id);
   CHECK(loaded.name == "Footstep");
   CHECK(loaded.clip.sampleRate == 48000);
   CHECK(loaded.clip.channelCount == 2);
   CHECK(loaded.clip.samples == asset.clip.samples);

   // Half a stereo frame would be read past its end.
   asset.clip.samples.pop_back();
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::AudioClipAsset>(pk::SerializeAsset(id, asset), id), std::runtime_error);
}
