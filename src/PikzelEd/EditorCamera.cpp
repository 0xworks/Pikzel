#include "PikzelEd/EditorCamera.h"
#include "Pikzel/Renderer/Camera.h"

#include <algorithm>
#include <cmath>

namespace Pikzel {

namespace {

// How close zooming gets to the target, and how far flying goes in a second, as fractions of
// the distance the camera was framed from. Tying both to the scene's size makes them work the
// same for a teapot and a cathedral.
constexpr float s_MinDistanceFraction = 0.05f;
constexpr float s_FlySpeedFraction = 0.1f;

// The wheel changes flying's speed by this factor per notch, within this factor either side
// of the starting speed.
constexpr float s_FlySpeedStep = 1.25f;
constexpr float s_FlySpeedRange = 100.0f;
constexpr float s_FastFlyFactor = 4.0f;

const rtm::vector4f s_WorldUp = rtm::vector_set(0.0f, 1.0f, 0.0f);

}


EditorCamera::EditorCamera(const rtm::vector4f& target, const float distance)
: m_Target(target)
, m_Distance(distance)
, m_MinDistance(distance * s_MinDistanceFraction)
, m_FlySpeed(distance * s_FlySpeedFraction)
, m_DefaultFlySpeed(m_FlySpeed) {}


void
EditorCamera::Update(const CameraInput& input) {
   constexpr float pi = std::numbers::pi_v<float>;

   if (input.isOrbiting || input.isFlying) {
      // The same mouse movement turns the view the same way in both modes. What differs is the
      // point that stays put: orbiting keeps the target, flying keeps the camera.
      const rtm::vector4f position = GetPosition();
      constexpr float radiansPerPixel = 0.005f;
      m_Yaw -= input.deltaX * radiansPerPixel;
      // Stop short of straight up or down, where the view direction would be parallel to the
      // up vector and the look-at matrix undefined.
      constexpr float pitchLimit = 0.49f * pi;
      m_Pitch = std::clamp(m_Pitch + input.deltaY * radiansPerPixel, -pitchLimit, pitchLimit);
      if (input.isFlying) {
         m_Target = rtm::vector_sub(position, rtm::vector_mul(GetOffsetDirection(), m_Distance));
      }
   }

   if (input.isPanning) {
      // Move the target so that the point under the cursor follows it. At the target's
      // distance the view is 2 * distance * tan(fov / 2) high, spread over the viewport's
      // height.
      const float worldPerPixel = 2.0f * m_Distance * std::tan(m_VerticalFov / 2.0f) / std::max(input.viewportHeight, 1.0f);
      const rtm::vector4f forward = GetForward();
      const rtm::vector4f right = rtm::vector_normalize3(rtm::vector_cross3(forward, s_WorldUp));
      const rtm::vector4f up = rtm::vector_cross3(right, forward);
      // Screen y grows downwards, world up is the other way.
      m_Target = rtm::vector_add(m_Target, rtm::vector_mul(right, -input.deltaX * worldPerPixel));
      m_Target = rtm::vector_add(m_Target, rtm::vector_mul(up, input.deltaY * worldPerPixel));
   }

   if (input.isFlying) {
      Fly(input);
   } else if (input.scroll != 0.0f) {
      Zoom(input.scroll);
   }
}


void
EditorCamera::Fly(const CameraInput& input) {
   // While flying the wheel sets the speed, as in most editors: a scene's interesting parts
   // can be centimetres or kilometres apart.
   m_FlySpeed = std::clamp(m_FlySpeed * std::pow(s_FlySpeedStep, input.scroll), m_DefaultFlySpeed / s_FlySpeedRange, m_DefaultFlySpeed * s_FlySpeedRange);

   // Forward follows the view, so looking down and moving forward descends. Right stays level,
   // and up is the world's, so strafing and rising do not depend on the pitch.
   const rtm::vector4f forward = GetForward();
   const rtm::vector4f right = rtm::vector_normalize3(rtm::vector_cross3(forward, s_WorldUp));
   rtm::vector4f direction = rtm::vector_mul(forward, input.moveForward);
   direction = rtm::vector_add(direction, rtm::vector_mul(right, input.moveRight));
   direction = rtm::vector_add(direction, rtm::vector_mul(s_WorldUp, input.moveUp));
   const float length = rtm::vector_length3(direction);
   if (length < 1e-6f) {
      return;
   }

   // Moving diagonally is no faster than moving straight.
   const float speed = m_FlySpeed * (input.isMovingFast ? s_FastFlyFactor : 1.0f);
   const float step = speed * input.deltaTime / std::max(length, 1.0f);
   m_Target = rtm::vector_add(m_Target, rtm::vector_mul(direction, step));
}


void
EditorCamera::Zoom(const float scroll) {
   // Each notch moves a fixed fraction of the way in or out, so zooming feels the same
   // whatever the distance.
   const float zoomed = m_Distance * std::pow(0.85f, scroll);
   if (zoomed >= m_MinDistance) {
      m_Distance = zoomed;
      return;
   }

   // A fraction of the way gets ever smaller close to the target, so zooming in would stall.
   // Instead, the camera moves as far as the zoom asks, stopping at the minimum distance, and
   // the target goes the rest of the way ahead of it. The camera keeps moving forward, as if
   // the wheel were pushing it through the target. Zooming out again starts from there.
   const float travel = m_Distance - zoomed;
   const float push = travel - (m_Distance - m_MinDistance);
   m_Target = rtm::vector_add(m_Target, rtm::vector_mul(GetForward(), push));
   m_Distance = m_MinDistance;
}


void
EditorCamera::FrameSphere(const rtm::vector4f& center, const float radius) {
   FocusSphere(center, radius);
   m_DefaultFlySpeed = m_Distance * s_FlySpeedFraction;
   m_FlySpeed = m_DefaultFlySpeed;
}


void
EditorCamera::FocusSphere(const rtm::vector4f& center, const float radius) {
   m_Target = center;
   // Far enough back for the sphere to fill the view vertically, with a margin.
   m_Distance = 1.1f * radius / std::sin(m_VerticalFov / 2.0f);
   m_MinDistance = m_Distance * s_MinDistanceFraction;
}


rtm::vector4f
EditorCamera::GetOffsetDirection() const {
   const float cosPitch = std::cos(m_Pitch);
   return rtm::vector_set(cosPitch * std::sin(m_Yaw), std::sin(m_Pitch), cosPitch * std::cos(m_Yaw));
}


rtm::vector4f
EditorCamera::GetPosition() const {
   return rtm::vector_add(m_Target, rtm::vector_mul(GetOffsetDirection(), m_Distance));
}


rtm::vector4f
EditorCamera::GetForward() const {
   return rtm::vector_neg(GetOffsetDirection());
}


rtm::matrix4x4f
EditorCamera::GetViewMatrix() const {
   return CreateLookAtMatrix(GetPosition(), m_Target, s_WorldUp);
}


float
EditorCamera::GetVerticalFov() const {
   return m_VerticalFov;
}


float
EditorCamera::GetDistance() const {
   return m_Distance;
}

}
