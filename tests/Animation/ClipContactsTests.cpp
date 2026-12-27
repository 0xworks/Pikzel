#include "Pikzel/Animation/ClipContacts.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Skeleton.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


void
CheckVector3(const rtm::float3f& actual, const float x, const float y, const float z) {
   CHECK_THAT(actual.x, WithinAbs(x, s_Tolerance));
   CHECK_THAT(actual.y, WithinAbs(y, s_Tolerance));
   CHECK_THAT(actual.z, WithinAbs(z, s_Tolerance));
}


pk::Skeleton
MakeSkeleton() {
   return pk::Skeleton({"Hips", "LeftFoot"}, {pk::NoParent, 0}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.2f, 0.1f, 0.0f)});
}


// A step, over 2 s at 10 frames a second (21 frames), while root motion carries the character
// forwards along z at 1 m/s. The foot is planted at z 0 for frames 0 to 5, swings forwards at 3 m/s
// to z 1.5 by frame 10, and is planted there to the end. In model space a planted foot slides back
// under the body, as the root moves on over it.
pk::Clip
MakeStepClip() {
   constexpr uint32_t frameCount = 21;
   std::vector<rtm::vector4f> translations;
   std::vector<rtm::vqvf> rootMotion;
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      const float rootZ = 0.1f * static_cast<float>(frame);
      float footZ = 1.5f;
      if (frame <= 5) {
         footZ = 0.0f;
      } else if (frame <= 10) {
         footZ = 0.3f * static_cast<float>(frame - 5);
      }
      translations.push_back(rtm::vector_set(0.2f, 0.1f, footZ - rootZ));
      rootMotion.push_back(Translation(0.0f, 0.0f, rootZ));
   }
   std::vector<pk::ClipJoint> joints(2);
   joints[1].translation = {.first = 0, .count = frameCount};
   return pk::Clip(2.0f, frameCount, std::move(joints), {}, std::move(translations), {}, std::move(rootMotion));
}

}


TEST_CASE("A foot is planted while it stays put in the clip's world, however the root moves over it", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeStepClip();
   const std::vector<uint16_t> joints = {1};

   const std::vector<pk::ClipContact> contacts = pk::FindClipContacts(clip, skeleton, joints);

   // From the frame it lands on to the last before it lifts.
   REQUIRE(contacts.size() == 2);
   CHECK(contacts[0].joint == 1);
   CHECK(contacts[0].startFrame == 0);
   CHECK(contacts[0].endFrame == 5);
   CHECK_THAT(contacts[0].endTime, WithinAbs(0.5f, s_Tolerance));
   CheckVector3(contacts[0].position, 0.2f, 0.1f, 0.0f);
   CheckVector3(contacts[0].rootOffset, 0.2f, 0.1f, 0.0f);

   CHECK(contacts[1].startFrame == 10);
   CHECK(contacts[1].endFrame == 20);
   CHECK_THAT(contacts[1].startTime, WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(contacts[1].endTime, WithinAbs(2.0f, s_Tolerance));
   // Landed at z 1.5 in the clip's world, with the root at 1.0 by then: 0.5 m ahead of it.
   CheckVector3(contacts[1].position, 0.2f, 0.1f, 1.5f);
   CheckVector3(contacts[1].rootOffset, 0.2f, 0.1f, 0.5f);
   CHECK_THAT(contacts[1].slide, WithinAbs(0.0f, s_Tolerance));
}


TEST_CASE("A contact must last long enough, and be slow enough, to count", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeStepClip();
   const std::vector<uint16_t> joints = {1};

   // The first plant lasts 0.5 s, the second 1 s.
   const std::vector<pk::ClipContact> longOnly = pk::FindClipContacts(clip, skeleton, joints, {.minDuration = 0.6f});
   REQUIRE(longOnly.size() == 1);
   CHECK(longOnly[0].startFrame == 10);

   // The swing is at 3 m/s: allowed 4 m/s, the foot is planted throughout, and slides the whole
   // stride.
   const std::vector<pk::ClipContact> looser = pk::FindClipContacts(clip, skeleton, joints, {.maxSpeed = 4.0f});
   REQUIRE(looser.size() == 1);
   CHECK(looser[0].endFrame == 20);
   CHECK_THAT(looser[0].slide, WithinAbs(1.5f, s_Tolerance));
}


TEST_CASE("Finding contacts checks the clip suits the skeleton and the joints are its", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeStepClip();
   const std::vector<uint16_t> missing = {2};
   CHECK_THROWS_AS(pk::FindClipContacts(clip, skeleton, missing), std::invalid_argument);

   const pk::Skeleton other({"Only"}, {pk::NoParent}, {Translation(0.0f, 0.0f, 0.0f)});
   const std::vector<uint16_t> none;
   CHECK_THROWS_AS(pk::FindClipContacts(clip, other, none), std::invalid_argument);
}


TEST_CASE("Hands, feet and toes are likely contacts, but not the fingers of a hand", "[animation][clip]") {
   const std::vector<std::string> names = {"Hips", "LeftUpLeg", "LeftFoot", "LeftToeBase", "LeftToe_End", "Spine", "LeftHand", "LeftHandIndex1", "hand_r", "index_01_r", "foot_r", "ball_r"};
   const std::vector<uint16_t> parents = {pk::NoParent, 0, 1, 2, 3, 0, 5, 6, 5, 8, 0, 10};
   const pk::Skeleton skeleton(names, parents, std::vector<rtm::vqvf>(names.size(), Translation(0.0f, 0.0f, 0.0f)));

   CHECK(pk::FindLikelyContactJoints(skeleton) == std::vector<uint16_t>{2, 3, 6, 8, 10, 11});
}


TEST_CASE("A hand creeping up a ledge is planted, as long as it holds its place across it", "[animation][clip]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   // Over 1 s at 10 frames a second, the joint rises 5 cm a frame (0.5 m/s), and stays put across
   // the ground.
   constexpr uint32_t frameCount = 11;
   std::vector<rtm::vector4f> translations;
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      translations.push_back(rtm::vector_set(0.2f, 1.0f + 0.05f * static_cast<float>(frame), 0.5f));
   }
   std::vector<pk::ClipJoint> joints(2);
   joints[1].translation = {.first = 0, .count = frameCount};
   const pk::Clip clip(1.0f, frameCount, std::move(joints), {}, std::move(translations), {});
   const std::vector<uint16_t> watched = {1};

   const std::vector<pk::ClipContact> contacts = pk::FindClipContacts(clip, skeleton, watched);
   REQUIRE(contacts.size() == 1);
   CHECK(contacts[0].startFrame == 0);
   CHECK(contacts[0].endFrame == 10);
   CHECK_THAT(contacts[0].slide, WithinAbs(0.5f, s_Tolerance));

   const std::vector<pk::JointPathFrame> path = pk::MeasureJointPath(clip, skeleton, 1);
   REQUIRE(path.size() == frameCount);
   CHECK_THAT(path[5].speed, WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(path[5].verticalSpeed, WithinAbs(0.5f, s_Tolerance));

   CHECK(pk::FindClipContacts(clip, skeleton, watched, {.maxVerticalSpeed = 0.4f}).empty());
}


TEST_CASE("Feet are given a plant curve that is 1 in their contacts, with a ramp either side", "[animation][clip][curves]") {
   const std::vector<pk::ClipCurve> curves = pk::MakeFootPlantCurves(MakeStepClip(), MakeSkeleton());
   REQUIRE(curves.size() == 1);
   CHECK(curves[0].name == "LeftFootPlant");
   REQUIRE(curves[0].values.size() == 21);
   // Planted for frames 0 to 5 and 10 to 20, each frame as long as the ramp.
   for (uint32_t frame = 0; frame < 21; ++frame) {
      CAPTURE(frame);
      CHECK_THAT(curves[0].values[frame], WithinAbs(frame <= 5 || frame >= 10 ? 1.0f : 0.0f, 1e-4f));
   }

   // A foot that is not a left or right one is named for its joint, and one that never comes to
   // rest has no curve.
   const pk::Skeleton hind({"Hips", "HindFoot.L"}, {pk::NoParent, 0}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.2f, 0.1f, 0.0f)});
   const std::vector<pk::ClipCurve> hindCurves = pk::MakeFootPlantCurves(MakeStepClip(), hind);
   REQUIRE(hindCurves.size() == 1);
   CHECK(hindCurves[0].name == "Plant_HindFoot.L");
   CHECK(pk::MakeFootPlantCurves(MakeStepClip(), MakeSkeleton(), {.maxSpeed = 0.0f}).empty());
}


