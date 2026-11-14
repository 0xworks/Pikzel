#include "Pikzel/IK/AimIK.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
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

const rtm::vector4f s_X = rtm::vector_set(1.0f, 0.0f, 0.0f);
const rtm::vector4f s_Y = rtm::vector_set(0.0f, 1.0f, 0.0f);
const rtm::vector4f s_Z = rtm::vector_set(0.0f, 0.0f, 1.0f);
const std::array s_OneWeight = {1.0f};


// The distance from a point to the ray from origin along direction (a unit vector), or to the
// origin for a point behind it.
float DistanceFromRay(const rtm::vector4f& origin, const rtm::vector4f& direction, const rtm::vector4f& point) {
   const rtm::vector4f toPoint = rtm::vector_sub(point, origin);
   const float along = rtm::vector_dot3(toPoint, direction);
   if (along < 0.0f) {
      return rtm::vector_length3(toPoint);
   }
   return rtm::vector_distance3(toPoint, rtm::vector_mul(direction, along));
}


float AngleBetween(const rtm::vector4f& a, const rtm::vector4f& b) {
   return std::acos(std::clamp(static_cast<float>(rtm::vector_dot3(rtm::vector_normalize3(a), rtm::vector_normalize3(b))), -1.0f, 1.0f));
}

}


TEST_CASE("Aim IK of one joint points the joint's axis at the target", "[ik][aim]") {
   std::array<rtm::vqvf, 1> chain = {Joint(0.0f, 1.0f, 0.0f, AxisAngle(0.0f, 1.0f, 0.0f, 0.2f))};
   rtm::vqvf& head = chain[0];
   const rtm::vector4f target = rtm::vector_set(2.0f, 3.0f, -1.0f);
   const pk::IKResult result = pk::SolveAimIK(chain, s_OneWeight, {.target = target, .aimAxis = s_Z, .offset = rtm::vector_zero(), .upAxis = s_Y});
   CHECK(result.isReached);
   CHECK(result.error < 1e-4f);
   CheckNear(rtm::quat_mul_vector3(s_Z, head.rotation), rtm::vector_normalize3(rtm::vector_sub(target, head.translation)), 1e-4f);
   CheckNear(head.translation, rtm::vector_set(0.0f, 1.0f, 0.0f));
}


TEST_CASE("Aim IK of one joint turns no further than its maximum angle", "[ik][aim]") {
   std::array<rtm::vqvf, 1> chain = {Joint(0.0f, 0.0f, 0.0f)};
   const float maxAngle = std::numbers::pi_v<float> / 4.0f;
   // A target a quarter turn round, beyond the limit: the head turns as far as it may, towards it.
   const pk::IKResult result = pk::SolveAimIK(chain, s_OneWeight, {.target = rtm::vector_set(5.0f, 0.0f, 0.0f), .aimAxis = s_Z, .offset = rtm::vector_zero(), .upAxis = s_Y, .maxAngle = maxAngle});
   CHECK_FALSE(result.isReached);
   const rtm::vector4f aim = rtm::quat_mul_vector3(s_Z, chain[0].rotation);
   CHECK_THAT(AngleBetween(aim, s_Z), WithinAbs(maxAngle, 1e-4f));
   CHECK_THAT(AngleBetween(aim, s_X), WithinAbs(maxAngle, 1e-4f));
}


TEST_CASE("Aim IK of a chain turns its ray no further than its maximum angle", "[ik][aim]") {
   // A spine and a head with no offset, so the ray passes through the head, and the angle about
   // the spine is that of the line from the spine to the point the head looks at.
   std::array<rtm::vqvf, 2> chain = {Joint(0.0f, 0.0f, 0.0f), Joint(0.0f, 1.0f, 0.0f)};
   const std::array weights = {0.5f, 1.0f};
   const float maxAngle = std::numbers::pi_v<float> / 4.0f;
   const rtm::vector4f target = rtm::vector_set(5.0f, 1.0f, 0.0f);
   const pk::IKResult result = pk::SolveAimIK(chain, weights, {.target = target, .aimAxis = s_Z, .offset = rtm::vector_zero(), .upAxis = s_Y, .maxAngle = maxAngle});
   CHECK_FALSE(result.isReached);
   // The ray turned towards the target, but not onto it, and nearly the maximum from the pose's.
   const rtm::vector4f look = rtm::quat_mul_vector3(s_Z, chain[1].rotation);
   CHECK(DistanceFromRay(chain[1].translation, look, target) > 0.5f);
   CHECK(AngleBetween(look, s_X) < AngleBetween(s_Z, s_X));
   CHECK_THAT(AngleBetween(look, s_Z), WithinAbs(maxAngle, 0.1f));

   // Within the maximum, the limit changes nothing.
   std::array<rtm::vqvf, 2> free = {Joint(0.0f, 0.0f, 0.0f), Joint(0.0f, 1.0f, 0.0f)};
   const rtm::vector4f near = rtm::vector_set(1.0f, 1.0f, 5.0f);
   CHECK(pk::SolveAimIK(free, weights, {.target = near, .aimAxis = s_Z, .offset = rtm::vector_zero(), .upAxis = s_Y, .maxAngle = maxAngle}).isReached);
}


