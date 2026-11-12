#include "Pikzel/Animation/Blend.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


rtm::quatf RotationY(const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), angle);
}


rtm::vqvf Transform(const rtm::quatf rotation, const float x, const float y, const float z, const float scale = 1.0f) {
   return rtm::vqv_set(rotation, rtm::vector_set(x, y, z), rtm::vector_set(scale));
}


bool IsNear(const rtm::vqvf& a, const rtm::vqvf& b) {
   // q and -q are the same rotation.
   const bool isRotationNear = rtm::quat_near_equal(a.rotation, b.rotation, s_Tolerance) || rtm::quat_near_equal(a.rotation, rtm::quat_neg(b.rotation), s_Tolerance);
   return isRotationNear && rtm::vector_all_near_equal3(a.translation, b.translation, s_Tolerance) && rtm::vector_all_near_equal3(a.scale, b.scale, s_Tolerance);
}

}


TEST_CASE("Blending poses at weights 0 and 1 gives the inputs", "[animation][blend]") {
   const std::array a = {Transform(RotationY(0.3f), 1.0f, 2.0f, 3.0f), Transform(rtm::quat_identity(), 0.0f, 0.0f, 0.0f, 2.0f)};
   const std::array b = {Transform(RotationY(-1.2f), -4.0f, 0.0f, 1.0f), Transform(RotationY(2.0f), 1.0f, 1.0f, 1.0f, 0.5f)};
   std::array<rtm::vqvf, 2> result{};

   pk::BlendPoses(a, b, 0.0f, result);
   CHECK(IsNear(result[0], a[0]));
   CHECK(IsNear(result[1], a[1]));

   pk::BlendPoses(a, b, 1.0f, result);
   CHECK(IsNear(result[0], b[0]));
   CHECK(IsNear(result[1], b[1]));
}


