#pragma once

#include "Pikzel/Physics/PhysicsComponents.h"

#include <box3d/types.h>

// The joint components (see "Joints" in PhysicsComponents.h) as Box3D joints: the part of the
// joint support that knows Box3D's joint functions, one overload per kind of joint. PhysicsWorld
// decides when joints are built, changed and destroyed; these do the building and changing.
// Internal to src/Pikzel/Physics, like Box3DConversions.h.
//
// Each component's settings fall into two groups, which these functions keep apart:
//
//  - Its frame: where the joint is on each body, and what it ties them to (the anchors, axes,
//    ConnectedBody and CollideConnected). Changing any of them builds a new joint.
//  - Its drive: limits, springs, motors and break thresholds. Box3D changes each of these on a
//    joint in place, and gameplay changes some every frame (a motor's speed, a spring's target),
//    so they are set on the joint that is there, without rebuilding it. A joint rebuilt would
//    start again from no remembered impulses, so would jolt.
namespace Pikzel::Box3D {

// Where a joint is on its two bodies, in each body's space, in Box3D's convention for its kind
// (see ToB3JointFrame).
struct JointFrames {
   b3Transform onA = {};
   b3Transform onB = {};
};

// A joint frame (JointFrame: Z along the joint's axis, X across it) turned into the axes Box3D uses
// for a kind of joint, and back. Box3D's revolute, spherical and wheel joints turn about Z and
// measure from X, as the engine's frames do; its prismatic joint slides along X, so a slider's
// frame is turned a quarter turn about Y to bring its axis from Z to X.
b3Transform ToB3JointFrame(JointType type, const JointFrame& frame);
JointFrame FromB3JointFrame(JointType type, b3Transform frame);

// Creates the Box3D joint between bodyA (the connected body, or the world's ground body) and bodyB
// (the entity's), with the given frames and all of joint's settings.
b3JointId CreateJoint(b3WorldId world, b3BodyId bodyA, b3BodyId bodyB, const JointFrames& frames, const HingeJoint& joint, void* userData);
b3JointId CreateJoint(b3WorldId world, b3BodyId bodyA, b3BodyId bodyB, const JointFrames& frames, const SliderJoint& joint, void* userData);
b3JointId CreateJoint(b3WorldId world, b3BodyId bodyA, b3BodyId bodyB, const JointFrames& frames, const BallJoint& joint, void* userData);
b3JointId CreateJoint(b3WorldId world, b3BodyId bodyA, b3BodyId bodyB, const JointFrames& frames, const FixedJoint& joint, void* userData);
b3JointId CreateJoint(b3WorldId world, b3BodyId bodyA, b3BodyId bodyB, const JointFrames& frames, const DistanceJoint& joint, void* userData);
b3JointId CreateJoint(b3WorldId world, b3BodyId bodyA, b3BodyId bodyB, const JointFrames& frames, const WheelJoint& joint, void* userData);

// Whether two versions of a component have the same drive (see above), and so need nothing set.
bool IsSameDrive(const HingeJoint& a, const HingeJoint& b);
bool IsSameDrive(const SliderJoint& a, const SliderJoint& b);
bool IsSameDrive(const BallJoint& a, const BallJoint& b);
bool IsSameDrive(const FixedJoint& a, const FixedJoint& b);
bool IsSameDrive(const DistanceJoint& a, const DistanceJoint& b);
bool IsSameDrive(const WheelJoint& a, const WheelJoint& b);

// Sets the joint's drive (see above) from the component.
void ApplyDrive(b3JointId id, const HingeJoint& joint);
void ApplyDrive(b3JointId id, const SliderJoint& joint);
void ApplyDrive(b3JointId id, const BallJoint& joint);
void ApplyDrive(b3JointId id, const FixedJoint& joint);
void ApplyDrive(b3JointId id, const DistanceJoint& joint);
void ApplyDrive(b3JointId id, const WheelJoint& joint);

// Writes how the joint is now into the component's runtime state: a hinge's angle, a slider's
// translation, and so on.
void ReadState(b3JointId id, HingeJoint& joint);
void ReadState(b3JointId id, SliderJoint& joint);
void ReadState(b3JointId id, BallJoint& joint);
void ReadState(b3JointId id, FixedJoint& joint);
void ReadState(b3JointId id, DistanceJoint& joint);
void ReadState(b3JointId id, WheelJoint& joint);

}
