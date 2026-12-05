#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Mirror.h"
#include "Pikzel/Animation/MotionWarping.h"
#include "Pikzel/Animation/Playback.h"
#include "Pikzel/Animation/RootMotion.h"
#include "Pikzel/Animation/Skeleton.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-4f;


rtm::vqvf
Make(const rtm::quatf rotation, const float x, const float y, const float z) {
   return rtm::vqv_set(rotation, rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return Make(rtm::quat_identity(), x, y, z);
}


rtm::quatf
RotationY(const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), angle);
}


void
CheckVector3(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}


// Whether two rotations are the same, whichever sign their quaternions have.
void
CheckRotation(const rtm::quatf actual, const rtm::quatf expected) {
   CHECK_THAT(std::abs(rtm::vector_dot(rtm::quat_to_vector(actual), rtm::quat_to_vector(expected))), WithinAbs(1.0f, s_Tolerance));
}


// A clip of no joints lasting duration seconds, with the given root track (one per frame) and
// warp windows.
pk::Clip
MakeClip(const float duration, std::vector<rtm::vqvf> rootTrack, std::vector<pk::ClipWarpWindow> windows) {
   const auto frameCount = static_cast<uint32_t>(rootTrack.size());
   return pk::Clip(duration, frameCount, {}, {}, {}, {}, std::move(rootTrack), {}, false, std::move(windows));
}


// A one-second climb of 21 frames: it stands still for the first half (frames 0 to 10), then
// rises a metre and moves half a metre forwards (along +z) at a steady speed.
pk::Clip
MakeClimb(const pk::ClipWarpWindow& window) {
   std::vector<rtm::vqvf> track;
   for (int frame = 0; frame <= 20; ++frame) {
      const float t = frame <= 10 ? 0.0f : static_cast<float>(frame - 10) / 10.0f;
      track.push_back(Translation(0.0f, t, 0.5f * t));
   }
   return MakeClip(1.0f, std::move(track), {window});
}


// Plays the clip from its start to its end in steps of the given lengths (seconds), warping
// each step towards a target given in world space, and returns where the character ends up, in
// world space, having started at the origin. Each step's target is given relative to where the
// character is at the start of the step, as the animation system gives it.
rtm::vqvf
PlayWarped(const pk::Clip& clip, const std::vector<float>& steps, const rtm::vqvf& worldTarget, const bool isMirrored = false) {
   rtm::vqvf character = rtm::vqv_identity();
   float time = 0.0f;
   for (const float step : steps) {
      const float startTime = time;
      const pk::PlaybackStep advanced = pk::AdvancePlayback(time, clip.GetDuration(), step, 1.0f, false);
      const pk::PlaybackSpan span{.startTime = startTime, .endTime = time, .loopCount = advanced.loopCount};
      rtm::vqvf motion = pk::GetRootMotion(clip, span);
      if (isMirrored) {
         motion = pk::MirrorTransform(motion);
      }
      if (const std::optional<uint32_t> window = pk::FindWarpWindow(clip, span)) {
         const rtm::vqvf target = rtm::vqv_mul(worldTarget, rtm::vqv_inverse(character));
         motion = pk::WarpRootMotion(clip, clip.GetWarpWindows()[*window], span, motion, target, isMirrored);
      }
      // Root motion is applied before the character's own transform (see RootMotion.h).
      character = rtm::vqv_normalize(rtm::vqv_mul(motion, character));
   }
   return character;
}

}


TEST_CASE("Clips check their warp windows, and sort them by start", "[animation][warping]") {
   const std::vector<rtm::vqvf> track(3, rtm::vqv_identity());
   const pk::Clip clip = MakeClip(1.0f, track, {{.name = "B", .startTime = 0.5f, .endTime = 0.75f}, {.name = "A", .startTime = 0.0f, .endTime = 0.5f}});
   REQUIRE(clip.GetWarpWindows().size() == 2);
   CHECK(clip.GetWarpWindows()[0].name == "A");
   CHECK(clip.GetWarpWindows()[1].name == "B");

   CHECK_THROWS_AS(MakeClip(1.0f, track, {{.name = "Late", .startTime = 0.5f, .endTime = 1.5f}}), std::invalid_argument);
   CHECK_THROWS_AS(MakeClip(1.0f, track, {{.name = "Backwards", .startTime = 0.75f, .endTime = 0.25f}}), std::invalid_argument);
   CHECK_THROWS_AS(MakeClip(1.0f, track, {{.name = "Early", .startTime = -0.1f, .endTime = 0.25f}}), std::invalid_argument);
}


