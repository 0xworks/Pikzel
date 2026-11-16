#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace Pikzel {

namespace {

constexpr std::array s_BodyTypeValues = {
   EnumValue{"Static", static_cast<int64_t>(BodyType::Static)},
   EnumValue{"Kinematic", static_cast<int64_t>(BodyType::Kinematic)},
   EnumValue{"Dynamic", static_cast<int64_t>(BodyType::Dynamic)},
};

constexpr std::array s_CharacterMovementValues = {
   EnumValue{"Kinematic", static_cast<int64_t>(CharacterMovement::Kinematic)},
   EnumValue{"Dynamic", static_cast<int64_t>(CharacterMovement::Dynamic)},
};

constexpr std::array s_ColliderShapeValues = {
   EnumValue{"Box", static_cast<int64_t>(ColliderShape::Box)},
   EnumValue{"Sphere", static_cast<int64_t>(ColliderShape::Sphere)},
   EnumValue{"Capsule", static_cast<int64_t>(ColliderShape::Capsule)},
   EnumValue{"Cylinder", static_cast<int64_t>(ColliderShape::Cylinder)},
   EnumValue{"Cone", static_cast<int64_t>(ColliderShape::Cone)},
   EnumValue{"Torus", static_cast<int64_t>(ColliderShape::Torus)},
   EnumValue{"Ramp", static_cast<int64_t>(ColliderShape::Ramp)},
};

}


void FitCollider(Collider& collider, const rtm::vector4f boundsMin, const rtm::vector4f boundsMax, const rtm::vector4f scale) {
   const rtm::vector4f absScale = rtm::vector_abs(scale);
   const float sx = rtm::vector_get_x(absScale);
   const float sy = rtm::vector_get_y(absScale);
   const float sz = rtm::vector_get_z(absScale);
   // Spheres, capsules and a torus's tube are scaled by the largest axis (see Collider).
   const float largest = std::max({sx, sy, sz});
   constexpr float minScale = 1e-6f;
   if (std::min({sx, sy, sz}) < minScale) {
      return;
   }

   const rtm::vector4f halfExtents = rtm::vector_mul(rtm::vector_sub(boundsMax, boundsMin), 0.5f);
   collider.Center = rtm::vector_mul(rtm::vector_add(boundsMin, boundsMax), 0.5f);
   // The round shapes are measured in world units, where the scales that apply to them differ.
   const float hx = rtm::vector_get_x(halfExtents);
   const float hy = rtm::vector_get_y(halfExtents);
   const float hz = rtm::vector_get_z(halfExtents);
   const float worldX = hx * sx;
   const float worldY = hy * sy;
   const float worldZ = hz * sz;

   switch (collider.Shape) {
      case ColliderShape::Box:
      case ColliderShape::Ramp:
         collider.HalfExtents = halfExtents;
         break;
      case ColliderShape::Sphere:
         collider.Radius = std::max({worldX, worldY, worldZ}) / largest;
         break;
      case ColliderShape::Capsule: {
         // The capsule's length scales with Y alone; its radius with the largest axis.
         const float radius = std::max(worldX, worldZ);
         collider.Radius = radius / largest;
         collider.Height = std::max(2.0f * worldY, 2.0f * radius) / sy;
         break;
      }
      case ColliderShape::Cylinder:
      case ColliderShape::Cone:
         // Hulls, which scale along each axis like the box.
         collider.Radius = std::max(hx, hz);
         collider.Height = 2.0f * hy;
         break;
      case ColliderShape::Torus: {
         // The ring scales along each axis, the tube by the largest.
         const float tube = std::min(worldY, std::max(worldX, worldZ));
         collider.TubeRadius = tube / largest;
         collider.Radius = std::max(std::max(worldX, worldZ) - tube, 0.0f) / std::max(sx, sz);
         break;
      }
   }
}


CharacterCapsule GetCharacterCapsule(const CharacterController& controller) {
   const float radius = std::max(controller.Radius, 0.01f);
   const float height = std::max(controller.Height, 2.0f * radius);
   const float stepHeight = std::clamp(controller.StepHeight, 0.0f, height - 2.0f * radius);
   const float lowerCenter = stepHeight + radius;
   return {.lowerCenter = lowerCenter, .upperCenter = std::max(height - radius, lowerCenter), .radius = radius};
}


