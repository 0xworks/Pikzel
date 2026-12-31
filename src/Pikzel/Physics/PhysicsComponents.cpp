#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/Ragdoll.h"

#include <rtm/matrix3x3f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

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

constexpr std::array s_RagdollModeValues = {
   EnumValue{"Animated", static_cast<int64_t>(RagdollMode::Animated)},
   EnumValue{"Powered", static_cast<int64_t>(RagdollMode::Powered)},
   EnumValue{"Falling", static_cast<int64_t>(RagdollMode::Falling)},
};

constexpr std::array s_ColliderShapeValues = {
   EnumValue{"Box", static_cast<int64_t>(ColliderShape::Box)},
   EnumValue{"Sphere", static_cast<int64_t>(ColliderShape::Sphere)},
   EnumValue{"Capsule", static_cast<int64_t>(ColliderShape::Capsule)},
   EnumValue{"Cylinder", static_cast<int64_t>(ColliderShape::Cylinder)},
   EnumValue{"Cone", static_cast<int64_t>(ColliderShape::Cone)},
   EnumValue{"Torus", static_cast<int64_t>(ColliderShape::Torus)},
   EnumValue{"Ramp", static_cast<int64_t>(ColliderShape::Ramp)},
   EnumValue{"ConvexHull", static_cast<int64_t>(ColliderShape::ConvexHull)},
   EnumValue{"Mesh", static_cast<int64_t>(ColliderShape::Mesh)},
};

constexpr float Pi = std::numbers::pi_v<float>;


// The rotation of a joint frame whose Z axis is along axis, and whose X axis is along the part of
// reference across it (see JointFrame). The axes are given in the entity's local space and scaled
// with it, as a direction between two points of the body is; then made unit length and square to
// each other by Gram-Schmidt: X loses its part along Z, and Y is Z cross X.
rtm::quatf
MakeJointRotation(const rtm::vector4f axis, const rtm::vector4f reference, const rtm::vector4f scale) {
   const rtm::vector4f z = rtm::vector_normalize3(rtm::vector_mul(axis, scale), rtm::vector_set(0.0f, 0.0f, 1.0f));
   const auto across = [&](const rtm::vector4f direction) {
      const rtm::vector4f scaled = rtm::vector_mul(direction, scale);
      return rtm::vector_sub(scaled, rtm::vector_mul(z, rtm::vector_dot3(scaled, z)));
   };
   // The reference, or failing that the entity's X axis, or its Y axis when X is along Z too.
   constexpr float minLength = 1e-3f;
   rtm::vector4f x = across(reference);
   for (const rtm::vector4f fallback : {rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.0f, 1.0f, 0.0f)}) {
      if (rtm::vector_length3(x) >= minLength) {
         break;
      }
      x = across(fallback);
   }
   x = rtm::vector_normalize3(x);
   const rtm::vector4f y = rtm::vector_cross3(z, x);
   return rtm::quat_normalize(rtm::quat_from_matrix(rtm::matrix_set(x, y, z)));
}


// The fields every joint has, first and in the same order on each, so that they line up in the
// editor.
template<typename T>
void
AddCommonJointFields(ComponentBuilder<T>& builder) {
   builder.template Field<&T::ConnectedBody>("connectedBody", {.hint = FieldHint::Entity})
      .template Vector3Field<&T::Anchor>("anchor", {.speed = 0.01f, .unit = "m"})
      .template Field<&T::CollideConnected>("collideConnected")
      .template Field<&T::BreakForce>("breakForce", {.min = 0.0f, .max = 1e9f, .speed = 0.002f, .unit = "N", .isLogarithmic = true})
      .template Field<&T::BreakTorque>("breakTorque", {.min = 0.0f, .max = 1e9f, .speed = 0.002f, .unit = "N\xC2\xB7m", .isLogarithmic = true});
}


// IsBroken is runtime state, like the readings, so it is not saved; but it can be cleared in the
// editor while the scene plays, to mend the joint.
template<typename T>
void
AddBrokenField(ComponentBuilder<T>& builder) {
   builder.template Field<&T::IsBroken>("isBroken", {.label = "Broken", .isSaved = false});
}