TEST_CASE("A span of playback is in a warp window if it overlaps it, played forwards once", "[animation][warping]") {
   const pk::Clip clip = MakeClimb({.name = "Ledge", .startTime = 0.25f, .endTime = 0.75f});
   CHECK_FALSE(pk::FindWarpWindow(clip, {.startTime = 0.0f, .endTime = 0.2f}));
   CHECK(pk::FindWarpWindow(clip, {.startTime = 0.2f, .endTime = 0.3f}) == 0u);
   CHECK(pk::FindWarpWindow(clip, {.startTime = 0.5f, .endTime = 0.9f}) == 0u);
   CHECK_FALSE(pk::FindWarpWindow(clip, {.startTime = 0.75f, .endTime = 0.9f}));
   // Paused: no span, nothing to warp.
   CHECK_FALSE(pk::FindWarpWindow(clip, {.startTime = 0.5f, .endTime = 0.5f}));
   // Backwards, or wrapping round a loop, is not a one-off move.
   CHECK_FALSE(pk::FindWarpWindow(clip, {.startTime = 0.6f, .endTime = 0.4f, .isBackwards = true}));
   CHECK_FALSE(pk::FindWarpWindow(clip, {.startTime = 0.9f, .endTime = 0.5f, .loopCount = 1}));
}


TEST_CASE("Warped root motion arrives exactly on the target, whatever the steps", "[animation][warping]") {
   const pk::Clip clip = MakeClimb({.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f});
   // A wall 1.3 m high, 0.8 m ahead and a little to the left, with the character to end facing
   // a quarter turn to its left.
   const rtm::vqvf target = Make(RotationY(std::numbers::pi_v<float> / 2.0f), 0.2f, 1.3f, 0.8f);

   for (const std::vector<float>& steps : {std::vector<float>(60, 1.0f / 60.0f), std::vector<float>{0.1f, 0.35f, 0.05f, 0.2f, 0.3f}, std::vector<float>{1.0f}}) {
      const rtm::vqvf arrived = PlayWarped(clip, steps, target);
      CheckVector3(arrived.translation, 0.2f, 1.3f, 0.8f);
      CheckRotation(arrived.rotation, target.rotation);
   }

   // With no warping it arrives where it was authored to.
   const rtm::vqvf authored = PlayWarped(clip, {0.5f, 0.5f}, pk::SampleRootMotion(clip, 1.0f));
   CheckVector3(authored.translation, 0.0f, 1.0f, 0.5f);
}


TEST_CASE("Warping follows the clip's own movement, and spreads the rest over time", "[animation][warping]") {
   const pk::Clip clip = MakeClimb({.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f, .isRotationWarped = false});

   // The clip stands still for its first half. A wall 10 cm higher than authored is mostly made
   // up while the clip rises, rather than lifting the character while its feet are planted:
   // evenly over time would have lifted it 5 cm by halfway.
   const rtm::vqvf higher = PlayWarped(clip, std::vector<float>(10, 0.05f), Translation(0.0f, 1.1f, 0.5f));
   CHECK(rtm::vector_get_y(higher.translation) > 0.0f);
   CHECK(rtm::vector_get_y(higher.translation) < 0.01f);

   // The clip never moves sideways, so a target to the side is reached evenly over time.
   const rtm::vqvf sideways = PlayWarped(clip, std::vector<float>(10, 0.05f), Translation(0.4f, 1.0f, 0.5f));
   CHECK_THAT(rtm::vector_get_x(sideways.translation), WithinAbs(0.2f, s_Tolerance));
   // ... and the axes it does move along, with nothing to make up, are as authored.
   CheckVector3(sideways.translation, 0.2f, 0.0f, 0.0f);
}


