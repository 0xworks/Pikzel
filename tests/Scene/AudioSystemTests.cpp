#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/AudioSystem.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/AudioListener.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_FrameTime = 1.0f / 60.0f;
const pk::AssetId s_ClipId{.High = 0xa0d10, .Low = 1};
// A clip whose frames count up from 0, so a sample says where in the clip a voice is.
const pk::AssetId s_RampClipId{.High = 0xa0d10, .Low = 2};
constexpr float s_Unit = 1.0f / 32768.0f;

// A world playing through a mixer that the test renders itself, in place of an audio device, so
// it can check what would be heard.
struct AudioFixture {
   AudioFixture() {
      pk::AudioClipAsset clip{.name = "Tone", .clip = {.channelCount = 1}};
      clip.clip.samples.assign(pk::Mixer::SampleRate, 16384); // a second at half scale
      assets.Add(s_ClipId, std::move(clip));
      pk::AudioClipAsset ramp{.name = "Ramp", .clip = {.channelCount = 1}};
      for (int16_t i = 0; i < 32000; ++i) {
         ramp.clip.samples.push_back(i);
      }
      assets.Add(s_RampClipId, std::move(ramp));
      world.GetAudio().SetMixer(&mixer);
   }

   // The first frame the mixer would play after this one, both channels.
   std::array<float, 2> RenderFirstFrame() {
      std::vector<float> output(64 * pk::Mixer::ChannelCount);
      mixer.Render(output);
      return {output[0], output[1]};
   }

   pk::Entity AddListener(const float x, const float y, const float z) {
      pk::Scene& scene = world.GetScene();
      const pk::Entity entity = scene.CreateEntity("Listener");
      scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(x, y, z);
      scene.Add<pk::AudioListener>(entity);
      return entity;
   }

   pk::Entity AddEmitterAt(const pk::AudioEmitter& emitter, const float x, const float y, const float z) {
      const pk::Entity entity = AddEmitter(emitter);
      world.GetScene().Get<pk::Transform>(entity).Translation = rtm::vector_set(x, y, z);
      return entity;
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


TEST_CASE("A one-shot plays its own clip from the emitter, scaled by its own volume and pitch", "[audio][scene]") {
   AudioFixture fixture;
   // No clip of its own: the emitter is only somewhere to play one-shots from.
   const pk::Entity emitter = fixture.AddEmitter({.Volume = 0.5f, .Pitch = 0.5f, .IsPlayingOnStart = false});

   SECTION("Volume") {
      fixture.world.GetAudio().PlayOneShot(emitter, s_ClipId, 0.5f);
      CHECK(fixture.world.GetAudio().IsPlaying(emitter));
      fixture.world.Update({}, s_FrameTime);
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
      // Half scale, at the emitter's 0.5 and the one-shot's 0.5.
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.125f, 1e-4f));

      // The emitter's changes still reach it, scaled by its own factor.
      fixture.world.GetScene().Get<pk::AudioEmitter>(emitter).Volume = 1.0f;
      fixture.world.Update({}, s_FrameTime);
      fixture.RenderFirstSample(); // ramps up across this block
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));

      // Stop ends one-shots too: rendering past the fade out, then a frame to collect the end.
      fixture.world.GetAudio().Stop(emitter);
      for (int i = 0; i < 20; ++i) {
         fixture.RenderFirstSample();
      }
      fixture.world.Update({}, s_FrameTime);
      CHECK_FALSE(fixture.world.GetAudio().IsPlaying(emitter));
   }
   SECTION("Pitch") {
      // At the emitter's 0.5 and the one-shot's 4, a block of 64 frames moves through 128 of the
      // clip's (heard at the emitter's volume, 0.5).
      fixture.world.GetAudio().PlayOneShot(emitter, s_RampClipId, 1.0f, 4.0f);
      fixture.world.Update({}, s_FrameTime);
      const float before = fixture.RenderFirstSample();
      const float after = fixture.RenderFirstSample();
      CHECK_THAT((after - before) / s_Unit / 0.5f, WithinAbs(128.0f, 0.5f));
   }
}


TEST_CASE("One-shots overlap, each with its own volume", "[audio][scene]") {
   AudioFixture fixture;
   const pk::Entity emitter = fixture.AddEmitter({.Clip = s_RampClipId, .IsLooping = true, .IsPlayingOnStart = false});
   fixture.world.GetAudio().PlayOneShot(emitter, s_ClipId, 0.25f);
   fixture.world.GetAudio().PlayOneShot(emitter, s_ClipId, 0.75f);
   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.mixer.GetPlayingVoiceCount() == 2);
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.5f, 1e-4f));
}


