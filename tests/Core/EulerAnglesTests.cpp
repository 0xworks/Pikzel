#include "Pikzel/Core/EulerAngles.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <cstddef>

namespace pk = Pikzel;

namespace {

void
CheckSameRotation(const rtm::quatf& a, const rtm::quatf& b) {
   // A quaternion and its negation are the same rotation.
   CHECK(std::abs(static_cast<float>(rtm::quat_dot(a, b))) == Catch::Approx(1.0f).margin(1e-5f));
}

}


TEST_CASE("Euler angles rotate about X, then Y, then Z", "[Core][EulerAngles]") {
   // Y goes to Z about X, then to X about Y, then to Y about Z.
   const rtm::vector4f rotated = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 1.0f, 0.0f), pk::FromEulerDegrees({90.0f, 90.0f, 90.0f}));
   CHECK(static_cast<float>(rtm::vector_get_x(rotated)) == Catch::Approx(0.0f).margin(1e-5f));
   CHECK(static_cast<float>(rtm::vector_get_y(rotated)) == Catch::Approx(1.0f).margin(1e-5f));
   CHECK(static_cast<float>(rtm::vector_get_z(rotated)) == Catch::Approx(0.0f).margin(1e-5f));
}


TEST_CASE("Euler angles come back from a rotation", "[Core][EulerAngles]") {
   const std::array<float, 3> angles = pk::ToEulerDegrees(pk::FromEulerDegrees({20.0f, -35.0f, 140.0f}));
   CHECK(angles[0] == Catch::Approx(20.0f).margin(1e-3f));
   CHECK(angles[1] == Catch::Approx(-35.0f).margin(1e-3f));
   CHECK(angles[2] == Catch::Approx(140.0f).margin(1e-3f));
}


TEST_CASE("Of the angles that give a rotation, those closest to the reference are found", "[Core][EulerAngles]") {
   // The last two are the first and second sets with whole turns added.
   using Angles = std::array<float, 3>;
   const rtm::quatf rotation = pk::FromEulerDegrees({0.0f, 100.0f, 0.0f});
   for (const Angles& expected : {Angles{0.0f, 100.0f, 0.0f}, Angles{180.0f, 80.0f, 180.0f}, Angles{0.0f, 460.0f, -360.0f}, Angles{-180.0f, 80.0f, 540.0f}}) {
      const Angles angles = pk::ToEulerDegrees(rotation, {expected[0] + 5.0f, expected[1] - 5.0f, expected[2] + 5.0f});
      for (std::size_t i = 0; i < angles.size(); ++i) {
         CAPTURE(expected, i);
         CHECK(angles[i] == Catch::Approx(expected[i]).margin(1e-2f));
      }
   }
   // Without one, the simplest.
   CHECK(pk::ToEulerDegrees(rotation)[1] == Catch::Approx(100.0f).margin(1e-2f));
}


TEST_CASE("Euler angles give the same rotation at and near the poles", "[Core][EulerAngles]") {
   for (const float pole : {90.0f, -90.0f}) {
      for (const float offset : {0.0f, 0.001f, 0.01f, 0.02f, 0.1f, -0.01f}) {
         for (const float x : {0.0f, 30.0f, 170.0f}) {
            const rtm::quatf rotation = pk::FromEulerDegrees({x, pole + offset, 40.0f});
            CAPTURE(x, pole, offset);
            CheckSameRotation(pk::FromEulerDegrees(pk::ToEulerDegrees(rotation)), rotation);
         }
      }
      // X stays as it was, where any X would do.
      CHECK(pk::ToEulerDegrees(pk::FromEulerDegrees({30.0f, pole, 40.0f}), {30.0f, pole, 40.0f})[2] == Catch::Approx(40.0f).margin(1e-2f));
   }
}