TEST_CASE("A warp window warps only what it says", "[animation][warping]") {
   const rtm::vqvf target = Make(RotationY(1.0f), 0.0f, 2.0f, 2.0f);

   const pk::Clip turnOnly = MakeClimb({.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f, .isTranslationWarped = false});
   const rtm::vqvf turned = PlayWarped(turnOnly, {0.25f, 0.25f, 0.5f}, target);
   CheckRotation(turned.rotation, target.rotation);
   // The clip's own movement, unwarped, but forwards for the character as it turns: as high,
   // and as far, as authored.
   const float x = rtm::vector_get_x(turned.translation);
   const float z = rtm::vector_get_z(turned.translation);
   CHECK_THAT(rtm::vector_get_y(turned.translation), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(std::sqrt(x * x + z * z), WithinAbs(0.5f, s_Tolerance));
   CHECK(std::abs(x) > 0.01f);

   const pk::Clip moveOnly = MakeClimb({.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f, .isRotationWarped = false});
   const rtm::vqvf moved = PlayWarped(moveOnly, {0.25f, 0.25f, 0.5f}, target);
   CheckVector3(moved.translation, 0.0f, 2.0f, 2.0f);
   CheckRotation(moved.rotation, rtm::quat_identity());
}


TEST_CASE("Motion outside a warp window plays as authored", "[animation][warping]") {
   // The window covers only the rise's first half, from 0.5 s to 0.75 s; the rest of the rise
   // is played as authored after it.
   const pk::Clip clip = MakeClimb({.name = "Ledge", .startTime = 0.5f, .endTime = 0.75f, .isRotationWarped = false});
   const rtm::vqvf authoredAtEnd = pk::SampleRootMotion(clip, 0.75f);
   const rtm::vqvf target = Translation(0.0f, rtm::vector_get_y(authoredAtEnd.translation) + 0.2f, rtm::vector_get_z(authoredAtEnd.translation));

   // Steps that cross into the window and out of it.
   const rtm::vqvf atEnd = PlayWarped(clip, {0.4f, 0.2f, 0.15f}, target);
   CheckVector3(atEnd.translation, 0.0f, 0.7f, 0.25f);
   // After the window the clip carries on from the target as authored: another half metre up.
   const rtm::vqvf finished = PlayWarped(clip, {0.4f, 0.2f, 0.15f, 0.25f}, target);
   CheckVector3(finished.translation, 0.0f, 1.2f, 0.5f);
}


TEST_CASE("Warping follows a target that moves", "[animation][warping]") {
   const pk::Clip clip = MakeClimb({.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f, .isRotationWarped = false});
   rtm::vqvf character = rtm::vqv_identity();
   float time = 0.0f;
   for (int step = 0; step < 20; ++step) {
      // A ledge on a platform rising 5 cm each step.
      const rtm::vqvf worldTarget = Translation(0.0f, 1.0f + 0.05f * static_cast<float>(step), 0.5f);
      const float startTime = time;
      pk::AdvancePlayback(time, clip.GetDuration(), 0.05f, 1.0f, false);
      const pk::PlaybackSpan span{.startTime = startTime, .endTime = time};
      const rtm::vqvf motion = pk::WarpRootMotion(clip, clip.GetWarpWindows()[0], span, pk::GetRootMotion(clip, span), rtm::vqv_mul(worldTarget, rtm::vqv_inverse(character)));
      character = rtm::vqv_mul(motion, character);
   }
   CheckVector3(character.translation, 0.0f, 1.95f, 0.5f);
}


TEST_CASE("A clip without root motion is not warped", "[animation][warping]") {
   const pk::Clip clip(1.0f, 2, {}, {}, {}, {}, {}, {}, false, {{.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f}});
   const rtm::vqvf motion = pk::WarpRootMotion(clip, clip.GetWarpWindows()[0], {.startTime = 0.0f, .endTime = 0.5f}, rtm::vqv_identity(), Translation(1.0f, 2.0f, 3.0f));
   CheckVector3(motion.translation, 0.0f, 0.0f, 0.0f);
}


TEST_CASE("A window aimed at a contact puts that joint on the target, as the character will face", "[animation][warping]") {
   // The hand is 0.3 m to the left of the root, 0.8 m up and 0.4 m ahead of it when the window
   // ends; the target is the ledge's edge.
   pk::ClipWarpWindow window{.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f, .contactJoint = "Hand", .contactOffset = {0.3f, 0.8f, 0.4f}};
   const rtm::vqvf edge = Make(RotationY(std::numbers::pi_v<float> / 2.0f), 0.2f, 1.3f, 0.8f);

   // Turned a quarter to the left (+x forwards), the hand's offset is (0.4, 0.8, -0.3), so the
   // root ends that far short of the edge.
   const rtm::vqvf turned = PlayWarped(MakeClimb(window), {0.25f, 0.25f, 0.5f}, edge);
   CheckVector3(turned.translation, 0.2f - 0.4f, 1.3f - 0.8f, 0.8f + 0.3f);
   CheckRotation(turned.rotation, edge.rotation);

   // Not turned, the character faces as the clip has it, straight ahead.
   window.isRotationWarped = false;
   const rtm::vqvf straight = PlayWarped(MakeClimb(window), {0.25f, 0.25f, 0.5f}, edge);
   CheckVector3(straight.translation, 0.2f - 0.3f, 1.3f - 0.8f, 0.8f - 0.4f);
   CheckRotation(straight.rotation, rtm::quat_identity());
}


TEST_CASE("A mirrored clip's window lands the other side's contact on the target", "[animation][warping][mirror]") {
   // A clip stepping up and to its right (-x), its left hand 0.3 m to the left of the root as the
   // window ends. Mirrored, it steps to its left, and the hand is the right one, 0.3 m to the
   // right: the root ends 0.3 m to the left of the target.
   const pk::ClipWarpWindow window{.name = "Ledge", .startTime = 0.0f, .endTime = 1.0f, .isRotationWarped = false, .contactJoint = "hand_l", .contactOffset = {0.3f, 0.8f, 0.4f}};
   std::vector<rtm::vqvf> track;
   for (int frame = 0; frame <= 10; ++frame) {
      const float t = static_cast<float>(frame) / 10.0f;
      track.push_back(Translation(-0.5f * t, t, 0.5f * t));
   }
   const pk::Clip clip = MakeClip(1.0f, std::move(track), {window});
   const rtm::vqvf edge = Translation(0.2f, 1.3f, 0.8f);
   const rtm::vqvf mirrored = PlayWarped(clip, {0.25f, 0.25f, 0.5f}, edge, true);
   CheckVector3(mirrored.translation, 0.2f + 0.3f, 1.3f - 0.8f, 0.8f - 0.4f);
   const rtm::vqvf authored = PlayWarped(clip, {0.25f, 0.25f, 0.5f}, edge);
   CheckVector3(authored.translation, 0.2f - 0.3f, 1.3f - 0.8f, 0.8f - 0.4f);
}


TEST_CASE("A contact's offset is measured from the clip, where its joint is at the window's end", "[animation][warping]") {
   const pk::Skeleton skeleton({"Root", "Hand"}, {pk::NoParent, 0}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.0f, 1.0f, 0.0f)});
   // Over 1 s and 3 frames, the hand reaches up and forwards: (0, 1, 0), (0, 1.5, 0.2), (0, 2, 0.4).
   std::vector<pk::ClipJoint> joints(2);
   joints[1].translation = {.first = 0, .count = 3};
   const std::vector<rtm::vector4f> translations = {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 1.5f, 0.2f), rtm::vector_set(0.0f, 2.0f, 0.4f)};
   const auto make = [&](std::vector<pk::ClipWarpWindow> windows) {
      return pk::Clip(1.0f, 3, joints, {}, translations, {}, {}, {}, false, std::move(windows));
   };

   const pk::Clip measured = pk::MeasureWarpContacts(make({{.name = "Reach", .startTime = 0.0f, .endTime = 0.5f, .contactJoint = "Hand"}, {.name = "Plain", .startTime = 0.5f, .endTime = 1.0f}}), skeleton);
   REQUIRE(measured.GetWarpWindows().size() == 2);
   const std::array<float, 3>& offset = measured.GetWarpWindows()[0].contactOffset;
   CHECK_THAT(offset[0], WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(offset[1], WithinAbs(1.5f, s_Tolerance));
   CHECK_THAT(offset[2], WithinAbs(0.2f, s_Tolerance));
   CHECK(measured.GetWarpWindows()[1].contactOffset == std::array<float, 3>{});

   CHECK_THROWS_AS(pk::MeasureWarpContacts(make({{.name = "Reach", .startTime = 0.0f, .endTime = 0.5f, .contactJoint = "Foot"}}), skeleton), std::invalid_argument);
}