TEST_CASE("A recompiled clip is played by the voices started after it", "[audio][scene]") {
   AudioFixture fixture;
   pk::AudioSystem& audio = fixture.world.GetAudio();
   // As the editor does once a clip is compiled again: the new version is at quarter scale.
   const auto recompile = [&] {
      fixture.assets.Invalidate(s_ClipId);
      pk::AudioClipAsset clip{.name = "Tone", .clip = {.channelCount = 1}};
      clip.clip.samples.assign(pk::Mixer::SampleRate, 8192);
      fixture.assets.Add(s_ClipId, std::move(clip));
      fixture.world.InvalidateAssets(std::array{s_ClipId});
   };
   // Two frames for a loop to be stopped and started again, rendering past the old one's fade out.
   const auto settle = [&] {
      for (int frame = 0; frame < 2; ++frame) {
         fixture.world.Update({}, s_FrameTime);
         for (int i = 0; i < 20; ++i) {
            fixture.RenderFirstSample();
         }
      }
      fixture.world.Update({}, s_FrameTime);
   };

   SECTION("A sound playing once goes on with the old version, and the next has the new") {
      const pk::Entity emitter = fixture.AddEmitter({.Clip = s_ClipId});
      fixture.world.Update({}, s_FrameTime);
      recompile();
      settle();
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.5f, 1e-4f));

      audio.Stop(emitter);
      settle();
      audio.Play(emitter);
      fixture.world.Update({}, s_FrameTime);
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));
   }

   SECTION("A loop starts again with the new version, once") {
      fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true});
      fixture.world.Update({}, s_FrameTime);
      recompile();
      settle();
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));
      settle();
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
   }

   SECTION("A loop whose new version cannot be loaded goes on with the old") {
      fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true});
      fixture.world.Update({}, s_FrameTime);
      // There is no file to load it from.
      fixture.assets.Invalidate(s_ClipId);
      fixture.world.InvalidateAssets(std::array{s_ClipId});
      const pk::AssetHandle<pk::AudioClipAsset> reloaded = fixture.assets.Load<pk::AudioClipAsset>(s_ClipId);
      CHECK_THROWS(reloaded.Wait());
      settle();
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.5f, 1e-4f));
   }

   SECTION("A loop stopped as its clip is recompiled stays stopped") {
      const pk::Entity emitter = fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true});
      fixture.world.Update({}, s_FrameTime);
      audio.Stop(emitter);
      recompile();
      settle();
      CHECK_FALSE(audio.IsPlaying(emitter));
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 0);
   }

   SECTION("Paused, a loop waits to start again until the game resumes") {
      fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true});
      fixture.world.Update({}, s_FrameTime);
      fixture.world.SetPaused(true);
      recompile();
      settle();
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.0f, 1e-6f));
      fixture.world.SetPaused(false);
      settle();
      CHECK(fixture.mixer.GetPlayingVoiceCount() == 1);
      CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));
   }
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


TEST_CASE("Spatial emitters are attenuated by their distance from the listener", "[audio][scene][spatial]") {
   AudioFixture fixture;
   fixture.AddListener(0.0f, 0.0f, 0.0f);
   // Straight ahead, at twice the minimum distance: the inverse law, shifted to reach zero at the
   // maximum.
   fixture.AddEmitterAt({.Clip = s_ClipId, .IsLooping = true, .MinDistance = 1.0f, .MaxDistance = 100.0f}, 0.0f, 0.0f, -2.0f);
   fixture.world.Update({}, s_FrameTime);
   const float gain = pk::ComputeDistanceAttenuation(2.0f, 1.0f, 100.0f);
   const std::array<float, 2> frame = fixture.RenderFirstFrame();
   CHECK_THAT(frame[0], WithinAbs(0.5f * gain, 1e-4f));
   CHECK_THAT(frame[1], WithinAbs(0.5f * gain, 1e-4f));
}