void FitCharacterController(CharacterController& controller, const rtm::vector4f boundsMin, const rtm::vector4f boundsMax, const rtm::vector4f scale) {
   const rtm::vector4f absScale = rtm::vector_abs(scale);
   const float sx = rtm::vector_get_x(absScale);
   const float sy = rtm::vector_get_y(absScale);
   const float sz = rtm::vector_get_z(absScale);
   constexpr float minScale = 1e-6f;
   if (std::min({sx, sy, sz}) < minScale) {
      return;
   }
   const rtm::vector4f size = rtm::vector_mul(rtm::vector_sub(boundsMax, boundsMin), absScale);
   const float width = rtm::vector_get_x(size);
   const float depth = rtm::vector_get_z(size);
   const float top = rtm::vector_get_y(boundsMax);
   // Small enough for anything, but not so small that the capsule vanishes.
   constexpr float minSize = 0.01f;
   const float height = std::max(top * sy, 2.0f * minSize);
   const float radius = std::clamp(0.5f * std::min(width, depth), minSize, 0.5f * height);
   controller.Height = height;
   controller.Radius = radius;
   controller.StepHeight = std::min(controller.StepHeight, height - 2.0f * radius);
}


float GetCharacterFootOffset(const rtm::vector4f boundsMin, const rtm::vector4f scale) {
   const float bottom = rtm::vector_get_y(boundsMin);
   const float scaleY = rtm::vector_get_y(scale);
   return bottom * std::abs(scaleY);
}


void RegisterPhysicsComponents(ComponentRegistry& registry) {
   // The runtime state (a body's velocity, a character's vertical speed) is not registered, so it
   // is neither saved nor shown.

   registry.Register<Collider>("Collider")
      .Field<&Collider::Shape>("shape", {.enumValues = s_ColliderShapeValues})
      .Vector3Field<&Collider::Center>("center", {.unit = "m"})
      .Vector3Field<&Collider::HalfExtents>("halfExtents", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::Radius>("radius", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::Height>("height", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::TubeRadius>("tubeRadius", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::Density>("density", {.min = 0.001f, .max = 1e5f, .speed = 1.0f, .unit = "kg/m\xC2\xB3"})
      .Field<&Collider::Friction>("friction", {.min = 0.0f, .max = 2.0f, .speed = 0.01f})
      .Field<&Collider::Restitution>("restitution", {.min = 0.0f, .max = 1.0f, .speed = 0.01f})
      .Field<&Collider::Layer>("layer", {.hint = FieldHint::CollisionLayer})
      .Field<&Collider::IsSensor>("isSensor", {.label = "Sensor"});

   registry.Register<RigidBody>("RigidBody")
      .Field<&RigidBody::Type>("type", {.enumValues = s_BodyTypeValues})
      .Field<&RigidBody::LinearDamping>("linearDamping", {.min = 0.0f, .max = 100.0f, .speed = 0.01f})
      .Field<&RigidBody::AngularDamping>("angularDamping", {.min = 0.0f, .max = 100.0f, .speed = 0.01f})
      .Field<&RigidBody::GravityScale>("gravityScale", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&RigidBody::CanSleep>("canSleep");

   registry.Register<CharacterController>("CharacterController")
      .Field<&CharacterController::Movement>("movement", {.enumValues = s_CharacterMovementValues})
      .Field<&CharacterController::Layer>("layer", {.hint = FieldHint::CollisionLayer})
      .Field<&CharacterController::Radius>("radius", {.min = 0.01f, .max = 100.0f, .speed = 0.01f, .unit = "m"})
      .Field<&CharacterController::Height>("height", {.min = 0.02f, .max = 100.0f, .speed = 0.01f, .unit = "m"})
      .Field<&CharacterController::StepHeight>("stepHeight", {.min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "m"})
      .Field<&CharacterController::MaxSlopeAngle>("maxSlopeAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float> / 2.0f})
      .Field<&CharacterController::GravityScale>("gravityScale", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&CharacterController::SpringFrequency>("springFrequency", {.min = 0.1f, .max = 60.0f, .speed = 0.05f, .unit = "Hz"})
      .Field<&CharacterController::SpringDampingRatio>("springDampingRatio", {.min = 0.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&CharacterController::Mass>("mass", {.min = 0.1f, .max = 1e5f, .speed = 0.5f, .unit = "kg"})
      .Field<&CharacterController::Acceleration>("acceleration", {.min = 0.0f, .max = 200.0f, .speed = 0.1f, .unit = "1/s"})
      .Field<&CharacterController::Friction>("friction", {.min = 0.0f, .max = 100.0f, .speed = 0.1f, .unit = "1/s"})
      .Field<&CharacterController::AirControl>("airControl", {.min = 0.0f, .max = 1.0f, .speed = 0.01f})
      .Field<&CharacterController::MaxGroundForce>("maxGroundForce", {.min = 0.0f, .max = 1e6f, .speed = 10.0f, .unit = "N"})
      .Field<&CharacterController::MaxAirForce>("maxAirForce", {.min = 0.0f, .max = 1e6f, .speed = 10.0f, .unit = "N"});
}

}