// A reading the physics world writes (see "Joints" in PhysicsComponents.h): shown, not saved.
constexpr FieldSettings s_AngleReading = {.hint = FieldHint::Angle, .isSaved = false, .isEditable = false};
constexpr FieldSettings s_FrequencyField = {.min = 0.0f, .max = 60.0f, .speed = 0.05f, .unit = "Hz"};
constexpr FieldSettings s_DampingField = {.min = 0.0f, .max = 10.0f, .speed = 0.01f};
constexpr FieldSettings s_TorqueField = {.min = 0.0f, .max = 1e7f, .speed = 0.002f, .unit = "N\xC2\xB7m", .isLogarithmic = true};
constexpr FieldSettings s_ForceField = {.min = 0.0f, .max = 1e7f, .speed = 0.002f, .unit = "N", .isLogarithmic = true};
constexpr FieldSettings s_LengthField = {.min = 0.0f, .max = 1e4f, .speed = 0.01f, .unit = "m"};
constexpr FieldSettings s_TranslationField = {.speed = 0.01f, .unit = "m"};
// Box3D keeps revolute and twist limits within 0.99 of half a turn either way.
constexpr FieldSettings s_HalfTurnAngle = {.hint = FieldHint::Angle, .min = -0.99f * Pi, .max = 0.99f * Pi};

}


bool
UsesCollisionMesh(const Collider& collider) {
   return (collider.Shape == ColliderShape::ConvexHull || collider.Shape == ColliderShape::Mesh) && !collider.Mesh.IsNull();
}


void
FitCollider(Collider& collider, const rtm::vector4f boundsMin, const rtm::vector4f boundsMax, const rtm::vector4f scale) {
   if (collider.Shape == ColliderShape::ConvexHull || collider.Shape == ColliderShape::Mesh) {
      return;
   }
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
      case ColliderShape::ConvexHull:
      case ColliderShape::Mesh:
         // Returned above.
         break;
   }
}


CharacterCapsule
GetCharacterCapsule(const CharacterController& controller) {
   const float radius = std::max(controller.Radius, 0.01f);
   const float height = std::max(controller.Height, 2.0f * radius);
   const float stepHeight = std::clamp(controller.StepHeight, 0.0f, height - 2.0f * radius);
   const float lowerCenter = stepHeight + radius;
   return {.lowerCenter = lowerCenter, .upperCenter = std::max(height - radius, lowerCenter), .radius = radius};
}


