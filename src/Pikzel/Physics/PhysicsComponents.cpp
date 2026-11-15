#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <numbers>

namespace Pikzel {

namespace {

constexpr std::array s_BodyTypeValues = {
   EnumValue{"Static", static_cast<int64_t>(BodyType::Static)},
   EnumValue{"Kinematic", static_cast<int64_t>(BodyType::Kinematic)},
   EnumValue{"Dynamic", static_cast<int64_t>(BodyType::Dynamic)},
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


CharacterCapsule GetCharacterCapsule(const CharacterController& controller) {
   const float radius = std::max(controller.Radius, 0.01f);
   const float height = std::max(controller.Height, 2.0f * radius);
   const float stepHeight = std::clamp(controller.StepHeight, 0.0f, height - 2.0f * radius);
   const float lowerCenter = stepHeight + radius;
   return {.lowerCenter = lowerCenter, .upperCenter = std::max(height - radius, lowerCenter), .radius = radius};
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
      .Field<&Collider::Restitution>("restitution", {.min = 0.0f, .max = 1.0f, .speed = 0.01f});

   registry.Register<RigidBody>("RigidBody")
      .Field<&RigidBody::Type>("type", {.enumValues = s_BodyTypeValues})
      .Field<&RigidBody::LinearDamping>("linearDamping", {.min = 0.0f, .max = 100.0f, .speed = 0.01f})
      .Field<&RigidBody::AngularDamping>("angularDamping", {.min = 0.0f, .max = 100.0f, .speed = 0.01f})
      .Field<&RigidBody::GravityScale>("gravityScale", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&RigidBody::CanSleep>("canSleep");

   registry.Register<CharacterController>("CharacterController")
      .Field<&CharacterController::Radius>("radius", {.min = 0.01f, .max = 100.0f, .speed = 0.01f, .unit = "m"})
      .Field<&CharacterController::Height>("height", {.min = 0.02f, .max = 100.0f, .speed = 0.01f, .unit = "m"})
      .Field<&CharacterController::StepHeight>("stepHeight", {.min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "m"})
      .Field<&CharacterController::MaxSlopeAngle>("maxSlopeAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float> / 2.0f})
      .Field<&CharacterController::GravityScale>("gravityScale", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&CharacterController::SpringFrequency>("springFrequency", {.min = 0.1f, .max = 60.0f, .speed = 0.05f, .unit = "Hz"})
      .Field<&CharacterController::SpringDampingRatio>("springDampingRatio", {.min = 0.0f, .max = 10.0f, .speed = 0.01f});
}

}
