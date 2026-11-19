namespace Pikzel {

// The joint components, as scripts drive and read them: motors, springs, limits, the readings
// physics writes back, and IsBroken (see "Joints" in docs/Physics.md). Get one from the entity
// with the joint: Entity.HingeJoint, Entity.SliderJoint and so on, or Entity.Get<HingeJoint>().
//
// Every setting is a field of the component, so the properties are generated, with the rest of
// the components' (Generated/Components.g.cs): a hinge's IsMotorEnabled, MotorSpeed (radians per
// second), MaxMotorTorque (newton metres), IsSpringEnabled and TargetAngle; a slider's
// MotorSpeed (metres per second), MaxMotorForce (newtons) and TargetTranslation; a ball joint's
// MotorVelocity (an angular velocity about the axis it points along, in the connected body's
// frame) and TargetRotation; a distance joint's Length, a spring's rest length or a rod's length;
// a wheel's drive motor and steering (IsSteeringEnabled, TargetSteeringAngle). Each also has its
// anchor, axes, limits and break thresholds. Angles are in radians.
//
// Setting a property writes the component, as the editor's properties panel does, and the
// physics world takes the change up at its next step, changing the joint in place and waking its
// bodies: a script switching a door's motor on works whether the door was asleep or not. The
// readings (CurrentAngle, CurrentTranslation, CurrentConeAngle and CurrentTwistAngle,
// CurrentLength, CurrentSteeringAngle and CurrentSpinSpeed) are written by physics after each
// frame's step, so OnUpdate sees last frame's, and have no setter.
//
// IsBroken is set by physics when the joint breaks (and Script.OnJointBreak is called). Setting it
// back to false mends the joint: physics builds it again where it was first made, pulling its
// bodies back together. Setting it to true breaks the joint quietly, with no event.
//
// Exists says whether the entity has that joint, without reporting it missing; using one it does
// not have logs an error, once, and reads defaults.

// Turns about one axis: a door, a lever, a wheel on an axle.
public readonly partial struct HingeJoint {
   public bool Exists => Entity.Has<HingeJoint>();
}

// Slides along one axis: a drawer, a piston, a lift.
public readonly partial struct SliderJoint {
   public bool Exists => Entity.Has<SliderJoint>();
}

// Turns freely about a point: a chain link, a shoulder.
public readonly partial struct BallJoint {
   public bool Exists => Entity.Has<BallJoint>();
}

// Holds two bodies together rigidly, or with springs: a shelf on a wall, a breakable weld.
public readonly partial struct FixedJoint {
   public bool Exists => Entity.Has<FixedJoint>();
}

// Keeps two points a distance apart: a rod, a spring, a rope.
public readonly partial struct DistanceJoint {
   public bool Exists => Entity.Has<DistanceJoint>();
}

// A wheel: spins about its axle, travels on a suspension, and can be steered.
public readonly partial struct WheelJoint {
   public bool Exists => Entity.Has<WheelJoint>();
}

}
