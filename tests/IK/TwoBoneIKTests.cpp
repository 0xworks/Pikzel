#include "Pikzel/IK/TwoBoneIK.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cmath>
#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;
using IKTest::AxisAngle;
using IKTest::CheckNear;
using IKTest::CheckRotationNear;
using IKTest::Joint;

namespace {

// An arm bent at the elbow, in the XY plane: shoulder at the origin, elbow up and out, hand
// out along X. Both bones are 1 long.
std::array<rtm::vqvf, 3> MakeBentArm() {
   return {Joint(0.0f, 0.0f, 0.0f), Joint(0.6f, 0.8f, 0.0f), Joint(1.2f, 0.0f, 0.0f)};
}


// The bone lengths must never change, whatever the solve does.
void CheckLengths(const std::array<rtm::vqvf, 3>& arm) {
   CHECK_THAT(rtm::vector_distance3(arm[0].translation, arm[1].translation), WithinAbs(1.0f, 1e-4f));
   CHECK_THAT(rtm::vector_distance3(arm[1].translation, arm[2].translation), WithinAbs(1.0f, 1e-4f));
}

}


TEST_CASE("Two-bone IK puts the end of the limb on a target in reach", "[ik][twobone]") {
   std::array<rtm::vqvf, 3> arm = MakeBentArm();
   const rtm::vector4f target = rtm::vector_set(0.3f, 1.2f, 0.5f);
   const pk::IKResult result = pk::SolveTwoBoneIK(arm, {.target = target});
   CHECK(result.isReached);
   CHECK(result.error <= 1e-3f);
   CHECK(result.iterations == 0);
   CheckNear(arm[2].translation, target, 1e-3f);
   CheckNear(arm[0].translation, rtm::vector_zero());
   CheckLengths(arm);
}


TEST_CASE("Two-bone IK straightens the limb towards a target out of reach", "[ik][twobone]") {
   std::array<rtm::vqvf, 3> arm = MakeBentArm();
   const pk::IKResult result = pk::SolveTwoBoneIK(arm, {.target = rtm::vector_set(0.0f, 5.0f, 0.0f)});
   CHECK_FALSE(result.isReached);
   CHECK_THAT(result.error, WithinAbs(3.0f, 1e-2f));
   // Nearly straight, pointing at the target (a hair short of straight, by design).
   CheckNear(arm[2].translation, rtm::vector_set(0.0f, 2.0f, 0.0f), 1e-2f);
   CHECK(rtm::vector_get_y(arm[1].translation) > 0.99f);
   CheckLengths(arm);
}


TEST_CASE("Two-bone IK folds the limb for a target too close", "[ik][twobone]") {
   std::array<rtm::vqvf, 3> arm = {Joint(0.0f, 0.0f, 0.0f), Joint(0.6f, 0.8f, 0.0f), Joint(1.2f, 0.0f, 0.0f)};
   // Bones of 1 and 1 reach anything from 0 to 2 away; a target almost on the shoulder is
   // reached by folding the limb nearly shut.
   const rtm::vector4f target = rtm::vector_set(0.05f, 0.0f, 0.0f);
   const pk::IKResult result = pk::SolveTwoBoneIK(arm, {.target = target});
   CheckNear(arm[2].translation, target, 1e-2f);
   CHECK(result.error < 1e-2f);
   CheckLengths(arm);
}


TEST_CASE("Two-bone IK bends the middle joint towards the pole", "[ik][twobone]") {
   std::array<rtm::vqvf, 3> arm = MakeBentArm();
   const rtm::vector4f target = rtm::vector_set(1.5f, 0.0f, 0.0f);
   const pk::IKResult result = pk::SolveTwoBoneIK(arm, {.target = target, .pole = rtm::vector_set(0.75f, 0.0f, 5.0f)});
   CHECK(result.isReached);
   CheckNear(arm[2].translation, target, 1e-3f);
   // The elbow is out of the line from shoulder to target, towards +Z, and in the plane through
   // them and the pole.
   CHECK(rtm::vector_get_z(arm[1].translation) > 0.5f);
   CHECK_THAT(rtm::vector_get_y(arm[1].translation), WithinAbs(0.0f, 1e-3f));
   CheckLengths(arm);

   // Without a pole, the bend the pose had is kept: the elbow stays on the +Y side.
   std::array<rtm::vqvf, 3> unpoled = MakeBentArm();
   pk::SolveTwoBoneIK(unpoled, {.target = target});
   CHECK(rtm::vector_get_y(unpoled[1].translation) > 0.5f);
   CHECK_THAT(rtm::vector_get_z(unpoled[1].translation), WithinAbs(0.0f, 1e-3f));
}


