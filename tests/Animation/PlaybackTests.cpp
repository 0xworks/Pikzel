#include "Pikzel/Animation/Playback.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;

}


TEST_CASE("Playback advances normalized time by the step over the clip's duration", "[animation][playback]") {
   float time = 0.0f;
   // A quarter of a second of a two-second clip, at double speed, is a quarter of it.
   CHECK(pk::AdvancePlayback(time, 2.0f, 0.25f, 2.0f, true) == pk::PlaybackStep{});
   CHECK_THAT(time, WithinAbs(0.25f, s_Tolerance));
}


TEST_CASE("Looping playback counts every wrap, even several in one step", "[animation][playback]") {
   float time = 0.5f;
   CHECK(pk::AdvancePlayback(time, 1.0f, 0.75f, 1.0f, true) == pk::PlaybackStep{.loopCount = 1});
   CHECK_THAT(time, WithinAbs(0.25f, s_Tolerance));

   // 3.5 clips' worth from 0.25 passes the end three times, to land at 0.75.
   CHECK(pk::AdvancePlayback(time, 2.0f, 7.0f, 1.0f, true) == pk::PlaybackStep{.loopCount = 3});
   CHECK_THAT(time, WithinAbs(0.75f, s_Tolerance));

   // Landing exactly on the end is the start of the next loop.
   time = 0.5f;
   CHECK(pk::AdvancePlayback(time, 1.0f, 0.5f, 1.0f, true) == pk::PlaybackStep{.loopCount = 1});
   CHECK(time == 0.0f);
}


TEST_CASE("Playing backwards wraps at the start", "[animation][playback]") {
   float time = 0.25f;
   CHECK(pk::AdvancePlayback(time, 1.0f, 0.5f, -1.0f, true) == pk::PlaybackStep{.loopCount = 1});
   CHECK_THAT(time, WithinAbs(0.75f, s_Tolerance));

   // Reaching the start exactly does not wrap: the clip is at its start, not its end.
   time = 0.5f;
   CHECK(pk::AdvancePlayback(time, 1.0f, 0.5f, -1.0f, true) == pk::PlaybackStep{});
   CHECK(time == 0.0f);
}


TEST_CASE("A clip that does not loop stops at its end and reports finishing once", "[animation][playback]") {
   float time = 0.5f;
   CHECK(pk::AdvancePlayback(time, 1.0f, 2.0f, 1.0f, false) == pk::PlaybackStep{.hasFinished = true});
   CHECK(time == 1.0f);
   CHECK(pk::AdvancePlayback(time, 1.0f, 2.0f, 1.0f, false) == pk::PlaybackStep{});
   CHECK(time == 1.0f);

   // Backwards, it stops at the start.
   CHECK(pk::AdvancePlayback(time, 1.0f, 0.5f, -1.0f, false) == pk::PlaybackStep{});
   CHECK_THAT(time, WithinAbs(0.5f, s_Tolerance));
   CHECK(pk::AdvancePlayback(time, 1.0f, 0.5f, -1.0f, false) == pk::PlaybackStep{.hasFinished = true});
   CHECK(time == 0.0f);
}


TEST_CASE("Playback leaves a clip of no duration, or a step of no time, where it is", "[animation][playback]") {
   float time = 0.5f;
   CHECK(pk::AdvancePlayback(time, 0.0f, 1.0f, 1.0f, true) == pk::PlaybackStep{});
   CHECK(pk::AdvancePlayback(time, 0.0f, 1.0f, 1.0f, false) == pk::PlaybackStep{});
   CHECK(pk::AdvancePlayback(time, 1.0f, 1.0f, 0.0f, true) == pk::PlaybackStep{});
   CHECK(time == 0.5f);
}


TEST_CASE("Playback clamps a time set from outside", "[animation][playback]") {
   float time = 3.0f;
   pk::AdvancePlayback(time, 1.0f, 0.0f, 1.0f, true);
   CHECK(time == 1.0f);
   time = -2.0f;
   pk::AdvancePlayback(time, 1.0f, 0.0f, 1.0f, true);
   CHECK(time == 0.0f);
}
