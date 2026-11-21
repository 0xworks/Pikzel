#include "Pikzel/Animation/Playback.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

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


namespace {

// A clip of a second with events at its start, a quarter of the way and its end.
pk::Clip
MakeClipWithEvents() {
   return pk::Clip(1.0f, 2, {}, {}, {}, {}, {}, {{.name = "End", .time = 1.0f}, {.name = "Start", .time = 0.0f}, {.name = "Quarter", .time = 0.25f}});
}


// The names of the events the span passes, in the order it passes them.
std::vector<std::string>
FindEventNames(const pk::Clip& clip, const pk::PlaybackSpan& span) {
   std::vector<uint32_t> events;
   pk::FindCrossedEvents(clip, span, events);
   std::vector<std::string> names;
   for (const uint32_t event : events) {
      names.push_back(clip.GetEvents()[event].name);
   }
   return names;
}

}


TEST_CASE("Clips keep their events in time order, and refuse events outside them", "[animation][playback]") {
   const pk::Clip clip = MakeClipWithEvents();
   REQUIRE(clip.GetEvents().size() == 3);
   CHECK(clip.GetEvents()[0].name == "Start");
   CHECK(clip.GetEvents()[1].name == "Quarter");
   CHECK(clip.GetEvents()[2].name == "End");
   CHECK_THROWS_AS(pk::Clip(1.0f, 2, {}, {}, {}, {}, {}, {{.name = "Late", .time = 1.5f}}), std::invalid_argument);
   CHECK_THROWS_AS(pk::Clip(1.0f, 2, {}, {}, {}, {}, {}, {{.name = "Never", .time = NAN}}), std::invalid_argument);
}


TEST_CASE("Playback passes the events after where it started, up to where it stopped", "[animation][playback]") {
   const pk::Clip clip = MakeClipWithEvents();
   // An event at the start time has already happened; one at the end time happens now.
   CHECK(FindEventNames(clip, {.startTime = 0.0f, .endTime = 0.25f}) == std::vector<std::string>{"Quarter"});
   CHECK(FindEventNames(clip, {.startTime = 0.25f, .endTime = 0.5f}).empty());
   // A clip that does not loop, reaching its end.
   CHECK(FindEventNames(clip, {.startTime = 0.5f, .endTime = 1.0f}) == std::vector<std::string>{"End"});
   // A span of no length, as after scrubbing, passes nothing.
   CHECK(FindEventNames(clip, {.startTime = 0.25f, .endTime = 0.25f}).empty());
}


TEST_CASE("Looping passes every event of every loop, in order", "[animation][playback]") {
   const pk::Clip clip = MakeClipWithEvents();
   // Wrapping passes the end and the start, which are the same moment of a loop.
   CHECK(FindEventNames(clip, {.startTime = 0.5f, .endTime = 0.25f, .loopCount = 1}) == std::vector<std::string>{"End", "Start", "Quarter"});
   CHECK(FindEventNames(clip, {.startTime = 0.5f, .endTime = 0.5f, .loopCount = 2}) == std::vector<std::string>{"End", "Start", "Quarter", "End", "Start", "Quarter"});
}


TEST_CASE("Playing backwards passes events latest first", "[animation][playback]") {
   const pk::Clip clip = MakeClipWithEvents();
   CHECK(FindEventNames(clip, {.startTime = 0.5f, .endTime = 0.1f, .isBackwards = true}) == std::vector<std::string>{"Quarter"});
   CHECK(FindEventNames(clip, {.startTime = 0.1f, .endTime = 0.75f, .loopCount = 1, .isBackwards = true}) == std::vector<std::string>{"Start", "End"});
}
