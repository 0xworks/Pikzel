#include "Pikzel/Animation/Skeleton.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


rtm::vqvf
MakeTransform(const rtm::quatf rotation, const float x, const float y, const float z, const float scale = 1.0f) {
   return rtm::vqv_set(rotation, rtm::vector_set(x, y, z), rtm::vector_set(scale));
}


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return MakeTransform(rtm::quat_identity(), x, y, z);
}


// A leg: hip at (0, 1, 0) turned a quarter turn about z, knee 0.5 along the hip's x axis
// (straight down, once turned), and a foot 0.4 further, with an unrelated root beside it.
pk::Skeleton
MakeLeg() {
   const rtm::quatf quarterTurn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), -std::numbers::pi_v<float> / 2.0f);
   return pk::Skeleton(
      {"Hip", "Knee", "Foot", "Prop"},
      {pk::NoParent, 0, 1, pk::NoParent},
      {MakeTransform(quarterTurn, 0.0f, 1.0f, 0.0f, 2.0f), Translation(0.25f, 0.0f, 0.0f), Translation(0.2f, 0.0f, 0.0f), Translation(5.0f, 0.0f, 0.0f)}
   );
}


void
CheckVector3(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}

}


TEST_CASE("A skeleton's joints must come after their parents", "[animation][skeleton]") {
   const std::vector<rtm::vqvf> pose(2, Translation(0.0f, 0.0f, 0.0f));

   CHECK_NOTHROW(pk::Skeleton({"A", "B"}, {pk::NoParent, 0}, pose));
   CHECK_THROWS_AS(pk::Skeleton({"A", "B"}, {1, pk::NoParent}, pose), std::invalid_argument);
   CHECK_THROWS_AS(pk::Skeleton({"A", "B"}, {pk::NoParent, 1}, pose), std::invalid_argument);
   CHECK_THROWS_AS(pk::Skeleton({"A", "B"}, {pk::NoParent}, pose), std::invalid_argument);
   CHECK_THROWS_AS(pk::Skeleton({"A"}, {pk::NoParent, 0}, pose), std::invalid_argument);
}


TEST_CASE("A skeleton's model space rest pose combines each joint with its parents", "[animation][skeleton]") {
   const pk::Skeleton skeleton = MakeLeg();
   REQUIRE(skeleton.GetJointCount() == 4);
   const auto model = skeleton.GetModelRestPose();

   // The hip's scale of 2 doubles its children's offsets, and its turn points them down.
   CheckVector3(model[0].translation, 0.0f, 1.0f, 0.0f);
   CheckVector3(model[1].translation, 0.0f, 0.5f, 0.0f);
   CheckVector3(model[2].translation, 0.0f, 0.1f, 0.0f);
   CheckVector3(model[3].translation, 5.0f, 0.0f, 0.0f);

   // LocalToModel does the same for any pose.
   std::vector<rtm::vqvf> computed(skeleton.GetJointCount());
   pk::LocalToModel(skeleton, skeleton.GetRestPose(), computed);
   for (uint32_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
      CheckVector3(computed[joint].translation, rtm::vector_get_x(model[joint].translation), rtm::vector_get_y(model[joint].translation), rtm::vector_get_z(model[joint].translation));
   }
}


TEST_CASE("A skeleton's inverse model rest pose undoes its model rest pose", "[animation][skeleton]") {
   const pk::Skeleton skeleton = MakeLeg();
   const auto model = skeleton.GetModelRestPose();
   const auto inverse = skeleton.GetInverseModelRestPose();
   const rtm::vector4f point = rtm::vector_set(0.3f, -0.7f, 1.1f);
   for (uint32_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
      const rtm::vector4f roundTrip = rtm::vqv_mul_point3(rtm::vqv_mul_point3(point, model[joint]), inverse[joint]);
      CheckVector3(roundTrip, 0.3f, -0.7f, 1.1f);
   }
}


TEST_CASE("A skeleton's joint lengths reach to the first child, or half the parent's for a leaf", "[animation][skeleton]") {
   const pk::Skeleton skeleton = MakeLeg();
   const auto lengths = skeleton.GetJointLengths();
   CHECK_THAT(lengths[0], WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(lengths[1], WithinAbs(0.4f, s_Tolerance));
   CHECK_THAT(lengths[2], WithinAbs(0.2f, s_Tolerance));
   // A root with no children has nothing to measure against.
   CHECK(lengths[3] == 0.0f);
}


TEST_CASE("A skeleton's joints can be found by name", "[animation][skeleton]") {
   const pk::Skeleton skeleton = MakeLeg();
   CHECK(skeleton.FindJoint("Knee") == uint16_t{1});
   CHECK_FALSE(skeleton.FindJoint("Elbow"));
}
