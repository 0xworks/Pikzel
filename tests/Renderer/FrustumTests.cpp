#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/Frustum.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <numbers>

namespace pk = Pikzel;


TEST_CASE("Spheres are culled against a perspective frustum", "[renderer][frustum]") {
   // A camera at the origin looking down -Z, with a 90 degree field of view, so the side
   // planes are at 45 degrees.
   const auto view = pk::CreateLookAtMatrix(rtm::vector_zero(), rtm::vector_set(0.0f, 0.0f, -1.0f), rtm::vector_set(0.0f, 1.0f, 0.0f));
   const auto viewProjection = rtm::matrix_mul(view, pk::CreatePerspectiveMatrix(std::numbers::pi_v<float> / 2.0f, 1.0f, 0.1f));

   CHECK(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(0.0f, 0.0f, -5.0f), 0.5f));
   // Behind the camera.
   CHECK_FALSE(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(0.0f, 0.0f, 5.0f), 0.5f));
   // Off to the right, beyond the 45 degree plane by more than the radius...
   CHECK_FALSE(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(8.0f, 0.0f, -5.0f), 0.5f));
   // ...unless big enough to reach back in.
   CHECK(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(8.0f, 0.0f, -5.0f), 2.5f));
   // Above, beyond the top plane.
   CHECK_FALSE(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(0.0f, 8.0f, -5.0f), 0.5f));
   // There is no far plane: however far away, a sphere in front is kept.
   CHECK(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(0.0f, 0.0f, -1e6f), 0.5f));
}


TEST_CASE("Spheres are culled against an orthographic box, far plane included", "[renderer][frustum]") {
   const auto view = pk::CreateLookAtMatrix(rtm::vector_zero(), rtm::vector_set(0.0f, 0.0f, -1.0f), rtm::vector_set(0.0f, 1.0f, 0.0f));
   const auto viewProjection = rtm::matrix_mul(view, pk::CreateOrthographicMatrix(4.0f, 4.0f, 1.0f, 10.0f));

   CHECK(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(1.5f, -1.5f, -5.0f), 0.1f));
   CHECK_FALSE(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(0.0f, 0.0f, -12.0f), 1.0f));
   CHECK(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(0.0f, 0.0f, -10.5f), 1.0f));
   CHECK_FALSE(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(0.0f, 0.0f, -0.5f), 0.25f));
   CHECK_FALSE(pk::IsSphereInFrustum(viewProjection, rtm::vector_set(3.0f, 0.0f, -5.0f), 0.5f));
}
