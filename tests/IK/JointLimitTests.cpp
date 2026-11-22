#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/JointLimits.h"
#include "IK/IKTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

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


// The angle between where q, from rest, takes the axis, and centre.
float
SwingFrom(const rtm::quatf& q, const rtm::vector4f& axis, const rtm::vector4f& centre) {
   const float cosine = rtm::vector_dot3(rtm::quat_mul_vector3(axis, q), centre);
   return std::acos(std::clamp(cosine, -1.0f, 1.0f));
}


pk::IKJointLimit
MakeBall(const float coneAngle, const float lowerTwist, const float upperTwist) {
   return {.axis = s_Y, .coneAxis = s_Y, .coneAngle = coneAngle, .lowerAngle = lowerTwist, .upperAngle = upperTwist, .type = pk::IKJointLimitType::Ball};
}

}


TEST_CASE("A rotation splits into a twist about an axis and a swing of the axis", "[ik][limits]") {
   const rtm::quatf twist = AxisAngle(0.0f, 1.0f, 0.0f, 0.4f);
   const rtm::quatf swing = AxisAngle(1.0f, 0.0f, 1.0f, 0.7f);
   // Twist first, then swing.
   const rtm::quatf rotation = rtm::quat_mul(twist, swing);
   const pk::SwingTwist parts = pk::DecomposeSwingTwist(rotation, s_Y);
   CheckRotationNear(parts.twist, twist);
   CheckRotationNear(parts.swing, swing);
   CHECK_THAT(pk::GetTwistAngle(parts.twist, s_Y), WithinAbs(0.4f, 1e-4f));
   CheckRotationNear(rtm::quat_mul(parts.twist, parts.swing), rotation);
   // A swing alone moves the axis, and has no twist.
   CHECK_THAT(pk::GetTwistAngle(pk::DecomposeSwingTwist(swing, s_Y).twist, s_Y), WithinAbs(0.0f, 1e-5f));
}


TEST_CASE("A rotation within a ball joint's limits is left as it is", "[ik][limits]") {
   const pk::IKJointLimit limit = MakeBall(0.8f, -0.5f, 0.5f);
   const rtm::quatf rotation = rtm::quat_mul(AxisAngle(0.0f, 1.0f, 0.0f, 0.3f), AxisAngle(1.0f, 0.0f, 0.0f, 0.5f));
   CheckRotationNear(pk::ApplyJointLimit(limit, rotation), rotation, 1e-6f);
   const pk::IKJointLimit none;
   CheckRotationNear(pk::ApplyJointLimit(none, AxisAngle(1.0f, 2.0f, 3.0f, 2.5f)), AxisAngle(1.0f, 2.0f, 3.0f, 2.5f), 1e-6f);
}


TEST_CASE("A ball joint's swing is clamped to its cone and its twist to its range", "[ik][limits]") {
   const pk::IKJointLimit limit = MakeBall(0.5f, -0.2f, 0.3f);
   const rtm::quatf rotation = rtm::quat_mul(AxisAngle(0.0f, 1.0f, 0.0f, 1.0f), AxisAngle(1.0f, 0.0f, 0.0f, 1.2f));
   const rtm::quatf clamped = pk::ApplyJointLimit(limit, rotation);
   CHECK_THAT(SwingFrom(clamped, s_Y, s_Y), WithinAbs(0.5f, 1e-4f));
   const pk::SwingTwist parts = pk::DecomposeSwingTwist(clamped, s_Y);
   CHECK_THAT(pk::GetTwistAngle(parts.twist, s_Y), WithinAbs(0.3f, 1e-4f));
   // The swing keeps its direction: still about X.
   CheckNear(rtm::vector_normalize3(rtm::quat_to_vector(parts.swing)), s_X, 1e-4f);
   // Clamping again changes nothing.
   CheckRotationNear(pk::ApplyJointLimit(limit, clamped), clamped, 1e-6f);
}


TEST_CASE("A ball joint's cone may be centred away from the bone's rest direction", "[ik][limits]") {
   // The cone leans 0.6 radians towards Z, and is 0.7 wide: the bone may swing 1.3 towards Z but
   // only 0.1 away from it.
   pk::IKJointLimit limit = MakeBall(0.7f, -0.1f, 0.1f);
   limit.coneAxis = rtm::quat_mul_vector3(s_Y, AxisAngle(1.0f, 0.0f, 0.0f, 0.6f));
   const rtm::quatf towards = AxisAngle(1.0f, 0.0f, 0.0f, 1.2f);
   CheckRotationNear(pk::ApplyJointLimit(limit, towards), towards, 1e-5f);
   const rtm::quatf away = AxisAngle(1.0f, 0.0f, 0.0f, -0.5f);
   const rtm::quatf clamped = pk::ApplyJointLimit(limit, away);
   CHECK_THAT(SwingFrom(clamped, s_Y, limit.coneAxis), WithinAbs(0.7f, 1e-4f));
   // At rest the bone is inside the cone.
   CheckRotationNear(pk::ApplyJointLimit(limit, rtm::quat_identity()), rtm::quat_identity(), 1e-5f);
}


