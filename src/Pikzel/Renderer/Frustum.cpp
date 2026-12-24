#include "Pikzel/Renderer/Frustum.h"

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

namespace Pikzel {

Frustum
CreateFrustum(const rtm::matrix4x4f& viewProjection) {
   // The rows of the transpose are the columns of the matrix.
   const rtm::matrix4x4f columns = rtm::matrix_transpose(viewProjection);
   const rtm::vector4f x = columns.x_axis;
   const rtm::vector4f y = columns.y_axis;
   const rtm::vector4f z = columns.z_axis;
   const rtm::vector4f w = columns.w_axis;
   Frustum frustum;
   frustum.planes = {
      rtm::vector_add(w, x), // x >= -w
      rtm::vector_sub(w, x), // x <= w
      rtm::vector_add(w, y), // y >= -w
      rtm::vector_sub(w, y), // y <= w
      rtm::vector_sub(w, z), // depth <= w: the near plane, under reversed-Z
      z,                     // depth >= 0: the far plane, if there is one
   };
   for (rtm::vector4f& plane : frustum.planes) {
      // Scaling the plane so that its normal has unit length makes the equation give the
      // signed distance from the plane, in world units, which can be compared with a
      // radius. A plane at infinity has no normal and constrains nothing.
      const float normalLength = rtm::vector_length3(plane);
      plane = normalLength < 1e-12f ? rtm::vector_zero() : rtm::vector_div(plane, rtm::vector_set(normalLength));
   }
   return frustum;
}


bool
IsSphereInFrustum(const Frustum& frustum, const rtm::vector4f center, const float radius) {
   const rtm::vector4f point = rtm::vector_set_w(center, 1.0f);
   for (const rtm::vector4f& plane : frustum.planes) {
      if (rtm::vector_dot(plane, point) < -radius) {
         return false;
      }
   }
   return true;
}

}
