#pragma once

#include <box3d/math_functions.h>

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

// Conversions between the engine's math types (RTM) and Box3D's, at the boundary of the physics
// subsystem. Internal to src/Pikzel/Physics: nothing outside it includes Box3D.
//
// Box3D and RTM agree on conventions, so converting is copying components:
//
//  - Both are right-handed with no built-in up axis. The engine is Y-up, so the physics world's
//    gravity points down -Y (see PhysicsWorld).
//  - Units are metres, kilograms and seconds in both.
//  - A quaternion rotates a vector by q * v * conjugate(q) in both (b3RotateVector and
//    rtm::quat_mul_vector3 give the same result), and both store x, y, z then w. Box3D names
//    the parts v (x, y, z) and s (w).
//
// The conversions take components one at a time rather than copying bytes: an rtm::vector4f is
// a 16-byte SIMD register with an unused w, and a b3Vec3 is three packed floats, so their layouts
// differ, and copying would only work by accident for quaternions.
//
// The functions are named for their types, rather than overloaded, because rtm::vector4f and
// rtm::quatf are the same SIMD register type on most platforms, and so cannot be overloaded on.
//
// Box3D can be built with double precision positions (b3Pos) for very large worlds. The engine
// builds it with single precision, where b3Pos is b3Vec3; ToB3Pos and FromB3Pos keep the code
// correct if that changes.
namespace Pikzel::Box3D {

inline b3Vec3
ToB3Vector(const rtm::vector4f vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
}


inline b3Pos
ToB3Pos(const rtm::vector4f position) {
   return {rtm::vector_get_x(position), rtm::vector_get_y(position), rtm::vector_get_z(position)};
}


inline b3Quat
ToB3Quat(const rtm::quatf rotation) {
   return {{rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation)}, rtm::quat_get_w(rotation)};
}


inline rtm::vector4f
FromB3Vector(const b3Vec3 vector) {
   return rtm::vector_set(vector.x, vector.y, vector.z);
}


inline rtm::vector4f
FromB3Pos(const b3Pos position) {
   return rtm::vector_set(static_cast<float>(position.x), static_cast<float>(position.y), static_cast<float>(position.z));
}


inline rtm::quatf
FromB3Quat(const b3Quat rotation) {
   return rtm::quat_set(rotation.v.x, rotation.v.y, rotation.v.z, rotation.s);
}

}
