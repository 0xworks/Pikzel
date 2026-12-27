#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Curves.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


// A clip of one joint, two seconds long in three frames, with the given curves.
pk::Clip
MakeClip(std::vector<pk::ClipCurve> curves) {
   return pk::Clip(2.0f, 3, std::vector<pk::ClipJoint>(1), {}, {}, {}, {}, {}, false, {}, std::move(curves));
}

}


TEST_CASE("Curves are sampled between frames, clamped to the clip, in order of name", "[animation][curves]") {
   const pk::Clip clip = MakeClip({{.name = "Smile", .values = {0.0f, 1.0f, 0.5f}}, {.name = "Reach", .values = {0.25f}}});
   pk::CurveValues values = {{.name = "Old", .value = 9.0f}};
   pk::SampleCurves(clip, 0.5f, values);
   CHECK(values == pk::CurveValues{{.name = "Reach", .value = 0.25f}, {.name = "Smile", .value = 0.5f}});
   pk::SampleCurves(clip, 1.5f, values);
   CHECK_THAT(pk::FindCurveValue(values, "Smile").value(), WithinAbs(0.75f, s_Tolerance));
   pk::SampleCurves(clip, 5.0f, values);
   CHECK_THAT(pk::FindCurveValue(values, "Smile").value(), WithinAbs(0.5f, s_Tolerance));
   CHECK_FALSE(pk::FindCurveValue(values, "Old").has_value());
   CHECK_FALSE(pk::FindCurveValue({}, "Smile").has_value());
}


TEST_CASE("Clips check their curves", "[animation][curves]") {
   CHECK_THROWS_AS(MakeClip({{.name = "Short", .values = {0.0f, 1.0f}}}), std::invalid_argument);
   CHECK_THROWS_AS(MakeClip({{.name = "Empty"}}), std::invalid_argument);
   CHECK_THROWS_AS(MakeClip({{.name = "Bad", .values = {std::numeric_limits<float>::quiet_NaN()}}}), std::invalid_argument);
   CHECK_THROWS_AS(MakeClip({{.name = "Twice", .values = {0.0f}}, {.name = "Twice", .values = {1.0f}}}), std::invalid_argument);
}


TEST_CASE("Copies of a clip keep its curves", "[animation][curves]") {
   const std::vector<pk::ClipCurve> curves = {{.name = "Smile", .values = {0.0f, 1.0f, 0.5f}}};
   const pk::Clip clip = MakeClip(curves);
   const auto getCurves = [](const pk::Clip& copy) {
      return std::vector(copy.GetCurves().begin(), copy.GetCurves().end());
   };
   CHECK(getCurves(pk::ReplaceWarpWindows(clip, {})) == curves);
   CHECK(getCurves(pk::RemoveRootMotion(clip)) == curves);
   CHECK(getCurves(pk::MakeAdditiveClip(clip, std::vector<rtm::vqvf>{rtm::vqv_identity()})) == curves);
}


TEST_CASE("Blended curves fade, one that a side does not have counting as 0 there", "[animation][curves]") {
   pk::CurveValues values = {{.name = "A", .value = 1.0f}, {.name = "C", .value = 0.5f}};
   const pk::CurveValues other = {{.name = "B", .value = 1.0f}, {.name = "C", .value = 1.0f}};
   pk::BlendCurves(values, other, 0.25f);
   REQUIRE(values.size() == 3);
   CHECK_THAT(pk::FindCurveValue(values, "A").value(), WithinAbs(0.75f, s_Tolerance));
   CHECK_THAT(pk::FindCurveValue(values, "B").value(), WithinAbs(0.25f, s_Tolerance));
   CHECK_THAT(pk::FindCurveValue(values, "C").value(), WithinAbs(0.625f, s_Tolerance));
}


TEST_CASE("Additive curves are added by their weight", "[animation][curves]") {
   pk::CurveValues values = {{.name = "A", .value = 1.0f}};
   pk::AddCurves(values, pk::CurveValues{{.name = "A", .value = 0.5f}, {.name = "B", .value = 1.0f}}, 0.5f);
   CHECK(values == pk::CurveValues{{.name = "A", .value = 1.25f}, {.name = "B", .value = 0.5f}});
}


TEST_CASE("Mirrored curves swap the names of the body's sides, and stay in order", "[animation][curves]") {
   pk::CurveValues values = {{.name = "LeftFootPlant", .value = 1.0f}, {.name = "RightFootPlant", .value = 0.25f}, {.name = "Smile", .value = 0.5f}, {.name = "Wink_l", .value = 0.75f}};
   pk::MirrorCurves(values);
   CHECK(values == pk::CurveValues{{.name = "LeftFootPlant", .value = 0.25f}, {.name = "RightFootPlant", .value = 1.0f}, {.name = "Smile", .value = 0.5f}, {.name = "Wink_r", .value = 0.75f}});
}


TEST_CASE("Keyed curves are resampled at a clip's frames, and turned back into keys", "[animation][curves]") {
   // Out of order, and holding the first and last values beyond them.
   const pk::KeyedCurve keyed{.name = "Smile", .keys = {{.time = 1.0f, .value = 1.0f}, {.time = 0.5f, .value = 0.0f}}};
   const pk::ClipCurve curve = pk::MakeClipCurve(keyed, 2.0f, 9);
   CHECK(curve.name == "Smile");
   CHECK(curve.values == std::vector<float>{0.0f, 0.0f, 0.0f, 0.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f});

   // Keys only at the ends and the corners.
   const pk::KeyedCurve back = pk::MakeKeyedCurve(curve, 2.0f);
   CHECK(back.keys == std::vector<pk::CurveKey>{{.time = 0.0f, .value = 0.0f}, {.time = 0.5f, .value = 0.0f}, {.time = 1.0f, .value = 1.0f}, {.time = 2.0f, .value = 1.0f}});
   CHECK(pk::MakeClipCurve(back, 2.0f, 9) == curve);

   // One that never changes is one value, and one without keys is 0. Two keys at one time are a step.
   CHECK(pk::MakeClipCurve({.name = "Held", .keys = {{.time = 1.0f, .value = 0.5f}}}, 2.0f, 9).values == std::vector<float>{0.5f});
   CHECK(pk::MakeClipCurve({.name = "None"}, 2.0f, 9).values == std::vector<float>{0.0f});
   CHECK(pk::MakeClipCurve({.name = "Step", .keys = {{.time = 1.0f, .value = 0.0f}, {.time = 1.0f, .value = 1.0f}}}, 2.0f, 3).values == std::vector<float>{0.0f, 1.0f, 1.0f});
}
