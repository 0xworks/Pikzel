#include "Pikzel/Renderer/Frustum.h"

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <array>

namespace Pikzel {

bool
IsSphereInFrustum(const rtm::matrix4x4f& viewProjection, const rtm::vector4f center, const float radius) {
   // The rows of the transpose are the columns of the matrix.
   const rtm::matrix4x4f columns = rtm::matrix_transpose(viewProjection);
   const rtm::vector4f x = columns.x_axis;
   const rtm::vector4f y = columns.y_axis;
   const rtm::vector4f z = columns.z_axis;
   const rtm::vector4f w = columns.w_axis;
   const std::array<rtm::vector4f, 6> planes = {
      rtm::vector_add(w, x), // x >= -w
      rtm::vector_sub(w, x), // x <= w
      rtm::vector_add(w, y), // y >= -w
      rtm::vector_sub(w, y), // y <= w
      rtm::vector_sub(w, z), // depth <= w: the near plane, under reversed-Z
      z,                     // depth >= 0: the far plane, if there is one
   };

   const rtm::vector4f point = rtm::vector_set(rtm::vector_get_x(center), rtm::vector_get_y(center), rtm::vector_get_z(center), 1.0f);
   for (const rtm::vector4f& plane : planes) {
      // Scaling the plane so that its normal has unit length makes the equation give the
      // signed distance from the plane, in world units, which can be compared with the
      // radius. A plane at infinity has no normal and constrains nothing.
      const float normalLength = rtm::vector_length3(plane);
      if (normalLength < 1e-12f) {
         continue;
      }
      if (rtm::vector_dot(plane, point) / normalLength < -radius) {
         return false;
      }
   }
   return true;
}

}