TEST_CASE("Blending poses interpolates each part of each joint", "[animation][blend]") {
   const std::array a = {Transform(RotationY(0.0f), 0.0f, 2.0f, 0.0f, 1.0f)};
   const std::array b = {Transform(RotationY(1.0f), 4.0f, 2.0f, 0.0f, 3.0f)};
   std::array<rtm::vqvf, 1> result{};

   pk::BlendPoses(a, b, 0.25f, result);
   CHECK_THAT(rtm::vector_get_x(result[0].translation), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(result[0].translation), WithinAbs(2.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(result[0].scale), WithinAbs(1.5f, s_Tolerance));
   // Halfway, nlerp and slerp agree exactly.
   pk::BlendPoses(a, b, 0.5f, result);
   CHECK(rtm::quat_near_equal(result[0].rotation, RotationY(0.5f), s_Tolerance));
   CHECK_THAT(rtm::quat_length(result[0].rotation), WithinAbs(1.0f, s_Tolerance));
}


TEST_CASE("Blending rotations takes the shorter way round", "[animation][blend]") {
   // The same 90 degree turn, written as q and as -q: blending must not swing through the long
   // way between them.
   const rtm::quatf turn = RotationY(std::numbers::pi_v<float> / 2.0f);
   const std::array a = {Transform(rtm::quat_identity(), 0.0f, 0.0f, 0.0f)};
   const std::array b = {Transform(rtm::quat_neg(turn), 0.0f, 0.0f, 0.0f)};
   std::array<rtm::vqvf, 1> result{};

   pk::BlendPoses(a, b, 0.5f, result);
   CHECK(IsNear(result[0], Transform(RotationY(std::numbers::pi_v<float> / 4.0f), 0.0f, 0.0f, 0.0f)));
}


TEST_CASE("Poses can be blended in place, and must match in size", "[animation][blend]") {
   std::array a = {Transform(rtm::quat_identity(), 0.0f, 0.0f, 0.0f)};
   const std::array b = {Transform(rtm::quat_identity(), 2.0f, 0.0f, 0.0f)};
   pk::BlendPoses(a, b, 0.5f, a);
   CHECK_THAT(rtm::vector_get_x(a[0].translation), WithinAbs(1.0f, s_Tolerance));

   std::array<rtm::vqvf, 2> two{};
   std::array<rtm::vqvf, 1> one{};
   CHECK_THROWS_AS(pk::BlendPoses(two, b, 0.5f, one), std::invalid_argument);
   CHECK_THROWS_AS(pk::BlendPoses(b, b, 0.5f, two), std::invalid_argument);
}


TEST_CASE("Blending root motion keeps the character's speed", "[animation][blend]") {
   const rtm::vqvf forwards = Transform(rtm::quat_identity(), 0.0f, 0.0f, 1.0f);
   const rtm::vqvf side = Transform(rtm::quat_identity(), 1.0f, 0.0f, 0.0f);

   // Interpolating the movements would give (0.5, 0, 0.5), about 0.71 m: the character would slow
   // down halfway through blending from walking forwards to strafing.
   const rtm::vqvf half = pk::BlendRootMotion(forwards, side, 0.5f);
   CHECK_THAT(rtm::vector_length3(half.translation), WithinAbs(1.0f, s_Tolerance));
   const float diagonal = std::numbers::sqrt2_v<float> / 2.0f;
   CHECK_THAT(rtm::vector_get_x(half.translation), WithinAbs(diagonal, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(half.translation), WithinAbs(diagonal, s_Tolerance));

   // Distances of different lengths in the same direction blend linearly.
   const rtm::vqvf run = Transform(rtm::quat_identity(), 0.0f, 0.0f, 3.0f);
   CHECK_THAT(rtm::vector_get_z(pk::BlendRootMotion(forwards, run, 0.25f).translation), WithinAbs(1.5f, s_Tolerance));

   // Weights 0 and 1 give the inputs.
   CHECK(IsNear(pk::BlendRootMotion(forwards, side, 0.0f), forwards));
   CHECK(IsNear(pk::BlendRootMotion(forwards, side, 1.0f), side));
}


TEST_CASE("Blending root motion blends turning, and gives no movement for movements that cancel", "[animation][blend]") {
   const rtm::vqvf turnLeft = Transform(RotationY(0.2f), 0.0f, 0.0f, 0.0f);
   const rtm::vqvf still = Transform(rtm::quat_identity(), 0.0f, 0.0f, 0.0f);
   CHECK(IsNear(pk::BlendRootMotion(turnLeft, still, 0.5f), Transform(RotationY(0.1f), 0.0f, 0.0f, 0.0f)));

   const rtm::vqvf forwards = Transform(rtm::quat_identity(), 0.0f, 0.0f, 1.0f);
   const rtm::vqvf backwards = Transform(rtm::quat_identity(), 0.0f, 0.0f, -1.0f);
   CHECK(IsNear(pk::BlendRootMotion(forwards, backwards, 0.5f), still));
}


TEST_CASE("Blending through a bone mask blends each joint by its weight", "[animation][blend][mask]") {
   const std::array a = {Transform(RotationY(0.3f), 0.0f, 0.0f, 0.0f), Transform(rtm::quat_identity(), 0.0f, 0.0f, 0.0f), Transform(rtm::quat_identity(), 2.0f, 0.0f, 0.0f)};
   const std::array b = {Transform(RotationY(-1.0f), 4.0f, 0.0f, 0.0f), Transform(rtm::quat_identity(), 4.0f, 0.0f, 0.0f), Transform(rtm::quat_identity(), 6.0f, 0.0f, 0.0f)};
   const std::array mask = {0.0f, 0.5f, 1.0f};
   std::array<rtm::vqvf, 3> result{};

   pk::BlendPoses(a, b, 1.0f, mask, result);
   // A joint at no weight is a's, exactly.
   CHECK(rtm::quat_near_equal(result[0].rotation, a[0].rotation, 0.0f));
   CHECK(IsNear(result[0], a[0]));
   CHECK_THAT(rtm::vector_get_x(result[1].translation), WithinAbs(2.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(result[2].translation), WithinAbs(6.0f, s_Tolerance));

   // The blend's weight scales the mask's.
   pk::BlendPoses(a, b, 0.5f, mask, result);
   CHECK_THAT(rtm::vector_get_x(result[1].translation), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(result[2].translation), WithinAbs(4.0f, s_Tolerance));

   // An empty mask is every joint.
   pk::BlendPoses(a, b, 0.5f, {}, result);
   CHECK_THAT(rtm::vector_get_x(result[0].translation), WithinAbs(2.0f, s_Tolerance));

   const std::array<float, 2> shortMask = {1.0f, 1.0f};
   CHECK_THROWS_AS(pk::BlendPoses(a, b, 0.5f, shortMask, result), std::invalid_argument);
}


TEST_CASE("Adding an additive pose applies its difference, scaled by the weight", "[animation][blend][additive]") {
   const std::array base = {Transform(RotationY(0.5f), 1.0f, 2.0f, 3.0f, 2.0f)};
   // A difference of a turn of 0.4, a step of 1 along x, and twice the scale.
   const std::array additive = {Transform(RotationY(0.4f), 1.0f, 0.0f, 0.0f, 2.0f)};
   std::array<rtm::vqvf, 1> result{};

   pk::ApplyAdditive(base, additive, 1.0f, {}, result);
   CHECK(IsNear(result[0], Transform(RotationY(0.9f), 2.0f, 2.0f, 3.0f, 4.0f)));

   pk::ApplyAdditive(base, additive, 0.5f, {}, result);
   CHECK(IsNear(result[0], Transform(RotationY(0.7f), 1.5f, 2.0f, 3.0f, 3.0f)));

   // No weight, or a joint the mask leaves out, is the base exactly.
   pk::ApplyAdditive(base, additive, 0.0f, {}, result);
   CHECK(IsNear(result[0], base[0]));
   const std::array mask = {0.0f};
   pk::ApplyAdditive(base, additive, 1.0f, mask, result);
   CHECK(IsNear(result[0], base[0]));

   // An identity difference adds nothing, at any weight.
   const std::array<rtm::vqvf, 1> identity = {rtm::vqv_identity()};
   pk::ApplyAdditive(base, identity, 0.7f, {}, result);
   CHECK(IsNear(result[0], base[0]));
}


TEST_CASE("An additive rotation is applied in the joint's parent's space", "[animation][blend][additive]") {
   // A base turned a quarter turn about y, and a difference of a quarter turn about x. Applied
   // after the base (in the parent's space), the joint's own z axis, which the base turned to
   // point along x, stays along x; applied before (in the joint's), it would be turned to -y.
   const float quarter = std::numbers::pi_v<float> / 2.0f;
   const std::array base = {Transform(RotationY(quarter), 0.0f, 0.0f, 0.0f)};
   const std::array additive = {Transform(rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), quarter), 0.0f, 0.0f, 0.0f)};
   std::array<rtm::vqvf, 1> result{};
   pk::ApplyAdditive(base, additive, 1.0f, {}, result);
   const rtm::vector4f z = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), result[0].rotation);
   CHECK_THAT(rtm::vector_get_x(z), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(z), WithinAbs(0.0f, s_Tolerance));
}