TEST_CASE("Aim IK rolls the up axis towards the pole", "[ik][aim]") {
   std::array<rtm::vqvf, 1> chain = {Joint(0.0f, 0.0f, 0.0f)};
   const rtm::vqvf& head = chain[0];
   const rtm::vector4f target = rtm::vector_set(5.0f, 0.0f, 0.0f);
   // Pointing Z at +X, the joint is free to roll about X; the pole below asks for its Y to point
   // down.
   pk::SolveAimIK(chain, s_OneWeight, {.target = target, .aimAxis = s_Z, .offset = rtm::vector_zero(), .upAxis = s_Y, .pole = rtm::vector_set(2.0f, -4.0f, 0.0f)});
   CheckNear(rtm::quat_mul_vector3(s_Z, head.rotation), s_X, 1e-4f);
   CheckNear(rtm::quat_mul_vector3(s_Y, head.rotation), rtm::vector_neg(s_Y), 1e-4f);
}


TEST_CASE("Aim IK leaves the joint as it is for a target on it", "[ik][aim]") {
   const rtm::quatf rotation = AxisAngle(1.0f, 1.0f, 0.0f, 0.5f);
   std::array<rtm::vqvf, 1> chain = {Joint(1.0f, 2.0f, 3.0f, rotation)};
   pk::SolveAimIK(chain, s_OneWeight, {.target = rtm::vector_set(1.0f, 2.0f, 3.0f), .aimAxis = s_Z, .offset = rtm::vector_zero(), .upAxis = s_Y});
   CheckRotationNear(chain[0].rotation, rotation);
}


TEST_CASE("Aim IK puts the target on an offset ray, not merely parallel to it", "[ik][aim]") {
   // A spine and a head; the eyes are 0.2 to the side of the head, looking along its Z.
   std::array<rtm::vqvf, 2> chain = {Joint(0.0f, 0.0f, 0.0f), Joint(0.0f, 1.0f, 0.0f)};
   const std::array weights = {0.5f, 1.0f};
   const rtm::vector4f offset = rtm::vector_set(0.2f, 0.0f, 0.0f);
   const rtm::vector4f target = rtm::vector_set(3.0f, 1.5f, 2.0f);
   const pk::IKResult result = pk::SolveAimIK(chain, weights, {.target = target, .aimAxis = s_Z, .offset = offset, .upAxis = s_Y});
   CHECK(result.isReached);
   CHECK(result.error < 1e-3f);

   const rtm::vector4f eye = rtm::vqv_mul_point3(offset, chain[1]);
   const rtm::vector4f look = rtm::quat_mul_vector3(s_Z, chain[1].rotation);
   CHECK(DistanceFromRay(eye, look, target) < 1e-3f);
   // Pointing the head's own Z at the target would have missed it by about the offset.
   const rtm::vector4f naive = rtm::vector_normalize3(rtm::vector_sub(target, chain[1].translation));
   CHECK(DistanceFromRay(eye, naive, target) > 0.1f);

   // The spine took a share of the turn, and stays where it was; the head stays on the spine.
   CHECK(std::abs(rtm::quat_dot(chain[0].rotation, rtm::quat_identity())) < 0.9999f);
   CheckNear(chain[0].translation, rtm::vector_zero());
   CHECK_THAT(rtm::vector_distance3(chain[0].translation, chain[1].translation), WithinAbs(1.0f, 1e-5f));
}


TEST_CASE("Aim IK shares the turn out by weight", "[ik][aim]") {
   const rtm::vector4f target = rtm::vector_set(5.0f, 1.0f, 0.0f);
   const auto solve = [&](const float spineWeight) {
      std::array<rtm::vqvf, 2> chain = {Joint(0.0f, 0.0f, 0.0f), Joint(0.0f, 1.0f, 0.0f)};
      const std::array weights = {spineWeight, 1.0f};
      const pk::IKResult result = pk::SolveAimIK(chain, weights, {.target = target, .aimAxis = s_Z, .offset = rtm::vector_zero(), .upAxis = s_Y});
      CHECK(result.isReached);
      return chain;
   };
   // At 0 the spine stays still and the head does everything; at 1 the spine does everything
   // and the head is left nothing to do. Either way the head ends up aimed.
   const std::array<rtm::vqvf, 2> headOnly = solve(0.0f);
   CheckRotationNear(headOnly[0].rotation, rtm::quat_identity());
   CheckNear(rtm::quat_mul_vector3(s_Z, headOnly[1].rotation), rtm::vector_normalize3(rtm::vector_sub(target, headOnly[1].translation)), 1e-4f);
   const std::array<rtm::vqvf, 2> spineOnly = solve(1.0f);
   CheckRotationNear(spineOnly[1].rotation, spineOnly[0].rotation);
   CheckNear(rtm::quat_mul_vector3(s_Z, spineOnly[1].rotation), rtm::vector_normalize3(rtm::vector_sub(target, spineOnly[1].translation)), 1e-3f);
}