TEST_CASE("A spatial emitter to one side is heard on that side", "[audio][scene][spatial]") {
   AudioFixture fixture;
   fixture.AddListener(0.0f, 0.0f, 0.0f);
   fixture.AddEmitterAt({.Clip = s_ClipId, .IsLooping = true, .MinDistance = 10.0f}, 3.0f, 0.0f, 0.0f);
   fixture.world.Update({}, s_FrameTime);
   const std::array<float, 2> frame = fixture.RenderFirstFrame();
   CHECK_THAT(frame[0], WithinAbs(0.0f, 1e-4f));
   CHECK(frame[1] > 0.5f);
}


TEST_CASE("An emitter that is not spatial plays as recorded wherever it is", "[audio][scene][spatial]") {
   AudioFixture fixture;
   fixture.AddListener(0.0f, 0.0f, 0.0f);
   fixture.AddEmitterAt({.Clip = s_ClipId, .IsLooping = true, .IsSpatial = false}, 500.0f, 0.0f, 0.0f);
   fixture.world.Update({}, s_FrameTime);
   const std::array<float, 2> frame = fixture.RenderFirstFrame();
   CHECK_THAT(frame[0], WithinAbs(0.5f, 1e-4f));
   CHECK_THAT(frame[1], WithinAbs(0.5f, 1e-4f));
}


TEST_CASE("The listener's volume scales everything the world plays", "[audio][scene][spatial]") {
   AudioFixture fixture;
   const pk::Entity listener = fixture.AddListener(0.0f, 0.0f, 0.0f);
   fixture.world.GetScene().Get<pk::AudioListener>(listener).Volume = 0.5f;
   fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true, .IsSpatial = false});
   fixture.world.Update({}, s_FrameTime);
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));
}


TEST_CASE("The listener is the active camera's, or else the first", "[audio][scene][spatial]") {
   AudioFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   CHECK(pk::AudioSystem::FindListener(scene, fixture.world.GetCameras()).IsNull());

   const pk::Entity other = fixture.AddListener(0.0f, 0.0f, 0.0f);
   CHECK(pk::AudioSystem::FindListener(scene, fixture.world.GetCameras()) == other);

   const pk::Entity camera = fixture.AddListener(10.0f, 0.0f, 0.0f);
   scene.Add<pk::Camera>(camera, pk::Camera{.IsPrimary = true});
   CHECK(pk::AudioSystem::FindListener(scene, fixture.world.GetCameras()) == camera);

   // Heard from the camera: an emitter at the origin is to its left.
   fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true, .MinDistance = 20.0f});
   fixture.world.Update({}, s_FrameTime);
   const std::array<float, 2> frame = fixture.RenderFirstFrame();
   CHECK(frame[0] > 0.5f);
   CHECK_THAT(frame[1], WithinAbs(0.0f, 1e-4f));
}


TEST_CASE("Beyond its maximum distance a looping emitter goes virtual, and carries on when it comes back", "[audio][scene][spatial]") {
   AudioFixture fixture;
   fixture.AddListener(0.0f, 0.0f, 0.0f);
   const pk::Entity emitter = fixture.AddEmitterAt({.Clip = s_RampClipId, .IsLooping = true, .MaxDistance = 50.0f}, 0.0f, 0.0f, -100.0f);
   fixture.world.Update({}, s_FrameTime);
   CHECK(fixture.world.GetAudio().IsPlaying(emitter));
   std::vector<float> output(1000 * pk::Mixer::ChannelCount);
   fixture.mixer.Render(output);
   CHECK(std::ranges::all_of(output, [](const float sample) {
      return sample == 0.0f;
   }));

   // Brought within range, it is where it would have been: 1000 frames in, then 64 more across
   // the block that ramps it up.
   fixture.world.GetScene().Get<pk::Transform>(emitter).Translation = rtm::vector_set(0.0f, 0.0f, -0.5f);
   fixture.world.Update({}, s_FrameTime);
   fixture.RenderFirstSample();
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(1064.0f * s_Unit, 1e-6f));
}


