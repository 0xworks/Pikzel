#include "Pikzel/Asset/ModelData.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <cmath>
#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


// A translation channel with keys at 1 and 3 seconds, from x = 2 to x = 6.
pk::AnimationChannelData MakeTranslationChannel(const pk::AnimationInterpolation interpolation) {
   return {.path = pk::AnimationPath::Translation, .interpolation = interpolation, .times = {1.0f, 3.0f}, .values = {rtm::vector_set(2.0f, 0.0f, 0.0f), rtm::vector_set(6.0f, 0.0f, 0.0f)}};
}

}


TEST_CASE("Linear animation channels interpolate between keys and hold beyond them", "[asset][animation]") {
   const pk::AnimationChannelData channel = MakeTranslationChannel(pk::AnimationInterpolation::Linear);
   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 0.0f)), WithinAbs(2.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 1.0f)), WithinAbs(2.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 1.5f)), WithinAbs(3.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 3.0f)), WithinAbs(6.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 9.0f)), WithinAbs(6.0f, s_Tolerance));
}


TEST_CASE("Step animation channels hold each key until the next", "[asset][animation]") {
   const pk::AnimationChannelData channel = MakeTranslationChannel(pk::AnimationInterpolation::Step);
   CHECK(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 2.9f)) == 2.0f);
   CHECK(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 3.0f)) == 6.0f);
}


TEST_CASE("Cubic spline animation channels follow glTF's Hermite spline", "[asset][animation]") {
   // Keys at 0 and 2 seconds, from 0 to 1, leaving the first key with a slope of 1 per second
   // and arriving at the second flat. Each key has an in-tangent, value and out-tangent.
   pk::AnimationChannelData channel{.path = pk::AnimationPath::Translation, .interpolation = pk::AnimationInterpolation::CubicSpline, .times = {0.0f, 2.0f}};
   channel.values = {rtm::vector_zero(), rtm::vector_set(0.0f), rtm::vector_set(1.0f), rtm::vector_zero(), rtm::vector_set(1.0f), rtm::vector_zero()};

   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 0.0f)), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 2.0f)), WithinAbs(1.0f, s_Tolerance));
   // Halfway, s = 0.5: 0.5 * v0 + 0.125 * (2 * 1) + 0.5 * v1 - 0.125 * (2 * 0) = 0.75.
   CHECK_THAT(rtm::vector_get_x(pk::SampleAnimationChannel(channel, 1.0f)), WithinAbs(0.75f, s_Tolerance));
}


TEST_CASE("Linear rotation channels turn spherically, the shorter way round", "[asset][animation]") {
   // From no turn to a quarter turn about z, stored as -q so that the direct path would be
   // the longer one. A third of the way is a twelfth of a turn, as slerp keeps the speed
   // even.
   const float pi = std::numbers::pi_v<float>;
   pk::AnimationChannelData channel{.path = pk::AnimationPath::Rotation, .times = {0.0f, 3.0f}};
   channel.values = {rtm::vector_set(0.0f, 0.0f, 0.0f, 1.0f), rtm::vector_set(0.0f, 0.0f, -std::sin(pi / 4.0f), -std::cos(pi / 4.0f))};
   const rtm::vector4f rotation = pk::SampleAnimationChannel(channel, 1.0f);
   const float sign = rtm::vector_get_w(rotation) < 0.0f ? -1.0f : 1.0f;
   CHECK_THAT(sign * rtm::vector_get_z(rotation), WithinAbs(std::sin(pi / 12.0f), s_Tolerance));
   CHECK_THAT(sign * rtm::vector_get_w(rotation), WithinAbs(std::cos(pi / 12.0f), s_Tolerance));
}
