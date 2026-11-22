#include "Pikzel/IK/Dls.h"
#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/JointLimits.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstddef>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;
using IKTest::AxisAngle;
using IKTest::CheckNear;
using IKTest::CheckRotationNear;
using IKTest::Joint;

namespace {

const rtm::vector4f s_Z = rtm::vector_set(0.0f, 0.0f, 1.0f);


std::vector<rtm::vqvf>
MakeChain(const std::size_t count) {
   std::vector<rtm::vqvf> chain;
   for (std::size_t i = 0; i < count; ++i) {
      chain.push_back(Joint(static_cast<float>(i), 0.0f, 0.0f));
   }
   return chain;
}


void
CheckLengths(const std::vector<rtm::vqvf>& chain) {
   for (std::size_t i = 1; i < chain.size(); ++i) {
      CHECK_THAT(rtm::vector_distance3(chain[i - 1].translation, chain[i].translation), WithinAbs(1.0f, 1e-4f));
   }
}


bool
IsFinite(const std::vector<rtm::vqvf>& chain) {
   for (const rtm::vqvf& joint : chain) {
      if (!std::isfinite(rtm::vector_get_x(joint.translation)) || !std::isfinite(rtm::quat_get_w(joint.rotation))) {
         return false;
      }
   }
   return true;
}

}


TEST_CASE("Damped least squares brings the end of a chain onto a target in reach", "[ik][dls]") {
   std::vector<rtm::vqvf> chain = MakeChain(4);
   const rtm::vector4f target = rtm::vector_set(1.0f, 2.0f, 0.5f);
   const pk::IKConstraint constraint{.joint = 3, .position = target};
   const pk::IKResult result = pk::SolveDls(chain, std::span(&constraint, 1), {.maxIterations = 100, .tolerance = 1e-3f});
   CHECK(result.isReached);
   CheckNear(chain.back().translation, target, 1e-3f);
   CheckLengths(chain);
   CheckNear(chain.front().translation, rtm::vector_zero(), 1e-6f);
}


TEST_CASE("Damped least squares reaches a position and a rotation together", "[ik][dls]") {
   std::vector<rtm::vqvf> chain = MakeChain(4);
   const rtm::vector4f target = rtm::vector_set(1.5f, 1.5f, 0.0f);
   const rtm::quatf rotation = AxisAngle(0.0f, 0.0f, 1.0f, 1.2f);
   const pk::IKConstraint constraint{.joint = 3, .position = target, .rotation = rotation};
   const pk::IKResult result = pk::SolveDls(chain, std::span(&constraint, 1), {.maxIterations = 200, .tolerance = 1e-3f});
   CHECK(result.isReached);
   CheckNear(chain.back().translation, target, 2e-3f);
   CheckRotationNear(chain.back().rotation, rotation, 1e-5f);
   CheckLengths(chain);
}


TEST_CASE("Damped least squares meets goals that conflict in proportion to their weights", "[ik][dls]") {
   // Two goals for the end, a metre apart, one weighted three times the other: the end settles a
   // quarter of the way from the heavier one, where the weighted squared distances balance.
   std::vector<rtm::vqvf> chain = MakeChain(4);
   const rtm::vector4f light = rtm::vector_set(1.0f, 2.0f, 0.0f);
   const rtm::vector4f heavy = rtm::vector_set(2.0f, 2.0f, 0.0f);
   const std::vector<pk::IKConstraint> constraints = {{.joint = 3, .position = light, .positionWeight = 1.0f}, {.joint = 3, .position = heavy, .positionWeight = 3.0f}};
   const pk::IKResult result = pk::SolveDls(chain, constraints, {.maxIterations = 200, .tolerance = 1e-3f, .damping = 0.01f});
   CHECK_FALSE(result.isReached);
   CheckNear(chain.back().translation, rtm::vector_set(1.75f, 2.0f, 0.0f), 0.02f);
}


TEST_CASE("Damped least squares takes goals on joints in the middle of the chain", "[ik][dls]") {
   std::vector<rtm::vqvf> chain = MakeChain(5);
   const rtm::vector4f middle = rtm::vector_set(1.0f, 1.0f, 0.0f);
   const rtm::vector4f end = rtm::vector_set(2.5f, 2.0f, 0.5f);
   const std::vector<pk::IKConstraint> constraints = {{.joint = 2, .position = middle}, {.joint = 4, .position = end}};
   const pk::IKResult result = pk::SolveDls(chain, constraints, {.maxIterations = 200, .tolerance = 1e-3f});
   CHECK(result.isReached);
   CheckNear(chain[2].translation, middle, 1e-3f);
   CheckNear(chain[4].translation, end, 1e-3f);
   CheckLengths(chain);
}


TEST_CASE("Damped least squares stays sane from a nearly straight chain", "[ik][dls]") {
   // A target on the line of a nearly straight chain is close to a singular configuration: hardly
   // any turn moves the end along the chain, and an undamped pseudoinverse would ask for enormous
   // turns to move it there.
   std::vector<rtm::vqvf> chain = MakeChain(4);
   pk::RotateChain(chain, 1, AxisAngle(0.0f, 0.0f, 1.0f, 1e-3f));
   const pk::IKConstraint constraint{.joint = 3, .position = rtm::vector_set(2.0f, 0.0f, 0.0f)};
   const pk::IKResult result = pk::SolveDls(chain, std::span(&constraint, 1), {.maxIterations = 200, .tolerance = 1e-3f});
   CHECK(IsFinite(chain));
   CHECK(result.error < 0.05f);
   CheckLengths(chain);
}


TEST_CASE("Damped least squares keeps each joint within its limit", "[ik][dls]") {
   std::vector<rtm::vqvf> chain = MakeChain(4);
   const pk::IKJointLimit hinge{.axis = s_Z, .lowerAngle = 0.0f, .upperAngle = 0.5f, .type = pk::IKJointLimitType::Hinge};
   const std::vector<pk::IKJointLimit> limits(4, hinge);
   const std::vector<rtm::quatf> parentRotations(4, rtm::quat_identity());
   const pk::IKConstraint constraint{.joint = 3, .position = rtm::vector_set(1.0f, -2.0f, 1.0f)};
   pk::SolveDls(chain, std::span(&constraint, 1), {.maxIterations = 50}, {.joints = limits, .parentRotations = parentRotations});
   for (std::size_t i = 0; i < 3; ++i) {
      const rtm::quatf local = i == 0 ? chain[0].rotation : rtm::quat_mul(chain[i].rotation, rtm::quat_conjugate(chain[i - 1].rotation));
      const pk::SwingTwist parts = pk::DecomposeSwingTwist(local, s_Z);
      const float angle = pk::GetTwistAngle(parts.twist, s_Z);
      INFO("joint " << i);
      CHECK(angle >= -1e-4f);
      CHECK(angle <= 0.5f + 1e-4f);
      CHECK(rtm::quat_get_angle(parts.swing) < 1e-3f);
   }
   CheckLengths(chain);
}
