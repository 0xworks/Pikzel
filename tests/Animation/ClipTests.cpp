#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Skeleton.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


rtm::quatf
RotationZ(const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), angle);
}


// Three joints: a root at (0, 1, 0), and two children, each with its rest pose.
pk::Skeleton
MakeSkeleton() {
   return pk::Skeleton({"Root", "Arm", "Hand"}, {pk::NoParent, 0, 1}, {Translation(0.0f, 1.0f, 0.0f), Translation(1.0f, 0.0f, 0.0f), Translation(0.5f, 0.0f, 0.0f)});
}


// A clip of three frames over 2 seconds (frames at 0, 1 and 2 s) for MakeSkeleton:
//  - the root's translation moves along x, 0, 2, 4;
//  - the arm's rotation turns about z, 0, a quarter turn, a half turn; its scale is a
//    constant 2;
//  - the hand is not animated.
pk::Clip
MakeClip() {
   const float pi = std::numbers::pi_v<float>;
   std::vector<pk::ClipJoint> joints(3);
   joints[0].translation = {.first = 0, .count = 3};
   joints[1].rotation = {.first = 0, .count = 3};
   joints[1].scale = {.first = 0, .count = 1};
   return pk::Clip(
      2.0f,
      3,
      std::move(joints),
      {RotationZ(0.0f), RotationZ(pi / 2.0f), RotationZ(pi)},
      {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(4.0f, 1.0f, 0.0f)},
      {rtm::vector_set(2.0f)}
   );
}


void
CheckVector3(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}


// The angle a rotation about z turns by, whichever sign the quaternion has.
float
GetAngleZ(const rtm::quatf rotation) {
   const float sign = rtm::quat_get_w(rotation) < 0.0f ? -1.0f : 1.0f;
   return 2.0f * std::atan2(sign * rtm::quat_get_z(rotation), sign * rtm::quat_get_w(rotation));
}

}


TEST_CASE("Clips check their frames and tracks", "[animation][clip]") {
   const auto make = [](const float duration, const uint32_t frameCount, const pk::ClipTrack track, const std::size_t translationCount) {
      std::vector<pk::ClipJoint> joints(1);
      joints[0].translation = track;
      return pk::Clip(duration, frameCount, std::move(joints), {}, std::vector<rtm::vector4f>(translationCount, rtm::vector_zero()), {});
   };

   CHECK_NOTHROW(make(1.0f, 3, {.first = 0, .count = 3}, 3));
   CHECK_NOTHROW(make(1.0f, 3, {.first = 2, .count = 1}, 3));
   CHECK_NOTHROW(make(0.0f, 1, {.first = 0, .count = 1}, 1));
   // No frames; durations that do not suit the frame count.
   CHECK_THROWS_AS(make(1.0f, 0, {}, 0), std::invalid_argument);
   CHECK_THROWS_AS(make(1.0f, 1, {}, 0), std::invalid_argument);
   CHECK_THROWS_AS(make(0.0f, 3, {}, 0), std::invalid_argument);
   CHECK_THROWS_AS(make(-1.0f, 3, {}, 0), std::invalid_argument);
   CHECK_THROWS_AS(make(NAN, 3, {}, 0), std::invalid_argument);
   // A track neither constant nor one value per frame, and one reading past its array.
   CHECK_THROWS_AS(make(1.0f, 3, {.first = 0, .count = 2}, 3), std::invalid_argument);
   CHECK_THROWS_AS(make(1.0f, 3, {.first = 1, .count = 3}, 3), std::invalid_argument);
}


TEST_CASE("Sampling a clip is exact at its frames", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   std::vector<rtm::vqvf> pose(3);

   pk::SampleClip(clip, skeleton, 1.0f, pose);
   CheckVector3(pose[0].translation, 2.0f, 1.0f, 0.0f);
   CHECK_THAT(GetAngleZ(pose[1].rotation), WithinAbs(std::numbers::pi_v<float> / 2.0f, s_Tolerance));

   pk::SampleClip(clip, skeleton, 2.0f, pose);
   CheckVector3(pose[0].translation, 4.0f, 1.0f, 0.0f);
}


TEST_CASE("Sampling a clip interpolates between frames", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   std::vector<rtm::vqvf> pose(3);

   pk::SampleClip(clip, skeleton, 0.5f, pose);
   CheckVector3(pose[0].translation, 1.0f, 1.0f, 0.0f);
   // Normalized linear interpolation of rotations halfway between two frames is exact.
   CHECK_THAT(GetAngleZ(pose[1].rotation), WithinAbs(std::numbers::pi_v<float> / 4.0f, s_Tolerance));
   CHECK(rtm::quat_is_normalized(pose[1].rotation));

   pk::SampleClip(clip, skeleton, 1.5f, pose);
   CheckVector3(pose[0].translation, 3.0f, 1.0f, 0.0f);
   CHECK_THAT(GetAngleZ(pose[1].rotation), WithinAbs(3.0f * std::numbers::pi_v<float> / 4.0f, s_Tolerance));
}


TEST_CASE("Sampling a clip keeps the rest pose where the clip does not animate", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   // Garbage in the pose beforehand must not survive: sampling starts from the rest pose.
   std::vector<rtm::vqvf> pose(3, Translation(9.0f, 9.0f, 9.0f));

   pk::SampleClip(clip, skeleton, 0.7f, pose);
   // The arm's translation and the whole hand are not animated.
   CheckVector3(pose[1].translation, 1.0f, 0.0f, 0.0f);
   CheckVector3(pose[2].translation, 0.5f, 0.0f, 0.0f);
   CheckVector3(pose[2].scale, 1.0f, 1.0f, 1.0f);
   // The root's rotation and scale are not animated either.
   CheckVector3(pose[0].scale, 1.0f, 1.0f, 1.0f);
   // A constant track holds its one value at every time.
   CheckVector3(pose[1].scale, 2.0f, 2.0f, 2.0f);
}


