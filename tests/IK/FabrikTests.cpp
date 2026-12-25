#include "Pikzel/IK/Fabrik.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstddef>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;
using IKTest::AxisAngle;
using IKTest::CheckNear;
using IKTest::Joint;

namespace {

const rtm::vector4f s_X = rtm::vector_set(1.0f, 0.0f, 0.0f);


// A tail of count joints along X, 1 apart, each twisted about the bone by a little more than
// the one before it, so that the bone lies along each joint's own X.
std::vector<rtm::vqvf>
MakeTail(const std::size_t count) {
   std::vector<rtm::vqvf> tail;
   for (std::size_t i = 0; i < count; ++i) {
      tail.push_back(Joint(static_cast<float>(i), 0.0f, 0.0f, AxisAngle(1.0f, 0.0f, 0.0f, 0.3f * static_cast<float>(i))));
   }
   return tail;
}


void
CheckLengths(const std::vector<rtm::vqvf>& tail) {
   for (std::size_t i = 1; i < tail.size(); ++i) {
      CHECK_THAT(rtm::vector_distance3(tail[i - 1].translation, tail[i].translation), WithinAbs(1.0f, 1e-4f));
   }
}


// Each joint's rotation agrees with where the solve put the joints: its X, along which its bone
// lay, points at the next joint.
void
CheckRotationsFollowBones(const std::vector<rtm::vqvf>& tail) {
   for (std::size_t i = 0; i + 1 < tail.size(); ++i) {
      const rtm::vector4f bone = rtm::vector_normalize3(rtm::vector_sub(tail[i + 1].translation, tail[i].translation));
      CheckNear(rtm::quat_mul_vector3(s_X, tail[i].rotation), bone, 1e-3f);
   }
}

}


TEST_CASE("FABRIK brings the end of a chain onto a target in reach, keeping its bones' lengths", "[ik][fabrik]") {
   std::vector<rtm::vqvf> tail = MakeTail(5);
   const rtm::vector4f target = rtm::vector_set(2.0f, 2.0f, 1.0f);
   const pk::IKResult result = pk::SolveFabrik(tail, {.target = target, .maxIterations = 50, .tolerance = 1e-3f});
   CHECK(result.isReached);
   CHECK(result.error <= 1e-3f);
   CHECK(result.iterations >= 1);
   CHECK(result.iterations <= 50);
   CheckNear(tail.back().translation, target, 1e-3f);
   CheckNear(tail.front().translation, rtm::vector_zero());
   CheckLengths(tail);
   CheckRotationsFollowBones(tail);
}


TEST_CASE("FABRIK straightens a chain towards a target out of reach", "[ik][fabrik]") {
   std::vector<rtm::vqvf> tail = MakeTail(5);
   const pk::IKResult result = pk::SolveFabrik(tail, {.target = rtm::vector_set(0.0f, 10.0f, 0.0f)});
   CHECK_FALSE(result.isReached);
   CHECK_THAT(result.error, WithinAbs(6.0f, 1e-3f));
   for (std::size_t i = 0; i < tail.size(); ++i) {
      CheckNear(tail[i].translation, rtm::vector_set(0.0f, static_cast<float>(i), 0.0f), 1e-4f);
   }
   CheckRotationsFollowBones(tail);
}


TEST_CASE("FABRIK stops at its iteration limit", "[ik][fabrik]") {
   std::vector<rtm::vqvf> tail = MakeTail(8);
   const pk::IKResult result = pk::SolveFabrik(tail, {.target = rtm::vector_set(1.0f, 3.0f, -2.0f), .maxIterations = 1, .tolerance = 1e-7f});
   CHECK(result.iterations == 1);
   CheckLengths(tail);
}


TEST_CASE("FABRIK solves long chains too", "[ik][fabrik]") {
   // Beyond the solver's inline buffers.
   std::vector<rtm::vqvf> tail = MakeTail(40);
   const rtm::vector4f target = rtm::vector_set(10.0f, 15.0f, 5.0f);
   const pk::IKResult result = pk::SolveFabrik(tail, {.target = target, .maxIterations = 50, .tolerance = 1e-3f});
   CHECK(result.isReached);
   CheckNear(tail.back().translation, target, 1e-3f);
   CheckLengths(tail);
}


