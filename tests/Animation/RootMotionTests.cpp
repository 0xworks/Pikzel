#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Playback.h"
#include "Pikzel/Animation/RootMotion.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;
constexpr float s_Pi = std::numbers::pi_v<float>;


rtm::vqvf Make(const rtm::quatf rotation, const float x, const float y, const float z) {
   return rtm::vqv_set(rotation, rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


rtm::vqvf Translation(const float x, const float y, const float z) {
   return Make(rtm::quat_identity(), x, y, z);
}


rtm::quatf RotationX(const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), angle);
}


rtm::quatf RotationY(const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), angle);
}


void CheckVector3(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}


// Whether two rotations are the same, whichever sign their quaternions have.
void CheckRotation(const rtm::quatf actual, const rtm::quatf expected) {
   CHECK_THAT(std::abs(rtm::vector_dot(rtm::quat_to_vector(actual), rtm::quat_to_vector(expected))), WithinAbs(1.0f, s_Tolerance));
}


// A clip of no joints, lasting a second, whose root track moves along z from 0 to 2 at a
// steady speed over three frames.
pk::Clip MakeWalk() {
   return pk::Clip(1.0f, 3, {}, {}, {}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.0f, 0.0f, 1.0f), Translation(0.0f, 0.0f, 2.0f)});
}

}


TEST_CASE("Root motion takes the masked movement out of a joint, from where it started", "[animation][rootmotion]") {
   // The hips start half a metre forward, walk two metres along z, and bob up and down.
   std::vector<rtm::vqvf> frames = {Translation(0.0f, 1.0f, 0.5f), Translation(0.0f, 0.9f, 1.5f), Translation(0.0f, 1.0f, 2.5f)};
   const std::vector<rtm::vqvf> parents(3, rtm::vqv_identity());

   const std::vector<rtm::vqvf> track = pk::ExtractRootMotion(frames, parents, {});

   // The root track is how far the hips moved along x and z since the first frame.
   REQUIRE(track.size() == 3);
   CheckVector3(track[0].translation, 0.0f, 0.0f, 0.0f);
   CheckVector3(track[1].translation, 0.0f, 0.0f, 1.0f);
   CheckVector3(track[2].translation, 0.0f, 0.0f, 2.0f);
   // The hips keep where they started, and their bob, but no longer go anywhere.
   CheckVector3(frames[0].translation, 0.0f, 1.0f, 0.5f);
   CheckVector3(frames[1].translation, 0.0f, 0.9f, 0.5f);
   CheckVector3(frames[2].translation, 0.0f, 1.0f, 0.5f);
}


TEST_CASE("Root motion takes the yaw out of a joint, and leaves the rest of its rotation", "[animation][rootmotion]") {
   // A root joint lying on its back (a quarter turn about x, as rigs exported from z-up tools
   // often are) that turns a quarter turn to the left about the model's up axis.
   const rtm::quatf lying = RotationX(-s_Pi / 2.0f);
   std::vector<rtm::vqvf> frames = {Make(lying, 0.0f, 0.0f, 0.0f), Make(rtm::quat_mul(lying, RotationY(s_Pi / 2.0f)), 0.0f, 0.0f, 0.0f)};
   const std::vector<rtm::vqvf> parents(2, rtm::vqv_identity());

   const std::vector<rtm::vqvf> track = pk::ExtractRootMotion(frames, parents, {});

   REQUIRE(track.size() == 2);
   CheckRotation(track[0].rotation, rtm::quat_identity());
   CheckRotation(track[1].rotation, RotationY(s_Pi / 2.0f));
   // Relative to the character, the joint lies as it did.
   CheckRotation(frames[0].rotation, lying);
   CheckRotation(frames[1].rotation, lying);
}


TEST_CASE("Root motion is measured in model space, and the joint rewritten relative to its parent", "[animation][rootmotion]") {
   // The parent is turned a quarter turn about y, so the joint moving along its own x moves
   // along the model's -z.
   std::vector<rtm::vqvf> frames = {Translation(0.0f, 0.0f, 0.0f), Translation(2.0f, 0.0f, 0.0f)};
   const std::vector<rtm::vqvf> parents(2, Make(RotationY(s_Pi / 2.0f), 0.0f, 1.0f, 0.0f));

   const std::vector<rtm::vqvf> track = pk::ExtractRootMotion(frames, parents, {.rotation = pk::RootMotionRotation::None});

   REQUIRE(track.size() == 2);
   CheckVector3(track[1].translation, 0.0f, 0.0f, -2.0f);
   CheckVector3(frames[1].translation, 0.0f, 0.0f, 0.0f);
}


TEST_CASE("Root motion with nothing masked leaves the joint alone", "[animation][rootmotion]") {
   std::vector<rtm::vqvf> frames = {Translation(0.0f, 0.0f, 0.0f), Make(RotationY(1.0f), 1.0f, 2.0f, 3.0f)};
   const std::vector<rtm::vqvf> original = frames;
   const std::vector<rtm::vqvf> parents(2, rtm::vqv_identity());

   const std::vector<rtm::vqvf> track = pk::ExtractRootMotion(frames, parents, {.translationAxes = {false, false, false}, .rotation = pk::RootMotionRotation::None});

   CheckVector3(track[1].translation, 0.0f, 0.0f, 0.0f);
   CheckRotation(track[1].rotation, rtm::quat_identity());
   CheckVector3(frames[1].translation, 1.0f, 2.0f, 3.0f);
   CheckRotation(frames[1].rotation, original[1].rotation);
}


