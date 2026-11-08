#include "Pikzel/Scene/Components/Transform.h"

#include <rtm/matrix3x3f.h>
#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

namespace Pikzel {

namespace {

// Below this length an axis is treated as collapsed: its scale is zero and it has no
// direction to contribute to the rotation.
constexpr float s_MinAxisLength = 1e-6f;


// A unit vector perpendicular to v, which must have unit length.
rtm::vector4f AnyPerpendicular(const rtm::vector4f v) {
   // Crossing with the world axis least aligned with v keeps the result well away from zero.
   const float absX = rtm::scalar_abs(rtm::vector_get_x(v));
   const float absY = rtm::scalar_abs(rtm::vector_get_y(v));
   const float absZ = rtm::scalar_abs(rtm::vector_get_z(v));
   rtm::vector4f other = rtm::vector_set(0.0f, 0.0f, 1.0f);
   if (absX <= absY && absX <= absZ) {
      other = rtm::vector_set(1.0f, 0.0f, 0.0f);
   } else if (absY <= absZ) {
      other = rtm::vector_set(0.0f, 1.0f, 0.0f);
   }
   return rtm::vector_normalize3(rtm::vector_cross3(v, other));
}

}


// With row vectors, a Transform's matrix has the entity's local X, Y and Z axes, as seen in
// the parent's space, as its first three rows: each is a rotated unit axis times that axis's
// scale. The last row is the translation. So the scale is each row's length, and dividing it
// out leaves the rotation's axes.
//
// When the matrix has shear those axes are not perpendicular, and no rotation has them. They
// are made perpendicular with the Gram-Schmidt process: X keeps its direction, Y loses the
// part of it that lies along X, and Z is whatever is perpendicular to both. That keeps the X
// axis exact and the Y axis in the same plane, which is what a viewer notices most, and it is
// cheap. (The closest rotation in the least-squares sense comes from a polar decomposition,
// which needs an iterative solve or an SVD; nothing here needs that precision.)
Transform TransformFromMatrix(const rtm::matrix3x4f& matrix) {
   rtm::vector4f x = matrix.x_axis;
   const rtm::vector4f y = matrix.y_axis;
   const rtm::vector4f z = matrix.z_axis;

   float scaleX = rtm::vector_length3(x);
   const float scaleY = rtm::vector_length3(y);
   const float scaleZ = rtm::vector_length3(z);

   // A rotation keeps handedness. If the axes are left-handed, the matrix mirrors, and the
   // mirror is put into the X scale so that what remains is a rotation.
   const float determinant = rtm::vector_dot3(rtm::vector_cross3(x, y), z);
   if (determinant < 0.0f) {
      scaleX = -scaleX;
      x = rtm::vector_neg(x);
   }

   // Unit axes for the rotation. A collapsed axis has no direction, so one is made up from
   // the others: X from Y x Z, or any direction perpendicular to whichever axis is left.
   const bool hasX = rtm::scalar_abs(scaleX) > s_MinAxisLength;
   const bool hasY = scaleY > s_MinAxisLength;
   const bool hasZ = scaleZ > s_MinAxisLength;

   rtm::vector4f rotationX = rtm::vector_set(1.0f, 0.0f, 0.0f);
   if (hasX) {
      rotationX = rtm::vector_normalize3(x);
   } else if (hasY && hasZ && rtm::vector_length3(rtm::vector_cross3(y, z)) > s_MinAxisLength) {
      rotationX = rtm::vector_normalize3(rtm::vector_cross3(y, z));
   } else if (hasY) {
      rotationX = AnyPerpendicular(rtm::vector_normalize3(y));
   } else if (hasZ) {
      rotationX = AnyPerpendicular(rtm::vector_normalize3(z));
   }

   // Gram-Schmidt: the part of Y perpendicular to X. If Y is collapsed or parallel to X, Z
   // gives Y instead (Y = Z x X), and failing that any perpendicular direction will do.
   const auto perpendicularToX = [&rotationX](const rtm::vector4f v) {
      return rtm::vector_sub(v, rtm::vector_mul(rotationX, rtm::vector_dot3(v, rotationX)));
   };
   rtm::vector4f rotationY = AnyPerpendicular(rotationX);
   if (const rtm::vector4f fromY = perpendicularToX(y); rtm::vector_length3(fromY) > s_MinAxisLength) {
      rotationY = rtm::vector_normalize3(fromY);
   } else if (const rtm::vector4f fromZ = perpendicularToX(z); rtm::vector_length3(fromZ) > s_MinAxisLength) {
      rotationY = rtm::vector_cross3(rtm::vector_normalize3(fromZ), rotationX);
   }
   const rtm::vector4f rotationZ = rtm::vector_cross3(rotationX, rotationY);

   return Transform{
      .Translation = rtm::vector_set(rtm::vector_get_x(matrix.w_axis), rtm::vector_get_y(matrix.w_axis), rtm::vector_get_z(matrix.w_axis), 0.0f),
      .Rotation = rtm::quat_normalize(rtm::quat_from_matrix(rtm::matrix_set(rotationX, rotationY, rotationZ))),
      .Scale = rtm::vector_set(scaleX, scaleY, scaleZ, 0.0f),
   };
}

}
