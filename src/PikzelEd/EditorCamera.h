#pragma once

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <numbers>

namespace Pikzel {

// What the viewport passes to the camera each frame: how the mouse moved over it, and which
// buttons are dragging. Kept separate from ImGui so the camera does not depend on the UI.
struct CameraInput {
   float deltaX = 0.0f;
   float deltaY = 0.0f;
   // Wheel notches, positive away from the user.
   float scroll = 0.0f;
   bool isOrbiting = false;
   bool isPanning = false;
   // The viewport's height, in the same units as the deltas.
   float viewportHeight = 1.0f;
};

// The editor's viewport camera: it orbits a target point. Yaw turns it around the vertical
// axis, pitch tilts it up and down, and distance moves it in and out.
class EditorCamera {
public:
   EditorCamera() = default;
   EditorCamera(const rtm::vector4f& target, float distance);

   void Update(const CameraInput& input);

   // Looks at a sphere so that it fills the view, as when the scene is first shown.
   void FrameSphere(const rtm::vector4f& center, float radius);

   rtm::vector4f GetPosition() const;
   rtm::vector4f GetForward() const;
   rtm::matrix4x4f GetViewMatrix() const;
   float GetVerticalFov() const;
   float GetDistance() const;

private:
   rtm::vector4f m_Target = rtm::vector_zero();
   float m_Distance = 5.0f;
   float m_MinDistance = 1e-3f;
   float m_Yaw = 0.6f;
   float m_Pitch = 0.35f;
   float m_VerticalFov = std::numbers::pi_v<float> / 3.0f;
};

}
