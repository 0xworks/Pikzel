#include "PikzelEd/EditorCamera.h"
#include "Pikzel/Renderer/Camera.h"

#include <algorithm>
#include <cmath>

namespace Pikzel {

EditorCamera::EditorCamera(const rtm::vector4f& target, const float distance)
: m_Target(target), m_Distance(distance), m_MinDistance(distance * 1e-4f) {}


void EditorCamera::Update(const CameraInput& input) {
   constexpr float pi = std::numbers::pi_v<float>;

   if (input.isOrbiting) {
      constexpr float radiansPerPixel = 0.005f;
      m_Yaw -= input.deltaX * radiansPerPixel;
      // Stop short of straight up or down, where the view direction would be parallel to the
      // up vector and the look-at matrix undefined.
      constexpr float pitchLimit = 0.49f * pi;
      m_Pitch = std::clamp(m_Pitch + input.deltaY * radiansPerPixel, -pitchLimit, pitchLimit);
   }

   if (input.isPanning) {
      // Move the target so that the point under the cursor follows it. At the target's
      // distance the view is 2 * distance * tan(fov / 2) high, spread over the viewport's
      // height.
      const float worldPerPixel = 2.0f * m_Distance * std::tan(m_VerticalFov / 2.0f) / std::max(input.viewportHeight, 1.0f);
      const rtm::vector4f forward = GetForward();
      const rtm::vector4f right = rtm::vector_normalize3(rtm::vector_cross3(forward, rtm::vector_set(0.0f, 1.0f, 0.0f)));
      const rtm::vector4f up = rtm::vector_cross3(right, forward);
      // Screen y grows downwards, world up is the other way.
      m_Target = rtm::vector_add(m_Target, rtm::vector_mul(right, -input.deltaX * worldPerPixel));
      m_Target = rtm::vector_add(m_Target, rtm::vector_mul(up, input.deltaY * worldPerPixel));
   }

   // Each notch moves a fixed fraction of the way in or out, so zooming feels the same
   // whatever the distance.
   m_Distance = std::max(m_Distance * std::pow(0.85f, input.scroll), m_MinDistance);
}


void EditorCamera::FrameSphere(const rtm::vector4f& center, const float radius) {
   m_Target = center;
   // Far enough back for the sphere to fill the view vertically, with a margin.
   m_Distance = 1.1f * radius / std::sin(m_VerticalFov / 2.0f);
   m_MinDistance = m_Distance * 1e-4f;
}


rtm::vector4f EditorCamera::GetPosition() const {
   const float cosPitch = std::cos(m_Pitch);
   const rtm::vector4f offset = rtm::vector_set(cosPitch * std::sin(m_Yaw), std::sin(m_Pitch), cosPitch * std::cos(m_Yaw));
   return rtm::vector_add(m_Target, rtm::vector_mul(offset, m_Distance));
}


rtm::vector4f EditorCamera::GetForward() const {
   return rtm::vector_normalize3(rtm::vector_sub(m_Target, GetPosition()));
}


rtm::matrix4x4f EditorCamera::GetViewMatrix() const {
   return CreateLookAtMatrix(GetPosition(), m_Target, rtm::vector_set(0.0f, 1.0f, 0.0f));
}


float EditorCamera::GetVerticalFov() const {
   return m_VerticalFov;
}


float EditorCamera::GetDistance() const {
   return m_Distance;
}

}
