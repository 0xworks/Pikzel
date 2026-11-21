#include "Pikzel/Physics/Box3DJoints.h"
#include "Pikzel/Physics/Box3DConversions.h"

#include <box3d/box3d.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>

namespace Pikzel::Box3D {

namespace {

// Box3D's prismatic joint slides along its frame's X axis; the engine's frames have the joint's
// axis along Z. This quarter turn about Y takes X to Z, so a frame turned by it has its X axis
// where the engine frame's Z axis is.
b3Quat GetSliderTurn() {
   return b3MakeQuatFromAxisAngle({0.0f, 1.0f, 0.0f}, -std::numbers::pi_v<float> / 2.0f);
}


// A break threshold for Box3D. It reports a joint whose force or torque reaches its threshold
// (see PhysicsWorld's joint events), so a threshold of zero would report every joint, every step:
// zero, and infinity, which Box3D does not accept, mean never, which is FLT_MAX.
float ToThreshold(const float breakAt) {
   return breakAt > 0.0f && std::isfinite(breakAt) ? breakAt : FLT_MAX;
}


// Box3D asserts that stiffness, damping and the most force a motor may use are not negative.
float NonNegative(const float value) {
   return std::max(value, 0.0f);
}


// Fills in the parts of a joint definition every kind shares. The definition starts from Box3D's
// defaults, which mark it as valid, so the fields are set one at a time rather than replaced.
template<typename T>
void SetBase(b3JointDef& base, const b3BodyId bodyA, const b3BodyId bodyB, const JointFrames& frames, const T& joint, void* userData) {
   base.userData = userData;
   base.bodyIdA = bodyA;
   base.bodyIdB = bodyB;
   base.localFrameA = frames.onA;
   base.localFrameB = frames.onB;
   base.collideConnected = joint.CollideConnected;
   base.forceThreshold = ToThreshold(joint.BreakForce);
   base.torqueThreshold = ToThreshold(joint.BreakTorque);
}


template<typename T>
bool IsSameBreak(const T& a, const T& b) {
   return a.BreakForce == b.BreakForce && a.BreakTorque == b.BreakTorque;
}


template<typename T>
void ApplyBreak(const b3JointId id, const T& joint) {
   b3Joint_SetForceThreshold(id, ToThreshold(joint.BreakForce));
   b3Joint_SetTorqueThreshold(id, ToThreshold(joint.BreakTorque));
}

}


b3Transform ToB3JointFrame(const JointType type, const JointFrame& frame) {
   b3Quat rotation = ToB3Quat(rtm::quat_normalize(frame.rotation));
   if (type == JointType::Slider) {
      rotation = b3MulQuat(rotation, GetSliderTurn());
   }
   return {.p = ToB3Vector(frame.position), .q = rotation};
}


JointFrame FromB3JointFrame(const JointType type, const b3Transform frame) {
   b3Quat rotation = frame.q;
   if (type == JointType::Slider) {
      rotation = b3MulQuat(rotation, b3Conjugate(GetSliderTurn()));
   }
   return {.position = FromB3Vector(frame.p), .rotation = FromB3Quat(rotation)};
}


// Each joint is created from Box3D's default definition with only the shared parts filled in, and
// then given its drive by ApplyDrive, the same function that changes it later. That keeps one place
// where each setting reaches Box3D.

b3JointId CreateJoint(const b3WorldId world, const b3BodyId bodyA, const b3BodyId bodyB, const JointFrames& frames, const HingeJoint& joint, void* userData) {
   b3RevoluteJointDef def = b3DefaultRevoluteJointDef();
   SetBase(def.base, bodyA, bodyB, frames, joint, userData);
   const b3JointId id = b3CreateRevoluteJoint(world, &def);
   ApplyDrive(id, joint);
   return id;
}


b3JointId CreateJoint(const b3WorldId world, const b3BodyId bodyA, const b3BodyId bodyB, const JointFrames& frames, const SliderJoint& joint, void* userData) {
   b3PrismaticJointDef def = b3DefaultPrismaticJointDef();
   SetBase(def.base, bodyA, bodyB, frames, joint, userData);
   const b3JointId id = b3CreatePrismaticJoint(world, &def);
   ApplyDrive(id, joint);
   return id;
}


b3JointId CreateJoint(const b3WorldId world, const b3BodyId bodyA, const b3BodyId bodyB, const JointFrames& frames, const BallJoint& joint, void* userData) {
   b3SphericalJointDef def = b3DefaultSphericalJointDef();
   SetBase(def.base, bodyA, bodyB, frames, joint, userData);
   const b3JointId id = b3CreateSphericalJoint(world, &def);
   ApplyDrive(id, joint);
   return id;
}


b3JointId CreateJoint(const b3WorldId world, const b3BodyId bodyA, const b3BodyId bodyB, const JointFrames& frames, const FixedJoint& joint, void* userData) {
   b3WeldJointDef def = b3DefaultWeldJointDef();
   SetBase(def.base, bodyA, bodyB, frames, joint, userData);
   const b3JointId id = b3CreateWeldJoint(world, &def);
   ApplyDrive(id, joint);
   return id;
}


b3JointId CreateJoint(const b3WorldId world, const b3BodyId bodyA, const b3BodyId bodyB, const JointFrames& frames, const DistanceJoint& joint, void* userData) {
   b3DistanceJointDef def = b3DefaultDistanceJointDef();
   SetBase(def.base, bodyA, bodyB, frames, joint, userData);
   const b3JointId id = b3CreateDistanceJoint(world, &def);
   ApplyDrive(id, joint);
   return id;
}


b3JointId CreateJoint(const b3WorldId world, const b3BodyId bodyA, const b3BodyId bodyB, const JointFrames& frames, const WheelJoint& joint, void* userData) {
   b3WheelJointDef def = b3DefaultWheelJointDef();
   SetBase(def.base, bodyA, bodyB, frames, joint, userData);
   const b3JointId id = b3CreateWheelJoint(world, &def);
   ApplyDrive(id, joint);
   return id;
}


bool IsSameDrive(const HingeJoint& a, const HingeJoint& b) {
   return IsSameBreak(a, b) && a.IsLimitEnabled == b.IsLimitEnabled && a.LowerAngle == b.LowerAngle && a.UpperAngle == b.UpperAngle && a.IsSpringEnabled == b.IsSpringEnabled && a.TargetAngle == b.TargetAngle && a.SpringFrequency == b.SpringFrequency && a.SpringDampingRatio == b.SpringDampingRatio && a.IsMotorEnabled == b.IsMotorEnabled && a.MotorSpeed == b.MotorSpeed && a.MaxMotorTorque == b.MaxMotorTorque;
}


bool IsSameDrive(const SliderJoint& a, const SliderJoint& b) {
   return IsSameBreak(a, b) && a.IsLimitEnabled == b.IsLimitEnabled && a.LowerTranslation == b.LowerTranslation && a.UpperTranslation == b.UpperTranslation && a.IsSpringEnabled == b.IsSpringEnabled && a.TargetTranslation == b.TargetTranslation && a.SpringFrequency == b.SpringFrequency && a.SpringDampingRatio == b.SpringDampingRatio && a.IsMotorEnabled == b.IsMotorEnabled && a.MotorSpeed == b.MotorSpeed && a.MaxMotorForce == b.MaxMotorForce;
}


bool IsSameDrive(const BallJoint& a, const BallJoint& b) {
   const bool isSameTarget = rtm::vector_all_equal(rtm::quat_to_vector(a.TargetRotation), rtm::quat_to_vector(b.TargetRotation));
   return IsSameBreak(a, b) && a.IsConeLimitEnabled == b.IsConeLimitEnabled && a.ConeAngle == b.ConeAngle && a.IsTwistLimitEnabled == b.IsTwistLimitEnabled && a.LowerTwistAngle == b.LowerTwistAngle && a.UpperTwistAngle == b.UpperTwistAngle && a.IsSpringEnabled == b.IsSpringEnabled && isSameTarget && a.SpringFrequency == b.SpringFrequency && a.SpringDampingRatio == b.SpringDampingRatio && a.IsMotorEnabled == b.IsMotorEnabled && rtm::vector_all_equal3(a.MotorVelocity, b.MotorVelocity) && a.MaxMotorTorque == b.MaxMotorTorque;
}


bool IsSameDrive(const FixedJoint& a, const FixedJoint& b) {
   return IsSameBreak(a, b) && a.LinearFrequency == b.LinearFrequency && a.LinearDampingRatio == b.LinearDampingRatio && a.AngularFrequency == b.AngularFrequency && a.AngularDampingRatio == b.AngularDampingRatio;
}


bool IsSameDrive(const DistanceJoint& a, const DistanceJoint& b) {
   return IsSameBreak(a, b) && a.Length == b.Length && a.IsSpringEnabled == b.IsSpringEnabled && a.SpringFrequency == b.SpringFrequency && a.SpringDampingRatio == b.SpringDampingRatio && a.IsLimitEnabled == b.IsLimitEnabled && a.MinLength == b.MinLength && a.MaxLength == b.MaxLength && a.IsMotorEnabled == b.IsMotorEnabled && a.MotorSpeed == b.MotorSpeed && a.MaxMotorForce == b.MaxMotorForce;
}


bool IsSameDrive(const WheelJoint& a, const WheelJoint& b) {
   const bool isSameSuspension = a.IsSuspensionSpringEnabled == b.IsSuspensionSpringEnabled && a.SuspensionFrequency == b.SuspensionFrequency && a.SuspensionDampingRatio == b.SuspensionDampingRatio && a.IsSuspensionLimitEnabled == b.IsSuspensionLimitEnabled && a.LowerSuspension == b.LowerSuspension && a.UpperSuspension == b.UpperSuspension;
   const bool isSameMotor = a.IsMotorEnabled == b.IsMotorEnabled && a.MotorSpeed == b.MotorSpeed && a.MaxMotorTorque == b.MaxMotorTorque;
   const bool isSameSteering = a.IsSteeringEnabled == b.IsSteeringEnabled && a.TargetSteeringAngle == b.TargetSteeringAngle && a.SteeringFrequency == b.SteeringFrequency && a.SteeringDampingRatio == b.SteeringDampingRatio && a.MaxSteeringTorque == b.MaxSteeringTorque && a.IsSteeringLimitEnabled == b.IsSteeringLimitEnabled && a.LowerSteeringAngle == b.LowerSteeringAngle && a.UpperSteeringAngle == b.UpperSteeringAngle;
   return IsSameBreak(a, b) && isSameSuspension && isSameMotor && isSameSteering;
}


void ApplyDrive(const b3JointId id, const HingeJoint& joint) {
   ApplyBreak(id, joint);
   b3RevoluteJoint_EnableLimit(id, joint.IsLimitEnabled);
   b3RevoluteJoint_SetLimits(id, joint.LowerAngle, joint.UpperAngle);
   b3RevoluteJoint_EnableSpring(id, joint.IsSpringEnabled);
   b3RevoluteJoint_SetTargetAngle(id, joint.TargetAngle);
   b3RevoluteJoint_SetSpringHertz(id, NonNegative(joint.SpringFrequency));
   b3RevoluteJoint_SetSpringDampingRatio(id, NonNegative(joint.SpringDampingRatio));
   b3RevoluteJoint_EnableMotor(id, joint.IsMotorEnabled);
   b3RevoluteJoint_SetMotorSpeed(id, joint.MotorSpeed);
   b3RevoluteJoint_SetMaxMotorTorque(id, NonNegative(joint.MaxMotorTorque));
}


void ApplyDrive(const b3JointId id, const SliderJoint& joint) {
   ApplyBreak(id, joint);
   b3PrismaticJoint_EnableLimit(id, joint.IsLimitEnabled);
   b3PrismaticJoint_SetLimits(id, joint.LowerTranslation, joint.UpperTranslation);
   b3PrismaticJoint_EnableSpring(id, joint.IsSpringEnabled);
   b3PrismaticJoint_SetTargetTranslation(id, joint.TargetTranslation);
   b3PrismaticJoint_SetSpringHertz(id, NonNegative(joint.SpringFrequency));
   b3PrismaticJoint_SetSpringDampingRatio(id, NonNegative(joint.SpringDampingRatio));
   b3PrismaticJoint_EnableMotor(id, joint.IsMotorEnabled);
   b3PrismaticJoint_SetMotorSpeed(id, joint.MotorSpeed);
   b3PrismaticJoint_SetMaxMotorForce(id, NonNegative(joint.MaxMotorForce));
}


void ApplyDrive(const b3JointId id, const BallJoint& joint) {
   ApplyBreak(id, joint);
   b3SphericalJoint_EnableConeLimit(id, joint.IsConeLimitEnabled);
   // Box3D asserts that a cone angle is at most pi / 2.
   b3SphericalJoint_SetConeLimit(id, std::clamp(joint.ConeAngle, 0.0f, std::numbers::pi_v<float> / 2.0f));
   b3SphericalJoint_EnableTwistLimit(id, joint.IsTwistLimitEnabled);
   b3SphericalJoint_SetTwistLimits(id, joint.LowerTwistAngle, joint.UpperTwistAngle);
   b3SphericalJoint_EnableSpring(id, joint.IsSpringEnabled);
   b3SphericalJoint_SetTargetRotation(id, ToB3Quat(rtm::quat_normalize(joint.TargetRotation)));
   b3SphericalJoint_SetSpringHertz(id, NonNegative(joint.SpringFrequency));
   b3SphericalJoint_SetSpringDampingRatio(id, NonNegative(joint.SpringDampingRatio));
   b3SphericalJoint_EnableMotor(id, joint.IsMotorEnabled);
   b3SphericalJoint_SetMotorVelocity(id, ToB3Vector(joint.MotorVelocity));
   b3SphericalJoint_SetMaxMotorTorque(id, NonNegative(joint.MaxMotorTorque));
}


void ApplyDrive(const b3JointId id, const FixedJoint& joint) {
   ApplyBreak(id, joint);
   b3WeldJoint_SetLinearHertz(id, NonNegative(joint.LinearFrequency));
   b3WeldJoint_SetLinearDampingRatio(id, NonNegative(joint.LinearDampingRatio));
   b3WeldJoint_SetAngularHertz(id, NonNegative(joint.AngularFrequency));
   b3WeldJoint_SetAngularDampingRatio(id, NonNegative(joint.AngularDampingRatio));
}


void ApplyDrive(const b3JointId id, const DistanceJoint& joint) {
   ApplyBreak(id, joint);
   b3DistanceJoint_SetLength(id, joint.Length);
   b3DistanceJoint_EnableSpring(id, joint.IsSpringEnabled);
   b3DistanceJoint_SetSpringHertz(id, NonNegative(joint.SpringFrequency));
   b3DistanceJoint_SetSpringDampingRatio(id, NonNegative(joint.SpringDampingRatio));
   b3DistanceJoint_EnableLimit(id, joint.IsLimitEnabled);
   b3DistanceJoint_SetLengthRange(id, joint.MinLength, joint.MaxLength);
   b3DistanceJoint_EnableMotor(id, joint.IsMotorEnabled);
   b3DistanceJoint_SetMotorSpeed(id, joint.MotorSpeed);
   b3DistanceJoint_SetMaxMotorForce(id, NonNegative(joint.MaxMotorForce));
}


void ApplyDrive(const b3JointId id, const WheelJoint& joint) {
   ApplyBreak(id, joint);
   b3WheelJoint_EnableSuspension(id, joint.IsSuspensionSpringEnabled);
   b3WheelJoint_SetSuspensionHertz(id, NonNegative(joint.SuspensionFrequency));
   b3WheelJoint_SetSuspensionDampingRatio(id, NonNegative(joint.SuspensionDampingRatio));
   b3WheelJoint_EnableSuspensionLimit(id, joint.IsSuspensionLimitEnabled);
   b3WheelJoint_SetSuspensionLimits(id, joint.LowerSuspension, joint.UpperSuspension);
   b3WheelJoint_EnableSpinMotor(id, joint.IsMotorEnabled);
   b3WheelJoint_SetSpinMotorSpeed(id, joint.MotorSpeed);
   b3WheelJoint_SetMaxSpinTorque(id, NonNegative(joint.MaxMotorTorque));
   b3WheelJoint_EnableSteering(id, joint.IsSteeringEnabled);
   b3WheelJoint_SetTargetSteeringAngle(id, joint.TargetSteeringAngle);
   b3WheelJoint_SetSteeringHertz(id, NonNegative(joint.SteeringFrequency));
   b3WheelJoint_SetSteeringDampingRatio(id, NonNegative(joint.SteeringDampingRatio));
   b3WheelJoint_SetMaxSteeringTorque(id, NonNegative(joint.MaxSteeringTorque));
   b3WheelJoint_EnableSteeringLimit(id, joint.IsSteeringLimitEnabled);
   b3WheelJoint_SetSteeringLimits(id, joint.LowerSteeringAngle, joint.UpperSteeringAngle);
}


void ReadState(const b3JointId id, HingeJoint& joint) {
   joint.CurrentAngle = b3RevoluteJoint_GetAngle(id);
}


void ReadState(const b3JointId id, SliderJoint& joint) {
   joint.CurrentTranslation = b3PrismaticJoint_GetTranslation(id);
}


void ReadState(const b3JointId id, BallJoint& joint) {
   joint.CurrentConeAngle = b3SphericalJoint_GetConeAngle(id);
   joint.CurrentTwistAngle = b3SphericalJoint_GetTwistAngle(id);
}


void ReadState(b3JointId, FixedJoint&) {
   // A fixed joint holds its bodies as they were: there is nothing to read.
}


void ReadState(const b3JointId id, DistanceJoint& joint) {
   joint.CurrentLength = b3DistanceJoint_GetCurrentLength(id);
}


void ReadState(const b3JointId id, WheelJoint& joint) {
   joint.CurrentSteeringAngle = b3WheelJoint_GetSteeringAngle(id);
   joint.CurrentSpinSpeed = b3WheelJoint_GetSpinSpeed(id);
}

}
