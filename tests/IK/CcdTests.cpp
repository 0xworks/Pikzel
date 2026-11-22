#include "Pikzel/IK/Ccd.h"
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
using IKTest::Joint;

namespace {

const rtm::vector4f s_Z = rtm::vector_set(0.0f, 0.0f, 1.0f);


// count joints along X, 1 apart, unturned: each the parent of the next, the first a root.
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


// Each joint's rotation relative to the joint before it (its parent), the first's to model space.
rtm::quatf
LocalRotation(const std::vector<rtm::vqvf>& chain, const std::size_t i) {
   return i == 0 ? chain[0].rotation : rtm::quat_normalize(rtm::quat_mul(chain[i].rotation, rtm::quat_conjugate(chain[i - 1].rotation)));
}

}


TEST_CASE("CCD brings the end of a chain onto a target in reach, keeping its bones' lengths", "[ik][ccd]") {
   std::vector<rtm::vqvf> chain = MakeChain(5);
   const rtm::vector4f target = rtm::vector_set(1.5f, 2.0f, 1.0f);
   const pk::IKResult result = pk::SolveCcd(chain, {.target = target, .maxIterations = 50, .tolerance = 1e-3f});
   CHECK(result.isReached);
   CHECK(result.error <= 1e-3f);
   CHECK(result.iterations > 0);
   CheckNear(chain.back().translation, target, 1e-3f);
   CheckLengths(chain);
   CheckNear(chain.front().translation, rtm::vector_zero(), 1e-6f);
}


TEST_CASE("CCD points a chain at a target out of reach", "[ik][ccd]") {
   std::vector<rtm::vqvf> chain = MakeChain(4);
   const rtm::vector4f target = rtm::vector_set(0.0f, 10.0f, 0.0f);
   const pk::IKResult result = pk::SolveCcd(chain, {.target = target, .maxIterations = 100});
   CHECK_FALSE(result.isReached);
   CHECK_THAT(result.error, WithinAbs(7.0f, 1e-2f));
   CheckNear(chain.back().translation, rtm::vector_set(0.0f, 3.0f, 0.0f), 1e-2f);
   CheckLengths(chain);
}


TEST_CASE("CCD stops at its iteration limit, and a maximum step angle spreads the turn", "[ik][ccd]") {
   std::vector<rtm::vqvf> chain = MakeChain(5);
   const rtm::vector4f target = rtm::vector_set(0.0f, 3.0f, 0.0f);
   const pk::IKResult once = pk::SolveCcd(chain, {.target = target, .maxIterations = 1});
   CHECK(once.iterations == 1);

   // With a small step, the first joint turns too, rather than the last few curling alone.
   std::vector<rtm::vqvf> spread = MakeChain(5);
   pk::SolveCcd(spread, {.target = target, .maxIterations = 200, .tolerance = 1e-3f, .maxStepAngle = 0.05f});
   CheckNear(spread.back().translation, target, 1e-3f);
   CHECK(rtm::quat_get_angle(spread[0].rotation) > 0.3f);
}


TEST_CASE("CCD keeps each joint within its limit", "[ik][ccd]") {
   // A chain whose joints all bend about Z, from 0 to 0.4 relative to their parents, reaching for
   // a point behind it that it cannot get to within the limits.
   std::vector<rtm::vqvf> chain = MakeChain(4);
   const pk::IKJointLimit hinge{.axis = s_Z, .lowerAngle = 0.0f, .upperAngle = 0.4f, .type = pk::IKJointLimitType::Hinge};
   const std::vector<pk::IKJointLimit> limits(4, hinge);
   const std::vector<rtm::quatf> parentRotations(4, rtm::quat_identity());
   const pk::IKResult result = pk::SolveCcd(chain, {.target = rtm::vector_set(-1.0f, 0.5f, 0.0f), .maxIterations = 50}, {.joints = limits, .parentRotations = parentRotations});
   CHECK_FALSE(result.isReached);
   for (std::size_t i = 0; i < 3; ++i) {
      const rtm::quatf local = LocalRotation(chain, i);
      INFO("joint " << i);
      const pk::SwingTwist parts = pk::DecomposeSwingTwist(local, s_Z);
      const float angle = pk::GetTwistAngle(parts.twist, s_Z);
      CHECK(angle >= -1e-4f);
      CHECK(angle <= 0.4f + 1e-4f);
      CHECK(rtm::quat_get_angle(parts.swing) < 1e-3f);
   }
   CheckLengths(chain);

   // Within the limits, a target is still reached: here, where each joint bending by 0.2 puts the
   // end. Small steps keep the joints near the end from reaching their limits before those near
   // the root have turned, which can otherwise leave CCD stuck short of a target the limits allow.
   std::vector<rtm::vqvf> reachable = MakeChain(4);
   const rtm::vector4f target = rtm::vector_set(std::cos(0.2f) + std::cos(0.4f) + std::cos(0.6f), std::sin(0.2f) + std::sin(0.4f) + std::sin(0.6f), 0.0f);
   const pk::IKResult reached = pk::SolveCcd(reachable, {.target = target, .maxIterations = 500, .tolerance = 1e-3f, .maxStepAngle = 0.05f}, {.joints = limits, .parentRotations = parentRotations});
   CHECK(reached.isReached);
   CheckNear(reachable.back().translation, target, 1e-3f);
}
