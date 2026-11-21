#include "Pikzel/IK/Fabrik.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstddef>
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