TEST_CASE("A hinge turns about its axle alone, within its range, from its rest rotation", "[ik][limits]") {
   const rtm::quatf rest = AxisAngle(0.0f, 1.0f, 0.0f, 0.9f);
   const pk::IKJointLimit limit{.restRotation = rest, .axis = s_Z, .lowerAngle = 0.0f, .upperAngle = 2.0f, .type = pk::IKJointLimitType::Hinge};
   // Off the axle: the swing is dropped.
   const rtm::quatf bent = rtm::quat_mul(rtm::quat_mul(AxisAngle(0.0f, 0.0f, 1.0f, 1.0f), AxisAngle(1.0f, 0.0f, 0.0f, 0.3f)), rest);
   CheckRotationNear(pk::ApplyJointLimit(limit, bent), rtm::quat_mul(AxisAngle(0.0f, 0.0f, 1.0f, 1.0f), rest));
   // Past either end: clamped to it.
   CheckRotationNear(pk::ApplyJointLimit(limit, rtm::quat_mul(AxisAngle(0.0f, 0.0f, 1.0f, 2.5f), rest)), rtm::quat_mul(AxisAngle(0.0f, 0.0f, 1.0f, 2.0f), rest));
   CheckRotationNear(pk::ApplyJointLimit(limit, rtm::quat_mul(AxisAngle(0.0f, 0.0f, 1.0f, -0.5f), rest)), rest);
}


TEST_CASE("A chain joint is clamped relative to its parent as the solve has turned it", "[ik][limits]") {
   // Three joints along X, each the parent of the next; the first's parent is turned a quarter
   // turn about Z, so the chain points along Y in model space.
   const rtm::quatf parentOfFirst = AxisAngle(0.0f, 0.0f, 1.0f, std::numbers::pi_v<float> / 2.0f);
   const std::vector<rtm::vqvf> localPose = {Joint(0.0f, 0.0f, 0.0f, parentOfFirst), Joint(1.0f, 0.0f, 0.0f), Joint(1.0f, 0.0f, 0.0f), Joint(1.0f, 0.0f, 0.0f)};
   const std::vector<uint16_t> parents = {UINT16_MAX, 0, 1, 2};
   const std::vector<uint16_t> chainJoints = {1, 2, 3};
   std::vector<rtm::vqvf> chain(3);
   pk::ChainToModel(parents, localPose, chainJoints, chain);
   std::vector<rtm::quatf> parentRotations(3);
   pk::ChainParentRotations(localPose, chainJoints, chain, parentRotations);
   CheckRotationNear(parentRotations[0], parentOfFirst);
   CheckRotationNear(parentRotations[1], parentOfFirst);

   // The middle joint is a hinge about Z, from 0 to 0.5.
   const std::vector<pk::IKJointLimit> limits = {{}, {.axis = s_Z, .lowerAngle = 0.0f, .upperAngle = 0.5f, .type = pk::IKJointLimitType::Hinge}, {}};
   const pk::IKChainLimits chainLimits{.joints = limits, .parentRotations = parentRotations};
   const std::vector<rtm::vqvf> start = chain;

   // Turn the first joint, which moves the middle joint's parent, then bend the middle joint 1.0
   // about Z: clamped to 0.5 relative to the first, whichever way the first was turned.
   pk::RotateChain(chain, 0, AxisAngle(1.0f, 0.0f, 0.0f, 0.7f));
   const rtm::vector4f modelZ = rtm::quat_mul_vector3(s_Z, chain[1].rotation);
   pk::RotateChain(chain, 1, rtm::quat_from_axis_angle(modelZ, 1.0f));
   pk::ClampChainJoint(chain, start, chainLimits, 1);
   const rtm::quatf local = rtm::quat_mul(chain[1].rotation, rtm::quat_conjugate(chain[0].rotation));
   CheckRotationNear(local, AxisAngle(0.0f, 0.0f, 1.0f, 0.5f));
   // The joint after it was carried rigidly.
   CHECK_THAT(rtm::vector_distance3(chain[1].translation, chain[2].translation), WithinAbs(1.0f, 1e-5f));
   CheckRotationNear(chain[2].rotation, chain[1].rotation);
}
