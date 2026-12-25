#include "Pikzel/IK/TwoBoneIK.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <utility>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;
using IKTest::AxisAngle;
using IKTest::CheckNear;
using IKTest::CheckRotationNear;
using IKTest::Joint;

namespace {

// An arm bent at the elbow, in the XY plane: shoulder at the origin, elbow up and out, hand
// out along X. Both bones are 1 long.
std::array<rtm::vqvf, 3>
MakeBentArm() {
   return {Joint(0.0f, 0.0f, 0.0f), Joint(0.6f, 0.8f, 0.0f), Joint(1.2f, 0.0f, 0.0f)};
}


// The bone lengths must never change, whatever the solve does.
void
CheckLengths(const std::array<rtm::vqvf, 3>& arm) {
   CHECK_THAT(rtm::vector_distance3(arm[0].translation, arm[1].translation), WithinAbs(1.0f, 1e-4f));
   CHECK_THAT(rtm::vector_distance3(arm[1].translation, arm[2].translation), WithinAbs(1.0f, 1e-4f));
}


// Solves a copy of arm and checks what must hold for any limb and any target: the pose is finite,
// its rotations are of unit length, the root has not moved, the bones are as long as they were,
// the error reported is the distance left to the target, and the target is said to be reached
// only if that is within the solver's margin.
struct SolvedArm {
   std::array<rtm::vqvf, 3> arm;
   pk::IKResult result;
};

SolvedArm
SolveSoundly(const std::array<rtm::vqvf, 3>& arm, const pk::TwoBoneIKSettings& settings) {
   SolvedArm solved = {.arm = arm};
   solved.result = pk::SolveTwoBoneIK(solved.arm, settings);
   for (const rtm::vqvf& joint : solved.arm) {
      CHECK(rtm::vector_is_finite3(joint.translation));
      CHECK(rtm::quat_is_finite(joint.rotation));
      CHECK_THAT(static_cast<float>(rtm::quat_length(joint.rotation)), WithinAbs(1.0f, 1e-5f));
   }
   CheckNear(solved.arm[0].translation, arm[0].translation, 0.0f);
   for (size_t i = 0; i < 2; ++i) {
      const float before = rtm::vector_distance3(arm[i].translation, arm[i + 1].translation);
      const float after = rtm::vector_distance3(solved.arm[i].translation, solved.arm[i + 1].translation);
      CHECK_THAT(after, WithinAbs(before, 1e-6f));
   }
   CHECK_THAT(solved.result.error, WithinAbs(static_cast<float>(rtm::vector_distance3(solved.arm[2].translation, settings.target)), 1e-6f));
   if (solved.result.isReached) {
      const float reach = rtm::vector_distance3(arm[0].translation, arm[1].translation) + rtm::vector_distance3(arm[1].translation, arm[2].translation);
      CHECK(solved.result.error <= 2e-4f * reach);
   }
   return solved;
}


// An arm folded shut: the elbow out along Y, and the hand back along the same line, moved off it
// by offset.
std::array<rtm::vqvf, 3>
MakeFoldedArm(const float upper, const float lower, const float offsetX = 0.0f, const float offsetZ = 0.0f) {
   return {Joint(0.0f, 0.0f, 0.0f), Joint(0.0f, upper, 0.0f), Joint(offsetX, upper - lower, offsetZ)};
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


TEST_CASE("Two-bone IK opens a limb folded shut", "[ik][twobone]") {
   struct Fold {
      const char* name;
      std::array<rtm::vqvf, 3> arm;
      bool isExact = false;
   };
   // With equal bones the hand is on the shoulder, and with nearly equal ones so close to it that
   // the direction between them says nothing about which way the limb lies.
   const std::array folds = {
      Fold{"equal bones", MakeFoldedArm(1.0f, 1.0f), true},
      Fold{"equal bones, the hand a hair off along X", MakeFoldedArm(1.0f, 1.0f, 5e-4f, 0.0f)},
      Fold{"equal bones, the hand a hair off along Z", MakeFoldedArm(1.0f, 1.0f, 0.0f, 5e-4f)},
      Fold{"upper bone a hair longer", MakeFoldedArm(1.0f, 0.9999f, 0.0f, 5e-4f)},
      Fold{"lower bone a hair longer", MakeFoldedArm(0.9999f, 1.0f, 5e-4f, 0.0f)},
      Fold{"upper bone longer", MakeFoldedArm(1.0f, 0.7f), true},
      Fold{"lower bone longer", MakeFoldedArm(0.7f, 1.0f), true},
   };
   const std::array<std::optional<rtm::vector4f>, 4> poles = {std::nullopt, rtm::vector_set(0.0f, 0.0f, 5.0f), rtm::vector_set(-5.0f, 0.3f, 0.0f), rtm::vector_set(0.0f, 5.0f, 0.0f)};
   const std::array<std::optional<rtm::vector4f>, 4> restBendAxes = {std::nullopt, rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 0.0f, 1.0f)};
   const std::array targets = {rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.0f, 1.2f, 0.0f), rtm::vector_set(0.0f, -0.9f, 0.0f), rtm::vector_set(0.3f, -0.8f, 0.5f)};
   for (const Fold& fold : folds) {
      for (size_t pole = 0; pole < poles.size(); ++pole) {
         for (size_t rest = 0; rest < restBendAxes.size(); ++rest) {
            for (size_t target = 0; target < targets.size(); ++target) {
               INFO(fold.name << ", pole " << pole << ", rest bend axis " << rest << ", target " << target);
               const SolvedArm solved = SolveSoundly(fold.arm, {.target = targets[target], .pole = poles[pole], .restBendAxis = restBendAxes[rest]});
               // A limb a hair off a line may be turned about an axis other than the one its
               // slight bend is about, which costs up to twice the bend, 5e-4 here.
               CHECK(solved.result.error <= 1e-3f);
               if (fold.isExact) {
                  CHECK(solved.result.isReached);
               }
            }
         }
      }
      // Straightened towards a target out of reach, and as near as the bones allow to one on the
      // shoulder.
      INFO(fold.name);
      const float upper = rtm::vector_distance3(fold.arm[0].translation, fold.arm[1].translation);
      const float lower = rtm::vector_distance3(fold.arm[1].translation, fold.arm[2].translation);
      const SolvedArm tooFar = SolveSoundly(fold.arm, {.target = rtm::vector_set(0.0f, 0.0f, 5.0f)});
      CHECK_FALSE(tooFar.result.isReached);
      CHECK_THAT(tooFar.result.error, WithinAbs(5.0f - upper - lower, 1e-2f));
      const SolvedArm tooNear = SolveSoundly(fold.arm, {.target = rtm::vector_zero()});
      CHECK_THAT(tooNear.result.error, WithinAbs(std::abs(upper - lower), 1e-3f));
   }
}