void
FitCharacterController(CharacterController& controller, const rtm::vector4f boundsMin, const rtm::vector4f boundsMax, const rtm::vector4f scale) {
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


float
GetCharacterFootOffset(const rtm::vector4f boundsMin, const rtm::vector4f scale) {
   const float bottom = rtm::vector_get_y(boundsMin);
   const float scaleY = rtm::vector_get_y(scale);
   return bottom * std::abs(scaleY);
}


JointFrame
GetJointFrame(const HingeJoint& joint, const rtm::vector4f scale) {
   return {.position = rtm::vector_mul(joint.Anchor, scale), .rotation = MakeJointRotation(joint.Axis, rtm::vector_set(1.0f, 0.0f, 0.0f), scale)};
}


JointFrame
GetJointFrame(const SliderJoint& joint, const rtm::vector4f scale) {
   return {.position = rtm::vector_mul(joint.Anchor, scale), .rotation = MakeJointRotation(joint.Axis, rtm::vector_set(1.0f, 0.0f, 0.0f), scale)};
}


JointFrame
GetJointFrame(const BallJoint& joint, const rtm::vector4f scale) {
   return {.position = rtm::vector_mul(joint.Anchor, scale), .rotation = MakeJointRotation(joint.Axis, rtm::vector_set(1.0f, 0.0f, 0.0f), scale)};
}


JointFrame
GetJointFrame(const FixedJoint& joint, const rtm::vector4f scale) {
   return {.position = rtm::vector_mul(joint.Anchor, scale), .rotation = rtm::quat_identity()};
}


JointFrame
GetJointFrame(const DistanceJoint& joint, const rtm::vector4f scale) {
   return {.position = rtm::vector_mul(joint.Anchor, scale), .rotation = rtm::quat_identity()};
}


JointFrame
GetJointFrame(const WheelJoint& joint, const rtm::vector4f scale) {
   return {.position = rtm::vector_mul(joint.Anchor, scale), .rotation = MakeJointRotation(joint.Axis, joint.SuspensionAxis, scale)};
}


void
RegisterPhysicsComponents(ComponentRegistry& registry) {
   // The runtime state (a body's velocity, a character's vertical speed) is not registered, so it
   // is neither saved nor shown.

   registry.Register<Collider>("Collider")
      .Field<&Collider::Shape>("shape", {.enumValues = s_ColliderShapeValues})
      .Field<&Collider::Mesh>("mesh", {.label = "Collision Mesh", .hint = FieldHint::Asset, .assetType = "collision mesh"})
      .Vector3Field<&Collider::Center>("center", {.unit = "m"})
      .Vector3Field<&Collider::HalfExtents>("halfExtents", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::Radius>("radius", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::Height>("height", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::TubeRadius>("tubeRadius", {.min = 0.001f, .max = 1e4f, .speed = 0.01f, .unit = "m"})
      .Field<&Collider::Density>("density", {.min = 0.001f, .max = 1e5f, .speed = 0.002f, .unit = "kg/m\xC2\xB3", .isLogarithmic = true})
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
      .Field<&CharacterController::MaxPushForce>("maxPushForce", {.min = 0.0f, .max = 1e7f, .speed = 0.002f, .unit = "N", .isLogarithmic = true})
      .Field<&CharacterController::Mass>("mass", {.min = 0.1f, .max = 1e5f, .speed = 0.002f, .unit = "kg", .isLogarithmic = true})
      .Field<&CharacterController::Acceleration>("acceleration", {.min = 0.0f, .max = 200.0f, .speed = 0.1f, .unit = "1/s"})
      .Field<&CharacterController::Friction>("friction", {.min = 0.0f, .max = 100.0f, .speed = 0.1f, .unit = "1/s"})
      .Field<&CharacterController::AirControl>("airControl", {.min = 0.0f, .max = 1.0f, .speed = 0.01f})
      .Field<&CharacterController::MaxGroundForce>("maxGroundForce", {.min = 0.0f, .max = 1e6f, .speed = 0.002f, .unit = "N", .isLogarithmic = true})
      .Field<&CharacterController::MaxAirForce>("maxAirForce", {.min = 0.0f, .max = 1e6f, .speed = 0.002f, .unit = "N", .isLogarithmic = true});

   // The Ragdoll component is declared in Scene, beside the Animator it goes with, as it names an
   // asset, which physics knows nothing of; but it is registered here, with the physics
   // components, as a program without physics has no use for it.
   registry.Register<Ragdoll>("Ragdoll")
      .Field<&Ragdoll::Asset>("asset", {.hint = FieldHint::Asset, .assetType = "ragdoll"})
      .Field<&Ragdoll::Mode>("mode", {.tooltip = "What drives the character.\n\nAnimated: animation has the whole body. The ragdoll only follows along, so that rays can hit its limbs.\n\nPowered: animation still drives the character, but physics moves the bones in Powered Mask, and their muscles pull them towards the animation. A hit makes the character flinch.\n\nFalling: physics has the whole body, which falls limp, or bracing if Strength is above 0.\n\nScripts change this to make the character fall and get up. The engine changes it only to Falling, when the character is knocked down.", .enumValues = s_RagdollModeValues})
      .Field<&Ragdoll::IsKinematicWhenAnimated>("isKinematicWhenAnimated", {.label = "Kinematic When Animated", .tooltip = "Animated mode: keeps physics bodies on the limbs, following the animation. Then rays hit the limbs, and say which bone they hit.\n\nOff saves the cost of the bodies until the character is powered or falls."})
      .Field<&Ragdoll::BlendInTime>("blendInTime", {.tooltip = "How long, in seconds, the drawn pose takes to change when the character starts to fall, or goes in or out of Powered.\n\nKeep it short: physics has the body from the first moment, and this only hides the join.", .min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "s"})
      .Field<&Ragdoll::BlendOutTime>("blendOutTime", {.tooltip = "How long, in seconds, the drawn pose takes to go from where the body lay back to the animation, when Mode changes from Falling to Animated or Powered.\n\nMake it as long as the start of the get-up clip needs.", .min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "s"})
      .Field<&Ragdoll::Layer>("layer", {.tooltip = "The collision layer of the ragdoll's bodies, in every mode.\n\nIt must not collide with the layer of the character's own Character Controller, or the controller would push against the character's limbs. Debris does not.", .hint = FieldHint::CollisionLayer})
      .Field<&Ragdoll::PoweredMask>("poweredMask", {.tooltip = "Powered mode: the bones that physics moves. They are the mask's joints and every bone below them. The other bones follow the animation exactly.\n\nEmpty is every bone but the pelvis, which always follows the animation, as nothing else would keep the character on its feet.", .hint = FieldHint::Asset, .assetType = "bone mask"})
      .Field<&Ragdoll::Strength>("strength", {.tooltip = "Powered and Falling modes: how hard the muscles pull towards the animation, from 0 (limp) to 1 (full).\n\nIt multiplies the Muscle Stiffness in the ragdoll file. While falling, the pull also fades to nothing over Fade Time.\n\nA script that makes the character fall sets this first, or in the same frame: 0 to drop limp, about 0.3 to brace. If a hit knocks the character down, Knockdown Strength is used instead.", .min = 0.0f, .max = 1.0f, .speed = 0.01f})
      .Field<&Ragdoll::HitStrength>("hitStrength", {.tooltip = "Powered mode: the share of Strength left just after a hit, from 0 to 1. It comes back over Recovery Time.\n\nLower lets a hit throw the limbs further, for a bigger flinch.", .min = 0.0f, .max = 1.0f, .speed = 0.01f})
      .Field<&Ragdoll::RecoveryTime>("recoveryTime", {.tooltip = "Powered mode: how long, in seconds, the strength takes to come back after a hit.", .min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "s"})
      .Field<&Ragdoll::KnockdownDistance>("knockdownDistance", {.tooltip = "Powered mode: how far, in metres, a hit may throw a bone from its place in the animation before the character is knocked down. The engine then changes Mode to Falling.\n\nA script gets the character up again, by changing Mode back.\n\n0 is never knocked down.", .min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "m"})
      .Field<&Ragdoll::KnockdownStrength>("knockdownStrength", {.tooltip = "Used in place of Strength when the engine makes the character fall: a hit past Knockdown Distance, or a blast. From 0 (limp) to 1 (full).\n\nIt is separate because a powered character's Strength is usually 1, and one knocked down at full strength would fall stiff as a board. Strength is left as it is, for when the character is up again.", .min = 0.0f, .max = 1.0f, .speed = 0.01f})
      .Field<&Ragdoll::FadeTime>("fadeTime", {.tooltip = "Falling mode: how long, in seconds, the muscles take to fade from their full pull to nothing. After that the character is limp.\n\nIt does nothing if the strength is 0. At 0 seconds the character is limp at once.", .min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "s"})
      .Vector3Field<&Ragdoll::FollowOffset>("followOffset", {.tooltip = "Falling mode: where the pelvis lies relative to the character's origin, in metres, in the character's own space. Y is ignored.\n\nThe character's Transform follows the pelvis across the ground, keeping this offset. A script sets it to where the get-up clip starts with the pelvis, a frame before it gets the character up, so that the body does not slide.", .speed = 0.01f, .unit = "m"})
      .Field<&Ragdoll::Weight>("weight", {.tooltip = "How much of the drawn pose is the ragdoll's: 0 is all animation, 1 is all ragdoll.", .isSaved = false, .isEditable = false})
      .Field<&Ragdoll::Recovery>("recovery", {.tooltip = "Powered mode: the share of Strength in use. It drops to Hit Strength at a hit, and comes back to 1.", .isSaved = false, .isEditable = false})
      .Field<&Ragdoll::Deviation>("deviation", {.tooltip = "Powered mode: how far, in metres, the bone furthest from its place in the animation is from it. Past Knockdown Distance, the character is knocked down.", .unit = "m", .isSaved = false, .isEditable = false})
      .Field<&Ragdoll::Tone>("tone", {.tooltip = "Falling mode: the share of the strength left. It goes from 1 to 0 over Fade Time.", .isSaved = false, .isEditable = false})
      .Field<&Ragdoll::IsKnockedDown>("isKnockedDown", {.label = "Knocked Down", .tooltip = "Falling mode: whether the engine started this fall, by a knockdown or a blast. If so, it has Knockdown Strength rather than Strength.", .isSaved = false, .isEditable = false});

   // Like the Ragdoll, FootPlacement is declared in Scene, beside the Animator, and registered
   // here, as it casts its rays through physics.
   registry.Register<FootPlacement>("FootPlacement")
      .ListField<&FootPlacement::Legs>("legs", {
                                                  MakeField<&FootPlacementLeg::Foot>("foot", {.tooltip = "The leg's ankle joint: the joint planted on the ground, and the end of the leg's IK chain.", .hint = FieldHint::Joint}),
                                                  MakeField<&FootPlacementLeg::Root>("root", {.tooltip = "The joint the leg hangs from, its girdle: the pelvis for hind legs (and a biped's), the chest or shoulders for front legs.\n\nThis is how the whole body is moved. Each girdle must drop far enough for its lowest foot to reach the ground, and the body is lowered and tilted to fit those drops, carrying the whole skeleton with it.\n\nLegs with the same root are one girdle. It is not part of the leg's IK chain, and can be any joint above it.", .hint = FieldHint::Joint}),
                                                  MakeField<&FootPlacementLeg::BoneCount>("boneCount", {.tooltip = "How many bones the IK bends, counted up from the foot: 2 for thigh and shin (solved exactly by two-bone IK), 3 or more for longer legs such as a horse's (solved by FABRIK).\n\nJoints between the top of these bones and the root are not bent.", .min = 2.0f, .max = 8.0f}),
                                                  MakeField<&FootPlacementLeg::Toe>("toe", {.tooltip = "Optional: the joint at the ball of the foot, below the foot joint.\n\nWith one, a second ray is cast under the toes. A foot whose toes are over higher ground than its heel, such as a foot stopped just short of a step, is turned up onto that ground about its heel (up to Max Foot Angle), and lifted if that is not enough, so its toes do not sink into the step.", .hint = FieldHint::Joint}),
                                                  MakeField<&FootPlacementLeg::PlantCurve>("plantCurve", {.tooltip = "Optional: the animation curve that says when this foot is planted. Imported clips with root motion have LeftFootPlant and RightFootPlant.\n\nWith one, a planted foot is held still on the ground until the animation lifts it, so it does not slide when the character moves at a different speed from its clip."}),
                                                  MakeVector3Field<&FootPlacementLeg::TargetPosition>("targetPosition", {.unit = "m", .isSaved = false, .isEditable = false}),
                                                  MakeQuaternionField<&FootPlacementLeg::TargetRotation>("targetRotation", {.isSaved = false, .isEditable = false}),
                                                  MakeField<&FootPlacementLeg::TargetWeight>("targetWeight", {.isSaved = false, .isEditable = false}),
                                                  MakeField<&FootPlacementLeg::Offset>("offset", {.unit = "m", .isSaved = false, .isEditable = false}),
                                                  MakeField<&FootPlacementLeg::Normal>("normal", {.isSaved = false, .isEditable = false}),
                                                  MakeField<&FootPlacementLeg::IsGrounded>("isGrounded", {.label = "Grounded", .isSaved = false, .isEditable = false}),
                                                  MakeField<&FootPlacementLeg::ToeOffset>("toeOffset", {.unit = "m", .isSaved = false, .isEditable = false}),
                                                  MakeField<&FootPlacementLeg::IsToeGrounded>("isToeGrounded", {.label = "Toe Grounded", .isSaved = false, .isEditable = false}),
                                                  MakeField<&FootPlacementLeg::IsPlanted>("isPlanted", {.label = "Planted", .isSaved = false, .isEditable = false}),
                                                  MakeVector3Field<&FootPlacementLeg::PlantOffset>("plantOffset", {.unit = "m", .isSaved = false, .isEditable = false}),
                                               })
      .Field<&FootPlacement::Layer>("layer", {.tooltip = "The collision layer the feet's rays are cast as: they hit only what this layer collides with. Character, the default, ignores Debris, so the character's own ragdoll is not taken for ground.", .hint = FieldHint::CollisionLayer})
      .Field<&FootPlacement::RayHeight>("rayHeight", {.tooltip = "How far above each foot its ray starts. A foot steps up onto ground no higher than this above it.", .min = 0.0f, .max = 5.0f, .speed = 0.01f, .unit = "m"})
      .Field<&FootPlacement::RayDepth>("rayDepth", {.tooltip = "How far below the character's origin each ray looks. A foot reaches down to ground no further than this below the character's feet.", .min = 0.0f, .max = 5.0f, .speed = 0.01f, .unit = "m"})
      .Field<&FootPlacement::MaxBodyDrop>("maxBodyDrop", {.tooltip = "The most the body is lowered so that a foot can reach lower ground.", .min = 0.0f, .max = 2.0f, .speed = 0.01f, .unit = "m"})
      .Field<&FootPlacement::MaxBodyRaise>("maxBodyRaise", {.tooltip = "The most the body is raised. Keep it small: legs cannot push the body up beyond their full extension.", .min = 0.0f, .max = 2.0f, .speed = 0.01f, .unit = "m"})
      .Field<&FootPlacement::MaxBodyTilt>("maxBodyTilt", {.tooltip = "The most the body pitches or rolls to follow the ground under its girdles. Only characters with more than one girdle (quadrupeds) tilt.", .hint = FieldHint::Angle, .min = 0.0f, .max = 1.5f})
      .Field<&FootPlacement::MaxFootAngle>("maxFootAngle", {.tooltip = "The steepest slope a foot tilts to match. On steeper ground it tilts only this far.", .hint = FieldHint::Angle, .min = 0.0f, .max = 1.5f})
      .Field<&FootPlacement::BodySpeed>("bodySpeed", {.tooltip = "How quickly the body follows changes in the ground. Higher is quicker; 0 never moves.\n\nEach second it moves 1 - e^(-speed) of the way: 8 is about all the way in half a second.", .min = 0.0f, .max = 100.0f, .speed = 0.1f, .unit = "1/s"})
      .Field<&FootPlacement::FootSpeed>("footSpeed", {.tooltip = "How quickly the feet follow changes in the ground, as Body Speed does for the body. Quicker than the body, so feet do not sink into a step before lifting onto it.", .min = 0.0f, .max = 100.0f, .speed = 0.1f, .unit = "1/s"})
      .Field<&FootPlacement::MaxPlantDistance>("maxPlantDistance", {.tooltip = "The furthest a planted foot is held from where the animation has it. Further, and it is let go until its next step.\n\nOnly for legs with a Plant Curve.", .min = 0.0f, .max = 2.0f, .speed = 0.01f, .unit = "m"})
      .Field<&FootPlacement::Weight>("weight", {.tooltip = "How much of the placement shows, from 0 (the animation as it is) to 1. Gameplay turns it down while the character jumps or falls.", .min = 0.0f, .max = 1.0f, .speed = 0.01f})
      .Field<&FootPlacement::BodyLowering>("bodyLowering", {.tooltip = "How far gameplay lowers the body, on top of the placement, with the legs bending to keep the feet where they were: the compression of a landing, or the dip before a jump.\n\nSet each frame by a script, usually from a spring. Not smoothed and not scaled by Weight, so it works in the air too.", .min = 0.0f, .max = 2.0f, .speed = 0.01f, .unit = "m"})
      .Field<&FootPlacement::BodyOffset>("bodyOffset", {.unit = "m", .isSaved = false, .isEditable = false})
      .Field<&FootPlacement::BodyPitch>("bodyPitch", {.hint = FieldHint::Angle, .isSaved = false, .isEditable = false})
      .Field<&FootPlacement::BodyRoll>("bodyRoll", {.hint = FieldHint::Angle, .isSaved = false, .isEditable = false})
      .Field<&FootPlacement::GroundedLegCount>("groundedLegCount", {.isSaved = false, .isEditable = false});

   // Joints. Angles are stored in radians and shown in degrees (FieldHint::Angle), as everywhere
   // in the engine; so are angular speeds, per second.
   {
      auto builder = registry.Register<HingeJoint>("HingeJoint");
      AddCommonJointFields(builder);
      builder.Vector3Field<&HingeJoint::Axis>("axis", {.speed = 0.01f})
         .Field<&HingeJoint::IsLimitEnabled>("isLimitEnabled", {.label = "Limit"})
         .Field<&HingeJoint::LowerAngle>("lowerAngle", s_HalfTurnAngle)
         .Field<&HingeJoint::UpperAngle>("upperAngle", s_HalfTurnAngle)
         .Field<&HingeJoint::IsSpringEnabled>("isSpringEnabled", {.label = "Spring"})
         .Field<&HingeJoint::TargetAngle>("targetAngle", s_HalfTurnAngle)
         .Field<&HingeJoint::SpringFrequency>("springFrequency", s_FrequencyField)
         .Field<&HingeJoint::SpringDampingRatio>("springDampingRatio", s_DampingField)
         .Field<&HingeJoint::IsMotorEnabled>("isMotorEnabled", {.label = "Motor"})
         .Field<&HingeJoint::MotorSpeed>("motorSpeed", {.label = "Motor Speed (\xC2\xB0/s)", .hint = FieldHint::Angle, .min = -100.0f, .max = 100.0f})
         .Field<&HingeJoint::MaxMotorTorque>("maxMotorTorque", s_TorqueField)
         .Field<&HingeJoint::CurrentAngle>("currentAngle", s_AngleReading);
      AddBrokenField(builder);
   }
   {
      auto builder = registry.Register<SliderJoint>("SliderJoint");
      AddCommonJointFields(builder);
      builder.Vector3Field<&SliderJoint::Axis>("axis", {.speed = 0.01f})
         .Field<&SliderJoint::IsLimitEnabled>("isLimitEnabled", {.label = "Limit"})
         .Field<&SliderJoint::LowerTranslation>("lowerTranslation", s_TranslationField)
         .Field<&SliderJoint::UpperTranslation>("upperTranslation", s_TranslationField)
         .Field<&SliderJoint::IsSpringEnabled>("isSpringEnabled", {.label = "Spring"})
         .Field<&SliderJoint::TargetTranslation>("targetTranslation", s_TranslationField)
         .Field<&SliderJoint::SpringFrequency>("springFrequency", s_FrequencyField)
         .Field<&SliderJoint::SpringDampingRatio>("springDampingRatio", s_DampingField)
         .Field<&SliderJoint::IsMotorEnabled>("isMotorEnabled", {.label = "Motor"})
         .Field<&SliderJoint::MotorSpeed>("motorSpeed", {.speed = 0.01f, .unit = "m/s"})
         .Field<&SliderJoint::MaxMotorForce>("maxMotorForce", s_ForceField)
         .Field<&SliderJoint::CurrentTranslation>("currentTranslation", {.unit = "m", .isSaved = false, .isEditable = false});
      AddBrokenField(builder);
   }
   {
      auto builder = registry.Register<BallJoint>("BallJoint");
      AddCommonJointFields(builder);
      builder.Vector3Field<&BallJoint::Axis>("axis", {.speed = 0.01f})
         .Field<&BallJoint::IsConeLimitEnabled>("isConeLimitEnabled", {.label = "Cone Limit"})
         .Field<&BallJoint::ConeAngle>("coneAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = Pi / 2.0f})
         .Field<&BallJoint::IsTwistLimitEnabled>("isTwistLimitEnabled", {.label = "Twist Limit"})
         .Field<&BallJoint::LowerTwistAngle>("lowerTwistAngle", s_HalfTurnAngle)
         .Field<&BallJoint::UpperTwistAngle>("upperTwistAngle", s_HalfTurnAngle)
         .Field<&BallJoint::IsSpringEnabled>("isSpringEnabled", {.label = "Spring"})
         .QuaternionField<&BallJoint::TargetRotation>("targetRotation")
         .Field<&BallJoint::SpringFrequency>("springFrequency", s_FrequencyField)
         .Field<&BallJoint::SpringDampingRatio>("springDampingRatio", s_DampingField)
         .Field<&BallJoint::IsMotorEnabled>("isMotorEnabled", {.label = "Motor"})
         .Vector3Field<&BallJoint::MotorVelocity>("motorVelocity", {.speed = 0.01f, .unit = "rad/s"})
         .Field<&BallJoint::MaxMotorTorque>("maxMotorTorque", s_TorqueField)
         .Field<&BallJoint::CurrentConeAngle>("currentConeAngle", s_AngleReading)
         .Field<&BallJoint::CurrentTwistAngle>("currentTwistAngle", s_AngleReading);
      AddBrokenField(builder);
   }
   {
      auto builder = registry.Register<FixedJoint>("FixedJoint");
      AddCommonJointFields(builder);
      builder.Field<&FixedJoint::LinearFrequency>("linearFrequency", s_FrequencyField)
         .Field<&FixedJoint::LinearDampingRatio>("linearDampingRatio", s_DampingField)
         .Field<&FixedJoint::AngularFrequency>("angularFrequency", s_FrequencyField)
         .Field<&FixedJoint::AngularDampingRatio>("angularDampingRatio", s_DampingField);
      AddBrokenField(builder);
   }
   {
      auto builder = registry.Register<DistanceJoint>("DistanceJoint");
      AddCommonJointFields(builder);
      builder.Vector3Field<&DistanceJoint::ConnectedAnchor>("connectedAnchor", s_TranslationField)
         .Field<&DistanceJoint::Length>("length", s_LengthField)
         .Field<&DistanceJoint::IsSpringEnabled>("isSpringEnabled", {.label = "Spring"})
         .Field<&DistanceJoint::SpringFrequency>("springFrequency", s_FrequencyField)
         .Field<&DistanceJoint::SpringDampingRatio>("springDampingRatio", s_DampingField)
         .Field<&DistanceJoint::IsLimitEnabled>("isLimitEnabled", {.label = "Limit"})
         .Field<&DistanceJoint::MinLength>("minLength", s_LengthField)
         .Field<&DistanceJoint::MaxLength>("maxLength", s_LengthField)
         .Field<&DistanceJoint::IsMotorEnabled>("isMotorEnabled", {.label = "Motor"})
         .Field<&DistanceJoint::MotorSpeed>("motorSpeed", {.speed = 0.01f, .unit = "m/s"})
         .Field<&DistanceJoint::MaxMotorForce>("maxMotorForce", s_ForceField)
         .Field<&DistanceJoint::CurrentLength>("currentLength", {.unit = "m", .isSaved = false, .isEditable = false});
      AddBrokenField(builder);
   }
   {
      auto builder = registry.Register<WheelJoint>("WheelJoint");
      AddCommonJointFields(builder);
      builder.Vector3Field<&WheelJoint::Axis>("axis", {.speed = 0.01f})
         .Vector3Field<&WheelJoint::SuspensionAxis>("suspensionAxis", {.speed = 0.01f})
         .Field<&WheelJoint::IsSuspensionSpringEnabled>("isSuspensionSpringEnabled", {.label = "Suspension Spring"})
         .Field<&WheelJoint::SuspensionFrequency>("suspensionFrequency", s_FrequencyField)
         .Field<&WheelJoint::SuspensionDampingRatio>("suspensionDampingRatio", s_DampingField)
         .Field<&WheelJoint::IsSuspensionLimitEnabled>("isSuspensionLimitEnabled", {.label = "Suspension Limit"})
         .Field<&WheelJoint::LowerSuspension>("lowerSuspension", s_TranslationField)
         .Field<&WheelJoint::UpperSuspension>("upperSuspension", s_TranslationField)
         .Field<&WheelJoint::IsMotorEnabled>("isMotorEnabled", {.label = "Motor"})
         .Field<&WheelJoint::MotorSpeed>("motorSpeed", {.label = "Motor Speed (\xC2\xB0/s)", .hint = FieldHint::Angle, .min = -1000.0f, .max = 1000.0f})
         .Field<&WheelJoint::MaxMotorTorque>("maxMotorTorque", s_TorqueField)
         .Field<&WheelJoint::IsSteeringEnabled>("isSteeringEnabled", {.label = "Steering"})
         .Field<&WheelJoint::TargetSteeringAngle>("targetSteeringAngle", s_HalfTurnAngle)
         .Field<&WheelJoint::SteeringFrequency>("steeringFrequency", s_FrequencyField)
         .Field<&WheelJoint::SteeringDampingRatio>("steeringDampingRatio", s_DampingField)
         .Field<&WheelJoint::MaxSteeringTorque>("maxSteeringTorque", s_TorqueField)
         .Field<&WheelJoint::IsSteeringLimitEnabled>("isSteeringLimitEnabled", {.label = "Steering Limit"})
         .Field<&WheelJoint::LowerSteeringAngle>("lowerSteeringAngle", s_HalfTurnAngle)
         .Field<&WheelJoint::UpperSteeringAngle>("upperSteeringAngle", s_HalfTurnAngle)
         .Field<&WheelJoint::CurrentSteeringAngle>("currentSteeringAngle", s_AngleReading)
         .Field<&WheelJoint::CurrentSpinSpeed>("currentSpinSpeed", {.unit = "rad/s", .isSaved = false, .isEditable = false});
      AddBrokenField(builder);
   }
}

}