TEST_CASE("FABRIK bends a straight chain to reach a target on its own line", "[ik][fabrik]") {
   // Two bones to many, and targets ahead of the first joint and behind it, near and nearly at full
   // reach.
   const std::size_t count = GENERATE(3u, 4u, 6u, 21u);
   const float fraction = GENERATE(-0.5f, 0.3f, 0.5f, 0.9f, 0.99f);
   std::vector<rtm::vqvf> tail = MakeTail(count);
   const rtm::vector4f target = rtm::vector_set(fraction * static_cast<float>(count - 1), 0.0f, 0.0f);
   const pk::IKResult result = pk::SolveFabrik(tail, {.target = target, .maxIterations = 50, .tolerance = 5e-3f});
   CAPTURE(count, fraction, result.error);
   CHECK(result.isReached);
   CheckNear(tail.front().translation, rtm::vector_zero());
   CheckLengths(tail);
   CheckRotationsFollowBones(tail);
}


TEST_CASE("FABRIK bends a straight chain the same way however its first joint is turned", "[ik][fabrik]") {
   const pk::FabrikSettings settings{.target = rtm::vector_set(3.0f, 0.0f, 0.0f)};
   std::vector<rtm::vqvf> tail = MakeTail(5);
   pk::SolveFabrik(tail, settings);
   // The bones lie along the first joint's X, so they bend towards its Y.
   CHECK(static_cast<float>(rtm::vector_get_y(tail[2].translation)) > 0.5f);

   // Turned about the origin with its target, the solution turns with them. Rounding leaves the
   // turned chain a little off a straight line, which must not choose the way it bends.
   const auto angle = GENERATE(0.3f, 1.0f, 1.6f, 2.5f, 4.0f);
   const rtm::quatf turn = AxisAngle(0.3f, 1.0f, -0.6f, angle);
   std::vector<rtm::vqvf> turned = MakeTail(5);
   for (rtm::vqvf& joint : turned) {
      joint.translation = rtm::quat_mul_vector3(joint.translation, turn);
      joint.rotation = rtm::quat_mul(joint.rotation, turn);
   }
   pk::SolveFabrik(turned, {.target = rtm::quat_mul_vector3(settings.target, turn)});
   for (std::size_t i = 0; i < tail.size(); ++i) {
      CheckNear(turned[i].translation, rtm::quat_mul_vector3(tail[i].translation, turn), 1e-3f);
   }
}


TEST_CASE("FABRIK moves a straight chain smoothly as its target slides along it", "[ik][fabrik]") {
   constexpr float step = 0.01f;
   std::vector<rtm::vqvf> last = MakeTail(5);
   for (float distance = 4.1f; distance > 1.0f; distance -= step) {
      std::vector<rtm::vqvf> tail = MakeTail(5);
      pk::SolveFabrik(tail, {.target = rtm::vector_set(distance, 0.0f, 0.0f), .maxIterations = 50});
      CAPTURE(distance);
      // The middle rises steeply as the chain leaves full reach, as the square root of the slack.
      for (std::size_t i = 0; i < tail.size(); ++i) {
         CheckNear(tail[i].translation, last[i].translation, 0.25f);
      }
      last = std::move(tail);
   }
}


TEST_CASE("FABRIK leaves a straight chain alone where bending would not help", "[ik][fabrik]") {
   SECTION("Already at its target") {
      std::vector<rtm::vqvf> tail = MakeTail(5);
      const pk::IKResult result = pk::SolveFabrik(tail, {.target = tail.back().translation});
      CHECK(result.isReached);
      CHECK(result.iterations == 0);
      CheckNear(tail[2].translation, rtm::vector_set(2.0f, 0.0f, 0.0f), 0.0f);
   }

   SECTION("With a first bone too long for the rest to reach back from") {
      std::vector<rtm::vqvf> chain = {Joint(0.0f, 0.0f, 0.0f), Joint(3.0f, 0.0f, 0.0f), Joint(4.0f, 0.0f, 0.0f)};
      const pk::IKResult result = pk::SolveFabrik(chain, {.target = rtm::vector_set(1.0f, 0.0f, 0.0f)});
      CHECK_FALSE(result.isReached);
      // As near as it can come: folded back along the line.
      CheckNear(chain.back().translation, rtm::vector_set(2.0f, 0.0f, 0.0f), 1e-4f);
   }
}