TEST_CASE("Two-bone IK opens a folded limb the way its rest bend axis or its pole says", "[ik][twobone]") {
   const rtm::vector4f target = rtm::vector_set(0.0f, 0.0f, 1.0f);
   for (const auto& [upper, lower] : {std::pair{1.0f, 1.0f}, std::pair{1.0f, 0.7f}, std::pair{0.7f, 1.0f}}) {
      INFO("bones " << upper << " and " << lower);
      // A limb still folded a little short of shut shows its bend axis, X here, and must open the
      // same way as one folded right shut that is told it.
      const float bend = 0.01f;
      const std::array<rtm::vqvf, 3> nearlyShut = {Joint(0.0f, 0.0f, 0.0f), Joint(0.0f, upper, 0.0f), Joint(0.0f, upper - lower * std::cos(bend), -lower * std::sin(bend))};
      const SolvedArm expected = SolveSoundly(nearlyShut, {.target = target});
      const SolvedArm opened = SolveSoundly(MakeFoldedArm(upper, lower), {.target = target, .restBendAxis = rtm::vector_set(-1.0f, 0.0f, 0.0f)});
      CheckNear(opened.arm[1].translation, expected.arm[1].translation, 2e-2f);

      const SolvedArm poled = SolveSoundly(MakeFoldedArm(upper, lower), {.target = target, .pole = rtm::vector_set(5.0f, 0.0f, 0.5f)});
      CHECK(rtm::vector_get_x(poled.arm[1].translation) > 0.5f);
      CHECK_THAT(rtm::vector_get_y(poled.arm[1].translation), WithinAbs(0.0f, 1e-3f));
   }
}


