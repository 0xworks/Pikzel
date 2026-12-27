#pragma once

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <numbers>

namespace Pikzel {

// What the viewport passes to the camera each frame: how the mouse moved over it, and which
// buttons and keys are held. Kept separate from ImGui so the camera does not depend on the UI.
struct CameraInput {
   float deltaX = 0.0f;
   float deltaY = 0.0f;
   // Wheel notches, positive away from the user.
   float scroll = 0.0f;
   bool isOrbiting = false;
   bool isPanning = false;
   bool isFlying = false;
   // While flying, which way to move, each from -1 to 1: right, up (along the world's
   // vertical) and forward (along the view direction).
   float moveRight = 0.0f;
   float moveUp = 0.0f;
   float moveForward = 0.0f;
   bool isMovingFast = false;
   // Seconds since the last update, for flying at a speed independent of the frame rate.
   float deltaTime = 0.0f;
   // The viewport's height, in the same units as the deltas.
   float viewportHeight = 1.0f;
};

// The editor's viewport camera. It is placed by a target point it looks at, a distance from
// that point, and two angles: yaw turns it around the vertical axis, pitch tilts it up and down.
//
// It has two ways of moving:
//  - Orbiting, for looking at something from all sides: the camera turns around the target,
//    pans across the view, and zooms toward the target.
//  - Flying, for moving about inside a scene: the camera turns on the spot, and moves through
//    the scene with the keyboard, carrying the target along in front of it.
//
// Pure orbiting gets stuck inside large scenes. Zooming moves a fraction of the remaining
// distance to the target, and panning scales with that distance, so close to the target both
// slow to nothing. Two things avoid this: zooming in stops at a minimum distance and from there
// pushes the target ahead, so the wheel always moves the camera, and flying needs no target at
// all.
class EditorCamera {
public:
   EditorCamera() = default;
   EditorCamera(const rtm::vector4f& target, float distance);

   void Update(const CameraInput& input);

   // Looks at a sphere so that it fills the view, as when the scene is first shown. Also sets
   // how close zooming gets to the target, and how fast flying goes, from the sphere's size.
   void FrameSphere(const rtm::vector4f& center, float radius);

   // Looks at a sphere so that it fills the view, from the side the camera is already on, as when an
   // entity in the scene is framed. Flying keeps its speed, which suits the scene rather than whatever
   // was framed in it: framing a teapot in a cathedral should not leave the camera crawling.
   void FocusSphere(const rtm::vector4f& center, float radius);

   rtm::vector4f GetPosition() const;
   rtm::vector4f GetForward() const;
   rtm::matrix4x4f GetViewMatrix() const;
   float GetVerticalFov() const;
   float GetDistance() const;

private:
   // The direction from the target to the camera, from the yaw and pitch.
   rtm::vector4f GetOffsetDirection() const;
   void Fly(const CameraInput& input);
   void Zoom(float scroll);

   rtm::vector4f m_Target = rtm::vector_zero();
   float m_Distance = 5.0f;
   // How close zooming gets to the target before it pushes the target ahead instead.
   float m_MinDistance = 0.25f;
   // In world units per second.
   float m_FlySpeed = 0.5f;
   // Flying's speed starts here and the wheel changes it within limits around it.
   float m_DefaultFlySpeed = 0.5f;
   float m_Yaw = 0.6f;
   float m_Pitch = 0.35f;
   float m_VerticalFov = std::numbers::pi_v<float> / 3.0f;
};

}
