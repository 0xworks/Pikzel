#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/AudioSystem.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/World.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstdint>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_FrameTime = 1.0f / 60.0f;
const pk::AssetId s_ClipId{.High = 0xa0d10, .Low = 1};

// A world playing through a mixer that the test renders itself, in place of an audio device, so
// it can check what would be heard.
struct AudioFixture {
   AudioFixture() {
      pk::AudioClipAsset clip{.name = "Tone", .clip = {.channelCount = 1}};
      clip.clip.samples.assign(pk::Mixer::SampleRate, 16384); // a second at half scale
      assets.Add(s_ClipId, std::move(clip));
      world.GetAudio().SetMixer(&mixer);
   }

   // The first frame the mixer would play after this one.
   float RenderFirstSample() {
      std::vector<float> output(64 * pk::Mixer::ChannelCount);
      mixer.Render(output);
      return output[0];
   }

   pk::Entity AddEmitter(const pk::AudioEmitter& emitter) {
      pk::Scene& scene = world.GetScene();
      const pk::Entity entity = scene.CreateEntity("Emitter");
      scene.Add<pk::AudioEmitter>(entity, emitter);
      return entity;
   }

   TemporaryDirectory directory{"AudioSystemTests"};
   pk::JobPool backgroundJobs{{.name = "Background worker", .threadCount = 1}};
   pk::AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   pk::JobPool jobs;
   pk::Mixer mixer;
   pk::World world{assets, jobs, {}};
};

}


TEST_CASE("Emitters play on start, at their volume", "[audio][scene]") {
   AudioFixture fixture;
   fixture.AddEmitter({.Clip = s_ClipId, .Volume = 0.5f});
   const pk::Entity quiet = fixture.AddEmitter({.Clip = s_ClipId, .IsPlayingOnStart = false});

   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));
   CHECK_FALSE(fixture.world.GetAudio().IsPlaying(quiet));

   // Only once: an emitter starts once per play.
   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
}


TEST_CASE("Each Play starts a voice of its own, and they overlap", "[audio][scene]") {
   AudioFixture fixture;
   const pk::Entity emitter = fixture.AddEmitter({.Clip = s_ClipId, .Volume = 0.25f, .IsPlayingOnStart = false});
   fixture.world.GetAudio().Play(emitter);
   fixture.world.GetAudio().Play(emitter);
   CHECK(fixture.world.GetAudio().IsPlaying(emitter));
   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.mixer.GetPlayingVoiceCount() == 2);
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));
}


TEST_CASE("Changes to an emitter's volume reach the voices it is playing", "[audio][scene]") {
   AudioFixture fixture;
   const pk::Entity emitter = fixture.AddEmitter({.Clip = s_ClipId});
   fixture.world.Update({}, s_FrameTime);
   fixture.RenderFirstSample();

   fixture.world.GetScene().Get<pk::AudioEmitter>(emitter).Volume = 0.0f;
   fixture.world.Update({}, s_FrameTime);
   fixture.RenderFirstSample(); // ramps down across this block
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.0f, 1e-6f));
}


TEST_CASE("Stopping, removing an emitter and stopping play all end its voices", "[audio][scene]") {
   AudioFixture fixture;
   const pk::Entity emitter = fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true});
   fixture.world.Update({}, s_FrameTime);
   REQUIRE(fixture.mixer.GetPlayingVoiceCount() == 1);

   const auto finish = [&] {
      // Rendering past the fade out, then a frame to collect the ends.
      for (int i = 0; i < 20; ++i) {
         fixture.RenderFirstSample();
      }
      fixture.world.Update({}, s_FrameTime);
   };

   SECTION("Stop") {
      fixture.world.GetAudio().Stop(emitter);
      finish();
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 0);
      CHECK_FALSE(fixture.world.GetAudio().IsPlaying(emitter));
   }
   SECTION("Destroying the entity") {
      fixture.world.GetScene().DestroyEntity(emitter);
      fixture.world.Update({}, s_FrameTime);
      finish();
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 0);
   }
   SECTION("Stopping play") {
      fixture.world.SetSimulating(false);
      for (int i = 0; i < 20; ++i) {
         fixture.RenderFirstSample();
      }
      std::vector<pk::VoiceId> finished;
      fixture.mixer.CollectFinishedVoices(finished);
      CHECK(finished.size() == 1);
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 0);
   }
}


TEST_CASE("Pausing the world holds its voices, and resuming carries them on", "[audio][scene]") {
   AudioFixture fixture;
   fixture.AddEmitter({.Clip = s_ClipId});
   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.RenderFirstSample() != 0.0f);

   fixture.world.SetPaused(true);
   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.RenderFirstSample() == 0.0f);
   CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);

   fixture.world.SetPaused(false);
   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.RenderFirstSample() != 0.0f);
}


TEST_CASE("Previewing, and a world without a mixer, play nothing", "[audio][scene]") {
   SECTION("Previewing") {
      AudioFixture fixture;
      fixture.world.SetSimulating(false);
      fixture.AddEmitter({.Clip = s_ClipId});
      fixture.world.Update({}, s_FrameTime);
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 0);
   }
   SECTION("No mixer") {
      AudioFixture fixture;
      fixture.world.GetAudio().SetMixer(nullptr);
      const pk::Entity emitter = fixture.AddEmitter({.Clip = s_ClipId});
      fixture.world.GetAudio().Play(emitter);
      fixture.world.Update({}, s_FrameTime);
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 0);
      CHECK_FALSE(fixture.world.GetAudio().IsPlaying(emitter));
   }
}