TEST_CASE("Two-bone IK solves a limb with a tiny bone", "[ik][twobone]") {
   // Shorter than the margin the limb is held short of straight by, down to a bone that adding to
   // a position of 1 nearly loses.
   const std::array<std::optional<rtm::vector4f>, 2> poles = {std::nullopt, rtm::vector_set(0.0f, 0.0f, 5.0f)};
   for (const float tiny : {3e-4f, 1e-4f, 1e-5f, 1e-6f}) {
      for (const bool isUpperTiny : {true, false}) {
         INFO("a bone of " << tiny << ", " << (isUpperTiny ? "upper" : "lower"));
         const float upper = isUpperTiny ? tiny : 1.0f;
         const float lower = isUpperTiny ? 1.0f : tiny;
         const std::array arms = {
            std::array{Joint(0.0f, 0.0f, 0.0f), Joint(upper, 0.0f, 0.0f), Joint(upper, lower, 0.0f)},
            std::array{Joint(0.0f, 0.0f, 0.0f), Joint(upper, 0.0f, 0.0f), Joint(upper + lower, 0.0f, 0.0f)},
            MakeFoldedArm(upper, lower),
         };
         for (const std::array<rtm::vqvf, 3>& arm : arms) {
            for (const std::optional<rtm::vector4f>& pole : poles) {
               // About as far as the long bone reaches, which is all the limb can do.
               const SolvedArm reached = SolveSoundly(arm, {.target = rtm::vector_set(0.0f, 0.6f, -0.8f), .pole = pole});
               CHECK(reached.result.isReached);
               CHECK(reached.result.error <= 2e-4f);

               const SolvedArm tooFar = SolveSoundly(arm, {.target = rtm::vector_set(0.0f, 3.0f, 0.0f), .pole = pole});
               CHECK_FALSE(tooFar.result.isReached);
               CHECK_THAT(tooFar.result.error, WithinAbs(2.0f, 1e-3f));

               const SolvedArm tooNear = SolveSoundly(arm, {.target = rtm::vector_zero(), .pole = pole});
               CHECK_FALSE(tooNear.result.isReached);
               CHECK_THAT(tooNear.result.error, WithinAbs(1.0f, 1e-3f));
            }
         }
      }
   }
}


TEST_CASE("Two-bone IK folds the limb for a target on its first joint", "[ik][twobone]") {
   const std::array<rtm::vqvf, 3> straight = {Joint(0.0f, 0.0f, 0.0f), Joint(1.0f, 0.0f, 0.0f), Joint(2.0f, 0.0f, 0.0f)};
   const std::array<std::optional<rtm::vector4f>, 3> poles = {std::nullopt, rtm::vector_set(0.0f, 0.0f, 5.0f), rtm::vector_set(0.0f, 0.0f, 0.0f)};
   for (const std::array<rtm::vqvf, 3>& arm : {MakeBentArm(), straight}) {
      for (const std::optional<rtm::vector4f>& pole : poles) {
         const SolvedArm solved = SolveSoundly(arm, {.target = rtm::vector_zero(), .pole = pole, .targetRotation = AxisAngle(1.0f, 2.0f, 3.0f, 1.1f)});
         CHECK(solved.result.error < 1e-3f);
      }
   }
}


TEST_CASE("Two-bone IK treats a bone too short to have a direction as having no length", "[ik][twobone]") {
   for (const float length : {0.0f, 1e-20f, 1e-10f}) {
      INFO("a bone of " << length);
      const std::array<rtm::vqvf, 3> arm = {Joint(0.0f, 0.0f, 0.0f), Joint(length, 0.0f, 0.0f), Joint(length, 1.0f, 0.0f)};
      const SolvedArm away = SolveSoundly(arm, {.target = rtm::vector_set(1.0f, 0.0f, 0.0f)});
      CHECK_FALSE(away.result.isReached);
      CheckNear(away.arm[2].translation, arm[2].translation, 0.0f);
      // Left as it is, but already there.
      const SolvedArm there = SolveSoundly(arm, {.target = arm[2].translation});
      CHECK(there.result.isReached);
      CHECK(there.result.error == 0.0f);
   }
   const std::array<rtm::vqvf, 3> collapsed = {Joint(0.0f, 0.0f, 0.0f), Joint(1e-20f, 0.0f, 0.0f), Joint(1e-20f, 1e-20f, 0.0f)};
   CHECK_FALSE(SolveSoundly(collapsed, {.target = rtm::vector_set(1.0f, 0.0f, 0.0f)}).result.isReached);
}