TEST_CASE("A contact cut in two by a clip's ends counts as one", "[animation][clip][curves]") {
   // Six frames at 30 a second: planted for the first two and the last three, 1/30 s and 2/30 s,
   // which are long enough only together.
   constexpr uint32_t frameCount = 6;
   const std::vector<rtm::vector4f> translations = {rtm::vector_zero(), rtm::vector_zero(), rtm::vector_set(0.0f, 0.0f, 1.0f), rtm::vector_zero(), rtm::vector_zero(), rtm::vector_zero()};
   std::vector<pk::ClipJoint> joints(2);
   joints[1].translation = {.first = 0, .count = frameCount};
   const pk::Clip clip(5.0f / 30.0f, frameCount, std::move(joints), {}, translations, {});
   const std::vector<pk::ClipCurve> curves = pk::MakeFootPlantCurves(clip, MakeSkeleton());
   REQUIRE(curves.size() == 1);
   CHECK(curves[0].values[0] == 1.0f);
   CHECK(curves[0].values[2] < 1.0f);
   CHECK(curves[0].values[5] == 1.0f);
   CHECK(pk::MakeFootPlantCurves(clip, MakeSkeleton(), {.minDuration = 0.15f}).empty());
}


TEST_CASE("Contacts are found in metres, y up, whatever the skeleton's own units and axes", "[animation][clip][curves]") {
   // A foot in centimetres, z up, that rises 1 m in a second, too fast to be planted, and one that
   // creeps forwards 10 cm, which is not.
   const auto isPlanted = [](const rtm::vector4f end, const rtm::vqvf& toWorld) {
      std::vector<pk::ClipJoint> joints(2);
      joints[1].translation = {.first = 0, .count = 2};
      const pk::Clip clip(1.0f, 2, std::move(joints), {}, {rtm::vector_zero(), end}, {});
      return !pk::MakeFootPlantCurves(clip, MakeSkeleton(), {.maxVerticalSpeed = 0.5f}, toWorld).empty();
   };
   const rtm::vqvf toWorld = rtm::vqv_set(rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -std::numbers::pi_v<float> / 2.0f), rtm::vector_zero(), rtm::vector_set(0.01f));
   CHECK_FALSE(isPlanted(rtm::vector_set(0.0f, 0.0f, 100.0f), toWorld));
   CHECK(isPlanted(rtm::vector_set(0.0f, 10.0f, 0.0f), toWorld));
   // 40 cm up is within the limit up or down, but would not be across the ground.
   CHECK(isPlanted(rtm::vector_set(0.0f, 0.0f, 40.0f), toWorld));
   CHECK_FALSE(isPlanted(rtm::vector_set(0.0f, 40.0f, 0.0f), toWorld));
   CHECK_FALSE(isPlanted(rtm::vector_set(0.0f, 10.0f, 0.0f), rtm::vqv_identity()));
}
