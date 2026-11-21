#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/IKMath.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cstdint>
#include <numbers>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;
using IKTest::AxisAngle;
using IKTest::CheckNear;
using IKTest::CheckRotationNear;

namespace {

constexpr float s_Tolerance = 1e-5f;

// Hips, a spine of two joints, and two arms off the second: 0 Hips, 1 Spine, 2 Chest, 3 LeftArm,
// 4 LeftHand, 5 RightArm.
constexpr std::array<uint16_t, 6> s_Parents = {pk::NoParent, 0, 1, 2, 3, 2};


// A pose of s_Parents with a rotation and a non-uniform scale on most joints, so that combining
// transforms in a different order than LocalToModel would show.
std::vector<rtm::vqvf>
MakeTwistedPose() {
   return {
      rtm::vqv_set(AxisAngle(0.0f, 1.0f, 0.0f, 0.4f), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f, 2.0f, 1.0f)),
      rtm::vqv_set(AxisAngle(1.0f, 0.0f, 0.0f, 0.3f), rtm::vector_set(0.0f, 0.2f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(AxisAngle(0.0f, 0.0f, 1.0f, -0.2f), rtm::vector_set(0.0f, 0.3f, 0.1f), rtm::vector_set(0.5f, 1.0f, 2.0f)),
      rtm::vqv_set(AxisAngle(1.0f, 1.0f, 0.0f, 0.8f), rtm::vector_set(0.2f, 0.0f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(AxisAngle(0.0f, 1.0f, 1.0f, -0.5f), rtm::vector_set(0.3f, 0.0f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(-0.2f, 0.0f, 0.0f), rtm::vector_set(1.0f)),
   };
}


pk::Skeleton
MakeSkeleton(const std::vector<rtm::vqvf>& rest) {
   return pk::Skeleton({"Hips", "Spine", "Chest", "LeftArm", "LeftHand", "RightArm"}, {s_Parents.begin(), s_Parents.end()}, rest);
}

}


TEST_CASE("A chain is found from its first joint down to its last", "[ik][chain]") {
   CHECK(pk::FindChain(s_Parents, 0, 4) == std::vector<uint16_t>{0, 1, 2, 3, 4});
   CHECK(pk::FindChain(s_Parents, 2, 5) == std::vector<uint16_t>{2, 5});
   CHECK(pk::FindChain(s_Parents, 3, 3) == std::vector<uint16_t>{3});
   // Upwards, across to a sibling's branch, or off the skeleton: no chain.
   CHECK(pk::FindChain(s_Parents, 4, 0).empty());
   CHECK(pk::FindChain(s_Parents, 3, 5).empty());
   CHECK(pk::FindChain(s_Parents, 0, 6).empty());

   CHECK(pk::IsAncestor(s_Parents, 0, 4));
   CHECK_FALSE(pk::IsAncestor(s_Parents, 4, 4));
   CHECK_FALSE(pk::IsAncestor(s_Parents, 5, 4));
   // A chain may skip joints, but each must be an ancestor of the next.
   CHECK(pk::IsChain(s_Parents, std::vector<uint16_t>{0, 2, 4}));
   CHECK_FALSE(pk::IsChain(s_Parents, std::vector<uint16_t>{2, 0}));
   CHECK_FALSE(pk::IsChain(s_Parents, std::vector<uint16_t>{3, 5}));
   CHECK_FALSE(pk::IsChain(s_Parents, std::vector<uint16_t>{}));
}


TEST_CASE("A chain's model space transforms are exactly those of the whole pose", "[ik][chain]") {
   const std::vector<rtm::vqvf> local = MakeTwistedPose();
   const pk::Skeleton skeleton = MakeSkeleton(local);
   std::vector<rtm::vqvf> model(local.size());
   pk::LocalToModel(skeleton, local, model);

   // With a gap, too: Spine to LeftHand skips Chest and LeftArm.
   const std::vector<uint16_t> chain = {1, 4};
   std::array<rtm::vqvf, 2> chainModel{};
   pk::ChainToModel(s_Parents, local, chain, chainModel);
   for (std::size_t i = 0; i < chain.size(); ++i) {
      CHECK(rtm::vector_all_equal3(chainModel[i].translation, model[chain[i]].translation));
      CHECK(rtm::vector_all_equal(rtm::quat_to_vector(chainModel[i].rotation), rtm::quat_to_vector(model[chain[i]].rotation)));
   }
}


TEST_CASE("Turning a chain turns everything after the joint about it, rigidly", "[ik][chain]") {
   std::array<rtm::vqvf, 3> chain = {
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.0f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(2.0f, 0.0f, 0.0f), rtm::vector_set(1.0f)),
   };
   const rtm::quatf quarterTurn = AxisAngle(0.0f, 0.0f, 1.0f, std::numbers::pi_v<float> / 2.0f);
   pk::RotateChain(chain, 1, quarterTurn);
   CheckNear(chain[0].translation, rtm::vector_set(0.0f, 0.0f, 0.0f));
   CheckNear(chain[1].translation, rtm::vector_set(1.0f, 0.0f, 0.0f));
   CheckNear(chain[2].translation, rtm::vector_set(1.0f, 1.0f, 0.0f));
   CheckRotationNear(chain[0].rotation, rtm::quat_identity());
   CheckRotationNear(chain[1].rotation, quarterTurn);
   CheckRotationNear(chain[2].rotation, quarterTurn);
}


TEST_CASE("A solve is written back into the joint-local pose, by weight", "[ik][chain]") {
   const std::vector<rtm::vqvf> local = MakeTwistedPose();
   const pk::Skeleton skeleton = MakeSkeleton(local);
   const std::vector<uint16_t> chain = {1, 3, 4};
   std::array<rtm::vqvf, 3> before{};
   pk::ChainToModel(s_Parents, local, chain, before);
   std::array<rtm::vqvf, 3> solved = before;
   pk::RotateChain(solved, 0, AxisAngle(1.0f, 0.0f, 1.0f, 0.7f));
   pk::RotateChain(solved, 1, AxisAngle(0.0f, 1.0f, 0.0f, -0.4f));
   pk::RotateChain(solved, 2, AxisAngle(1.0f, 0.0f, 0.0f, 0.9f));

   // At weight 0 nothing changes.
   std::vector<rtm::vqvf> pose = local;
   pk::WriteChainToPose(chain, before, solved, 0.0f, pose);
   for (std::size_t i = 0; i < pose.size(); ++i) {
      CHECK(rtm::vector_all_equal(rtm::quat_to_vector(pose[i].rotation), rtm::quat_to_vector(local[i].rotation)));
   }

   // At weight 1 the pose, turned back into model space, is the solve: every chain joint where
   // and as the solver put it, and the joints between them (Chest) carried along.
   pk::WriteChainToPose(chain, before, solved, 1.0f, pose);
   std::vector<rtm::vqvf> model(pose.size());
   pk::LocalToModel(skeleton, pose, model);
   for (std::size_t i = 0; i < chain.size(); ++i) {
      CheckNear(model[chain[i]].translation, solved[i].translation, 1e-4f);
      CheckRotationNear(model[chain[i]].rotation, solved[i].rotation);
   }
   // Translations and scales are left alone.
   for (std::size_t i = 0; i < pose.size(); ++i) {
      CHECK(rtm::vector_all_equal3(pose[i].translation, local[i].translation));
      CHECK(rtm::vector_all_equal3(pose[i].scale, local[i].scale));
   }
}


TEST_CASE("The shortest arc turns one direction onto another, even opposite ones", "[ik][math]") {
   const rtm::vector4f x = rtm::vector_set(1.0f, 0.0f, 0.0f);
   const rtm::vector4f y = rtm::vector_set(0.0f, 1.0f, 0.0f);
   CheckNear(rtm::quat_mul_vector3(x, pk::ShortestArc(x, y)), y);
   CheckNear(rtm::quat_mul_vector3(x, pk::ShortestArc(x, rtm::vector_neg(x))), rtm::vector_neg(x));
   CheckRotationNear(pk::ShortestArc(x, rtm::vector_zero()), rtm::quat_identity());

   // The angle about an axis is signed, and undefined for a direction along the axis.
   const rtm::vector4f z = rtm::vector_set(0.0f, 0.0f, 1.0f);
   REQUIRE(pk::AngleAbout(z, x, y).has_value());
   CHECK_THAT(*pk::AngleAbout(z, x, y), WithinAbs(std::numbers::pi_v<float> / 2.0f, s_Tolerance));
   CHECK_THAT(*pk::AngleAbout(z, y, x), WithinAbs(-std::numbers::pi_v<float> / 2.0f, s_Tolerance));
   CHECK_FALSE(pk::AngleAbout(z, z, x).has_value());
}