TEST_CASE("Two-bone IK bends a straight limb about its rest bend axis, not at random", "[ik][twobone]") {
   const rtm::vector4f target = rtm::vector_set(1.0f, 0.0f, 0.0f);
   const auto solveStraight = [&](const rtm::vector4f& restBendAxis) {
      // Straight along X, the elbow turned a quarter turn about X, so the rest axis must be turned
      // by the middle joint's rotation to be used.
      std::array<rtm::vqvf, 3> arm = {Joint(0.0f, 0.0f, 0.0f), Joint(1.0f, 0.0f, 0.0f, AxisAngle(1.0f, 0.0f, 0.0f, std::numbers::pi_v<float> / 2.0f)), Joint(2.0f, 0.0f, 0.0f)};
      const pk::IKResult result = pk::SolveTwoBoneIK(arm, {.target = target, .restBendAxis = restBendAxis});
      CHECK(result.isReached);
      CheckLengths(arm);
      return arm[1].translation;
   };
   // B's local Z, turned a quarter about X, is model -Y; bending about it (right hand rule, from
   // A to B) swings the elbow one way, and bending about local -Z the other.
   const rtm::vector4f elbow = solveStraight(rtm::vector_set(0.0f, 0.0f, 1.0f));
   const rtm::vector4f mirrored = solveStraight(rtm::vector_set(0.0f, 0.0f, -1.0f));
   CHECK(std::abs(rtm::vector_get_z(elbow)) > 0.5f);
   CHECK_THAT(rtm::vector_get_y(elbow), WithinAbs(0.0f, 1e-3f));
   CheckNear(mirrored, rtm::vector_set(rtm::vector_get_x(elbow), 0.0f, -rtm::vector_get_z(elbow)), 1e-3f);
   // The same input gives the same answer every time.
   CheckNear(solveStraight(rtm::vector_set(0.0f, 0.0f, 1.0f)), elbow, 0.0f);
}


TEST_CASE("Two-bone IK keeps the end joint's rotation relative to the limb, or matches the target's", "[ik][twobone]") {
   const rtm::vector4f target = rtm::vector_set(0.3f, 1.2f, 0.5f);
   std::array<rtm::vqvf, 3> arm = MakeBentArm();
   arm[2].rotation = AxisAngle(0.0f, 1.0f, 0.0f, 0.3f);
   const rtm::quatf relativeBefore = rtm::quat_mul(arm[2].rotation, rtm::quat_conjugate(arm[1].rotation));
   pk::SolveTwoBoneIK(arm, {.target = target});
   CheckRotationNear(rtm::quat_mul(arm[2].rotation, rtm::quat_conjugate(arm[1].rotation)), relativeBefore);

   const rtm::quatf grip = AxisAngle(1.0f, 2.0f, 3.0f, 1.1f);
   std::array<rtm::vqvf, 3> gripping = MakeBentArm();
   pk::SolveTwoBoneIK(gripping, {.target = target, .targetRotation = grip});
   CheckRotationNear(gripping[2].rotation, grip);
   CheckNear(gripping[2].translation, target, 1e-3f);

   // At half weight, halfway between the two.
   std::array<rtm::vqvf, 3> half = MakeBentArm();
   pk::SolveTwoBoneIK(half, {.target = target, .targetRotation = grip, .targetRotationWeight = 0.5f});
   const float toGrip = std::abs(rtm::quat_dot(half[2].rotation, grip));
   CHECK(toGrip < 0.9999f);
   CHECK(toGrip > std::abs(rtm::quat_dot(arm[2].rotation, grip)));
}


TEST_CASE("Two-bone IK leaves a limb with a bone of no length as it is", "[ik][twobone]") {
   std::array<rtm::vqvf, 3> arm = {Joint(0.0f, 0.0f, 0.0f), Joint(0.0f, 0.0f, 0.0f), Joint(1.0f, 0.0f, 0.0f)};
   const pk::IKResult result = pk::SolveTwoBoneIK(arm, {.target = rtm::vector_set(0.0f, 1.0f, 0.0f)});
   CHECK_FALSE(result.isReached);
   CheckNear(arm[2].translation, rtm::vector_set(1.0f, 0.0f, 0.0f));
}