TEST_CASE("An emitter moving towards the listener is doppler-shifted up", "[audio][scene][spatial]") {
   AudioFixture fixture;
   fixture.AddListener(0.0f, 0.0f, 0.0f);
   const float speed = pk::SpeedOfSound * 0.1f;
   float z = -100.0f;
   const pk::Entity emitter = fixture.AddEmitterAt({.Clip = s_RampClipId, .MinDistance = 1000.0f, .MaxDistance = 2000.0f}, 0.0f, 0.0f, z);
   // Long enough for the velocity estimate to settle, rendering a little each frame.
   for (int frame = 0; frame < 60; ++frame) {
      fixture.world.Update({}, s_FrameTime);
      std::vector<float> output(16 * pk::Mixer::ChannelCount);
      fixture.mixer.Render(output);
      z += speed * s_FrameTime;
      fixture.world.GetScene().Get<pk::Transform>(emitter).Translation = rtm::vector_set(0.0f, 0.0f, z);
   }
   fixture.world.Update({}, s_FrameTime);

   // A block of 64 frames moves through 64 times the pitch of the clip's frames: c / (c - v).
   const float before = fixture.RenderFirstSample();
   const float after = fixture.RenderFirstSample();
   CHECK_THAT((after - before) / s_Unit / 64.0f, WithinAbs(1.0f / 0.9f, 0.01f));
}


TEST_CASE("A bus plays at the project's volume times the game's", "[audio][scene][bus]") {
   AudioFixture fixture;
   pk::AudioSystem& audio = fixture.world.GetAudio();
   pk::AudioMix mix;
   mix.volumes[pk::GetBusIndex(pk::AudioBus::Music)] = 0.5f;
   audio.SetMix(mix);
   audio.SetBusVolume(pk::AudioBus::Music, 0.5f);
   fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true, .Bus = pk::AudioBus::Music});
   fixture.world.Update({}, s_FrameTime);
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.125f, 1e-4f));

   // Muted, it keeps its volume for later, and its voice is virtual.
   audio.SetBusMuted(pk::AudioBus::Music, true);
   fixture.RenderFirstSample(); // ramps down
   CHECK(fixture.RenderFirstSample() == 0.0f);
   CHECK(audio.GetBusVolume(pk::AudioBus::Music) == 0.5f);
   const std::vector<pk::AudioVoiceInfo> voices = audio.ListVoices();
   REQUIRE(voices.size() == 1);
   CHECK(voices[0].clip == s_ClipId);
   CHECK(voices[0].bus == pk::AudioBus::Music);
   CHECK(voices[0].isVirtual);

   audio.SetBusMuted(pk::AudioBus::Music, false);
   fixture.RenderFirstSample(); // ramps up
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.125f, 1e-4f));
   CHECK_FALSE(audio.ListVoices()[0].isVirtual);
}


TEST_CASE("The game's bus volumes outlast a scene, but not play", "[audio][scene][bus]") {
   AudioFixture fixture;
   pk::AudioSystem& audio = fixture.world.GetAudio();
   audio.SetBusVolume(pk::AudioBus::Master, 0.5f);
   audio.SetBusMuted(pk::AudioBus::Music, true);

   fixture.world.SetScene(pk::Scene());
   CHECK(audio.GetBusVolume(pk::AudioBus::Master) == 0.5f);
   CHECK(audio.IsBusMuted(pk::AudioBus::Music));

   fixture.world.SetSimulating(false);
   CHECK(audio.GetBusVolume(pk::AudioBus::Master) == 1.0f);
   CHECK_FALSE(audio.IsBusMuted(pk::AudioBus::Music));
   CHECK(fixture.mixer.GetBusGain(pk::AudioBus::Master) == 1.0f);
}


TEST_CASE("Bus volumes set before there is a mixer apply once there is", "[audio][scene][bus]") {
   AudioFixture fixture;
   pk::AudioSystem& audio = fixture.world.GetAudio();
   audio.SetMixer(nullptr);
   audio.SetBusVolume(pk::AudioBus::Voice, 0.25f);
   CHECK(fixture.mixer.GetBusGain(pk::AudioBus::Voice) == 1.0f);
   audio.SetMixer(&fixture.mixer);
   CHECK(fixture.mixer.GetBusGain(pk::AudioBus::Voice) == 0.25f);
}


TEST_CASE("Interface sounds play on while the world is paused", "[audio][scene][bus]") {
   AudioFixture fixture;
   fixture.AddEmitter({.Clip = s_ClipId, .Volume = 0.5f, .IsLooping = true, .IsSpatial = false, .Bus = pk::AudioBus::Interface});
   fixture.AddEmitter({.Clip = s_ClipId, .IsLooping = true, .IsSpatial = false});
   fixture.world.Update({}, s_FrameTime);
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.75f, 1e-4f));

   fixture.world.SetPaused(true);
   fixture.world.Update({}, s_FrameTime);
   CHECK_THAT(fixture.RenderFirstSample(), WithinAbs(0.25f, 1e-4f));
}