TEST_CASE("Clips check their root track, and sample it between frames", "[animation][rootmotion]") {
   CHECK_THROWS_AS(pk::Clip(1.0f, 3, {}, {}, {}, {}, {rtm::vqv_identity()}), std::invalid_argument);

   const pk::Clip walk = MakeWalk();
   CHECK(walk.HasRootMotion());
   CheckVector3(pk::SampleRootMotion(walk, 0.25f).translation, 0.0f, 0.0f, 0.5f);
   CheckVector3(pk::SampleRootMotion(walk, 2.0f).translation, 0.0f, 0.0f, 2.0f);
   // A clip without a root track does not move.
   CheckVector3(pk::SampleRootMotion(pk::Clip(1.0f, 3, {}, {}, {}, {}), 0.5f).translation, 0.0f, 0.0f, 0.0f);
}


TEST_CASE("Root motion over a span follows the root track", "[animation][rootmotion]") {
   const pk::Clip walk = MakeWalk();
   CheckVector3(pk::GetRootMotion(walk, {.startTime = 0.25f, .endTime = 0.75f}).translation, 0.0f, 0.0f, 1.0f);
   // A span that goes nowhere, such as the first after scrubbing, moves nothing.
   CheckVector3(pk::GetRootMotion(walk, {.startTime = 0.75f, .endTime = 0.75f}).translation, 0.0f, 0.0f, 0.0f);
   // Backwards, without wrapping, is just the other way.
   CheckVector3(pk::GetRootMotion(walk, {.startTime = 0.75f, .endTime = 0.25f, .isBackwards = true}).translation, 0.0f, 0.0f, -1.0f);
}


TEST_CASE("Root motion carries on across loops rather than jumping back", "[animation][rootmotion]") {
   const pk::Clip walk = MakeWalk();
   // From 0.75 to the end is half a metre, and from the start to 0.25 another half.
   CheckVector3(pk::GetRootMotion(walk, {.startTime = 0.75f, .endTime = 0.25f, .loopCount = 1}).translation, 0.0f, 0.0f, 1.0f);
   // Three loops add two whole clips of two metres in between.
   CheckVector3(pk::GetRootMotion(walk, {.startTime = 0.75f, .endTime = 0.25f, .loopCount = 3}).translation, 0.0f, 0.0f, 5.0f);
   // Backwards from 0.25 round to 0.75 is the same distance the other way.
   CheckVector3(pk::GetRootMotion(walk, {.startTime = 0.25f, .endTime = 0.75f, .loopCount = 1, .isBackwards = true}).translation, 0.0f, 0.0f, -1.0f);
}


TEST_CASE("Root motion over loops turns with the character", "[animation][rootmotion]") {
   // Each loop walks a metre forwards while turning a quarter turn to the left, which takes
   // +z (forwards) to +x.
   const pk::Clip turn(1.0f, 2, {}, {}, {}, {}, {rtm::vqv_identity(), Make(RotationY(s_Pi / 2.0f), 0.0f, 0.0f, 1.0f)});

   // The second loop walks forwards from where the first left it, which is now along x.
   const rtm::vqvf motion = pk::GetRootMotion(turn, {.startTime = 0.0f, .endTime = 0.0f, .loopCount = 2});
   CheckVector3(motion.translation, 1.0f, 0.0f, 1.0f);
   CheckRotation(motion.rotation, RotationY(s_Pi));

   // Root motion is relative to where the character was: from halfway, having turned an
   // eighth of a turn, the second half's movement is seen from that direction.
   const rtm::vqvf half = pk::GetRootMotion(turn, {.startTime = 0.5f, .endTime = 1.0f});
   CheckRotation(half.rotation, RotationY(s_Pi / 4.0f));
   const float length = static_cast<float>(rtm::vector_length3(half.translation));
   CHECK_THAT(length, WithinAbs(0.5f, s_Tolerance));
}


TEST_CASE("Root motion velocity is how far the clip goes over its duration", "[animation][rootmotion]") {
   // Two metres in a second.
   CheckVector3(pk::GetRootMotionVelocity(MakeWalk()), 0.0f, 0.0f, 2.0f);

   // A metre sideways in two seconds, as a strafe.
   const pk::Clip strafe(2.0f, 2, {}, {}, {}, {}, {rtm::vqv_identity(), Translation(-1.0f, 0.0f, 0.0f)});
   CheckVector3(pk::GetRootMotionVelocity(strafe), -0.5f, 0.0f, 0.0f);

   // A clip with no root track stands still.
   const pk::Clip still(1.0f, 2, {}, {}, {}, {});
   CheckVector3(pk::GetRootMotionVelocity(still), 0.0f, 0.0f, 0.0f);
}