TEST_CASE("Sampling a clip outside its duration clamps to its ends", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   std::vector<rtm::vqvf> pose(3);

   pk::SampleClip(clip, skeleton, -1.0f, pose);
   CheckVector3(pose[0].translation, 0.0f, 1.0f, 0.0f);
   pk::SampleClip(clip, skeleton, 5.0f, pose);
   CheckVector3(pose[0].translation, 4.0f, 1.0f, 0.0f);
}


TEST_CASE("Sampling a clip interpolates rotations the shorter way round", "[animation][clip]") {
   // The second frame is stored as -q, which is the same rotation as q. Interpolating the
   // stored values directly would swing through a full turn.
   const pk::Skeleton skeleton({"Joint"}, {pk::NoParent}, {Translation(0.0f, 0.0f, 0.0f)});
   std::vector<pk::ClipJoint> joints(1);
   joints[0].rotation = {.first = 0, .count = 2};
   const float tenDegrees = std::numbers::pi_v<float> / 18.0f;
   const pk::Clip clip(1.0f, 2, std::move(joints), {RotationZ(0.0f), rtm::quat_neg(RotationZ(2.0f * tenDegrees))}, {}, {});
   std::vector<rtm::vqvf> pose(1);

   pk::SampleClip(clip, skeleton, 0.5f, pose);
   CHECK_THAT(GetAngleZ(pose[0].rotation), WithinAbs(tenDegrees, s_Tolerance));
}


TEST_CASE("Sampling a clip for a skeleton of another size is refused", "[animation][clip]") {
   const pk::Skeleton skeleton({"Joint"}, {pk::NoParent}, {Translation(0.0f, 0.0f, 0.0f)});
   std::vector<rtm::vqvf> pose(3);
   CHECK_THROWS_AS(pk::SampleClip(MakeClip(), skeleton, 0.0f, pose), std::invalid_argument);
}


TEST_CASE("An additive clip, added to its reference pose, gives the clip back", "[animation][clip][additive]") {
   const float pi = std::numbers::pi_v<float>;
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   // A reference pose unlike the rest pose: the root moved, and the arm turned and scaled.
   std::vector<rtm::vqvf> reference(skeleton.GetRestPose().begin(), skeleton.GetRestPose().end());
   reference[0] = Translation(1.0f, 1.0f, 0.0f);
   reference[1] = rtm::vqv_set(RotationZ(pi / 4.0f), rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(4.0f));

   const pk::Clip additive = pk::MakeAdditiveClip(clip, reference);
   CHECK(additive.IsAdditive());
   CHECK_FALSE(clip.IsAdditive());
   // The tracks keep their shape: the same ranges, the root track and events as they were.
   CHECK(std::ranges::equal(additive.GetJoints(), clip.GetJoints()));
   CHECK(additive.GetDuration() == clip.GetDuration());

   // At its first frame: the root 1 back along x from the reference, the arm turned back an
   // eighth of a turn and at half the reference's scale.
   std::vector<rtm::vqvf> difference(3);
   pk::SampleClip(additive, skeleton, 0.0f, difference);
   CheckVector3(difference[0].translation, -1.0f, 0.0f, 0.0f);
   CHECK_THAT(GetAngleZ(difference[1].rotation), WithinAbs(-pi / 4.0f, s_Tolerance));
   CheckVector3(difference[1].scale, 0.5f, 0.5f, 0.5f);
   // A part the clip does not animate holds no difference: identity, not the rest pose.
   CheckVector3(difference[1].translation, 0.0f, 0.0f, 0.0f);
   CheckVector3(difference[2].translation, 0.0f, 0.0f, 0.0f);
   CHECK(rtm::quat_near_identity(difference[0].rotation));

   // Added to the reference, every animated part is the clip's own.
   for (const float time : {0.0f, 0.6f, 1.0f, 2.0f}) {
      std::vector<rtm::vqvf> pose(3);
      std::vector<rtm::vqvf> expected(3);
      pk::SampleClip(additive, skeleton, time, difference);
      pk::ApplyAdditive(reference, difference, 1.0f, {}, pose);
      pk::SampleClip(clip, skeleton, time, expected);
      CheckVector3(pose[0].translation, rtm::vector_get_x(expected[0].translation), rtm::vector_get_y(expected[0].translation), rtm::vector_get_z(expected[0].translation));
      CHECK_THAT(GetAngleZ(pose[1].rotation), WithinAbs(GetAngleZ(expected[1].rotation), 1e-4f));
      CheckVector3(pose[1].scale, 2.0f, 2.0f, 2.0f);
   }
}


TEST_CASE("Making a clip additive is refused for an additive clip or a reference of another size", "[animation][clip][additive]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   const pk::Clip additive = pk::MakeAdditiveClip(clip, skeleton.GetRestPose());
   CHECK_THROWS_AS(pk::MakeAdditiveClip(additive, skeleton.GetRestPose()), std::invalid_argument);
   CHECK_THROWS_AS(pk::MakeAdditiveClip(clip, skeleton.GetRestPose().first(2)), std::invalid_argument);
}
