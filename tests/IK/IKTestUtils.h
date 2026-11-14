#pragma once

#include <catch2/catch_test_macros.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>

// Helpers shared by the IK tests.
namespace IKTest {

inline void CheckNear(const rtm::vector4f& a, const rtm::vector4f& b, const float tolerance = 1e-5f) {
   INFO("(" << rtm::vector_get_x(a) << ", " << rtm::vector_get_y(a) << ", " << rtm::vector_get_z(a) << ") vs (" << rtm::vector_get_x(b) << ", " << rtm::vector_get_y(b) << ", " << rtm::vector_get_z(b) << ")");
   CHECK(rtm::vector_distance3(a, b) <= tolerance);
}


// q and -q are the same rotation, so rotations are compared by the size of their dot product.
// Named apart from CheckNear, as rtm::quatf and rtm::vector4f are one type with SSE.
inline void CheckRotationNear(const rtm::quatf& a, const rtm::quatf& b, const float tolerance = 1e-4f) {
   CHECK(std::abs(rtm::quat_dot(a, b)) >= 1.0f - tolerance);
}


inline rtm::quatf AxisAngle(const float x, const float y, const float z, const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(x, y, z)), angle);
}


// A model space joint at a position, turned by rotation, with no scale.
inline rtm::vqvf Joint(const float x, const float y, const float z, const rtm::quatf& rotation = rtm::quat_identity()) {
   return rtm::vqv_set(rotation, rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}

}
