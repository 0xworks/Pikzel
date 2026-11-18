using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// The joint components, as scripts drive and read them: motors, spring targets, the readings
// physics writes back, and IsBroken (see "Joints" in docs/Physics.md). Get one from the entity
// with the joint: Entity.HingeJoint, Entity.SliderJoint and so on.
//
// Setting a property writes the component, as the editor's properties panel does, and the
// physics world takes the change up at its next step, changing the joint in place and waking its
// bodies: a script switching a door's motor on works whether the door was asleep or not. The
// readings (CurrentAngle and the like) are written by physics after each frame's step, so OnUpdate
// sees last frame's.
//
// IsBroken is set by physics when the joint breaks (and Script.OnJointBreak is called). Setting it
// back to false mends the joint: physics builds it again where it was first made, pulling its
// bodies back together. Setting it to true breaks the joint quietly, with no event.
//
// Each holds only the entity's handle. Exists says whether the entity has that joint; using one
// it does not have logs an error, once, and reads defaults. They are partial so that the
// generated component wrappers planned for joints' settings can join them (see "Component access"
// in docs/Scripting.md).
internal static unsafe class JointAccess {
   public static bool Exists(Entity entity, JointType type) => entity.Handle != 0 && Bootstrap.Native.HasJoint(ScriptRuntime.RequireContext(), entity.Handle, type) != 0;

   public static bool GetFlag(Entity entity, JointType type, JointField field) {
      int value = 0;
      Bootstrap.Native.GetJointFlag(ScriptRuntime.RequireContext(), entity.Handle, type, field, &value);
      return value != 0;
   }

   public static void SetFlag(Entity entity, JointType type, JointField field, bool value) {
      Bootstrap.Native.SetJointFlag(ScriptRuntime.RequireContext(), entity.Handle, type, field, value ? 1 : 0);
   }

   public static float GetFloat(Entity entity, JointType type, JointField field) {
      float value = 0.0f;
      Bootstrap.Native.GetJointFloat(ScriptRuntime.RequireContext(), entity.Handle, type, field, &value);
      return value;
   }

   public static void SetFloat(Entity entity, JointType type, JointField field, float value) {
      Bootstrap.Native.SetJointFloat(ScriptRuntime.RequireContext(), entity.Handle, type, field, value);
   }

   public static Vector3 GetVector3(Entity entity, JointType type, JointField field) {
      Vector3 value = Vector3.Zero;
      Bootstrap.Native.GetJointVector3(ScriptRuntime.RequireContext(), entity.Handle, type, field, &value);
      return value;
   }

   public static void SetVector3(Entity entity, JointType type, JointField field, Vector3 value) {
      Bootstrap.Native.SetJointVector3(ScriptRuntime.RequireContext(), entity.Handle, type, field, &value);
   }

   public static Quaternion GetQuaternion(Entity entity, JointType type, JointField field) {
      Quaternion value = Quaternion.Identity;
      Bootstrap.Native.GetJointQuaternion(ScriptRuntime.RequireContext(), entity.Handle, type, field, &value);
      return value;
   }

   public static void SetQuaternion(Entity entity, JointType type, JointField field, Quaternion value) {
      Bootstrap.Native.SetJointQuaternion(ScriptRuntime.RequireContext(), entity.Handle, type, field, &value);
   }
}


// Turns about one axis: a door, a lever, a wheel on an axle. Angles in radians.
public readonly partial struct HingeJoint {
   private const JointType Kind = JointType.Hinge;

   internal HingeJoint(Entity entity) {
      Entity = entity;
   }

   public Entity Entity { get; }
   public bool Exists => JointAccess.Exists(Entity, Kind);

   public bool IsBroken {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsBroken);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsBroken, value);
   }

   // The motor turns the joint at MotorSpeed (radians per second) with up to MaxMotorTorque
   // (newton metres). At a speed of zero it is friction.
   public bool IsMotorEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsMotorEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsMotorEnabled, value);
   }

   public float MotorSpeed {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MotorSpeed);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MotorSpeed, value);
   }

   public float MaxMotorTorque {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MaxMotorForce);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MaxMotorForce, value);
   }

   // The spring pulls the joint towards TargetAngle.
   public bool IsSpringEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsSpringEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsSpringEnabled, value);
   }

   public float TargetAngle {
      get => JointAccess.GetFloat(Entity, Kind, JointField.SpringTarget);
      set => JointAccess.SetFloat(Entity, Kind, JointField.SpringTarget, value);
   }

   // The angle the joint has turned through since it was built, as of the last physics step.
   public float CurrentAngle => JointAccess.GetFloat(Entity, Kind, JointField.Current);
}


// Slides along one axis: a drawer, a piston, a lift. Distances in metres.
public readonly partial struct SliderJoint {
   private const JointType Kind = JointType.Slider;

   internal SliderJoint(Entity entity) {
      Entity = entity;
   }

   public Entity Entity { get; }
   public bool Exists => JointAccess.Exists(Entity, Kind);

   public bool IsBroken {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsBroken);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsBroken, value);
   }

   // The motor slides the joint at MotorSpeed (metres per second) with up to MaxMotorForce
   // (newtons).
   public bool IsMotorEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsMotorEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsMotorEnabled, value);
   }

   public float MotorSpeed {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MotorSpeed);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MotorSpeed, value);
   }

   public float MaxMotorForce {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MaxMotorForce);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MaxMotorForce, value);
   }

   // The spring pulls the joint towards TargetTranslation.
   public bool IsSpringEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsSpringEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsSpringEnabled, value);
   }

   public float TargetTranslation {
      get => JointAccess.GetFloat(Entity, Kind, JointField.SpringTarget);
      set => JointAccess.SetFloat(Entity, Kind, JointField.SpringTarget, value);
   }

   // How far the joint has slid since it was built, as of the last physics step.
   public float CurrentTranslation => JointAccess.GetFloat(Entity, Kind, JointField.Current);
}


// Turns freely about a point: a chain link, a shoulder. Angles in radians.
public readonly partial struct BallJoint {
   private const JointType Kind = JointType.Ball;

   internal BallJoint(Entity entity) {
      Entity = entity;
   }

   public Entity Entity { get; }
   public bool Exists => JointAccess.Exists(Entity, Kind);

   public bool IsBroken {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsBroken);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsBroken, value);
   }

   // The motor turns the joint at MotorVelocity (an angular velocity, radians per second about
   // the axis it points along, in the connected body's frame) with up to MaxMotorTorque.
   public bool IsMotorEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsMotorEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsMotorEnabled, value);
   }

   public Vector3 MotorVelocity {
      get => JointAccess.GetVector3(Entity, Kind, JointField.MotorVelocity);
      set => JointAccess.SetVector3(Entity, Kind, JointField.MotorVelocity, value);
   }

   public float MaxMotorTorque {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MaxMotorForce);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MaxMotorForce, value);
   }

   // The spring turns the joint towards TargetRotation, relative to how it was built.
   public bool IsSpringEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsSpringEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsSpringEnabled, value);
   }

   public Quaternion TargetRotation {
      get => JointAccess.GetQuaternion(Entity, Kind, JointField.TargetRotation);
      set => JointAccess.SetQuaternion(Entity, Kind, JointField.TargetRotation, value);
   }

   // How far the joint has swung from its axis, and twisted about it, as of the last physics step.
   public float CurrentConeAngle => JointAccess.GetFloat(Entity, Kind, JointField.Current);
   public float CurrentTwistAngle => JointAccess.GetFloat(Entity, Kind, JointField.CurrentTwistAngle);
}


// Holds two bodies together rigidly, or with springs: a shelf on a wall, a breakable weld.
public readonly partial struct FixedJoint {
   private const JointType Kind = JointType.Fixed;

   internal FixedJoint(Entity entity) {
      Entity = entity;
   }

   public Entity Entity { get; }
   public bool Exists => JointAccess.Exists(Entity, Kind);

   public bool IsBroken {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsBroken);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsBroken, value);
   }
}


// Keeps two points a distance apart: a rod, a spring, a rope. Distances in metres.
public readonly partial struct DistanceJoint {
   private const JointType Kind = JointType.Distance;

   internal DistanceJoint(Entity entity) {
      Entity = entity;
   }

   public Entity Entity { get; }
   public bool Exists => JointAccess.Exists(Entity, Kind);

   public bool IsBroken {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsBroken);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsBroken, value);
   }

   // The motor (a winch) changes the length at MotorSpeed (metres per second) with up to
   // MaxMotorForce (newtons).
   public bool IsMotorEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsMotorEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsMotorEnabled, value);
   }

   public float MotorSpeed {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MotorSpeed);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MotorSpeed, value);
   }

   public float MaxMotorForce {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MaxMotorForce);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MaxMotorForce, value);
   }

   // With the spring enabled, the joint is a spring with rest length Length; without, a rigid
   // rod of that length.
   public bool IsSpringEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsSpringEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsSpringEnabled, value);
   }

   public float Length {
      get => JointAccess.GetFloat(Entity, Kind, JointField.SpringTarget);
      set => JointAccess.SetFloat(Entity, Kind, JointField.SpringTarget, value);
   }

   // The distance between its two points, as of the last physics step.
   public float CurrentLength => JointAccess.GetFloat(Entity, Kind, JointField.Current);
}


// A wheel: spins about its axle, travels on a suspension, and can be steered. Angles in radians.
public readonly partial struct WheelJoint {
   private const JointType Kind = JointType.Wheel;

   internal WheelJoint(Entity entity) {
      Entity = entity;
   }

   public Entity Entity { get; }
   public bool Exists => JointAccess.Exists(Entity, Kind);

   public bool IsBroken {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsBroken);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsBroken, value);
   }

   // The drive motor spins the wheel at MotorSpeed (radians per second) with up to
   // MaxMotorTorque (newton metres).
   public bool IsMotorEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsMotorEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsMotorEnabled, value);
   }

   public float MotorSpeed {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MotorSpeed);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MotorSpeed, value);
   }

   public float MaxMotorTorque {
      get => JointAccess.GetFloat(Entity, Kind, JointField.MaxMotorForce);
      set => JointAccess.SetFloat(Entity, Kind, JointField.MaxMotorForce, value);
   }

   // Steering turns the wheel about its suspension axis towards TargetSteeringAngle.
   public bool IsSteeringEnabled {
      get => JointAccess.GetFlag(Entity, Kind, JointField.IsSteeringEnabled);
      set => JointAccess.SetFlag(Entity, Kind, JointField.IsSteeringEnabled, value);
   }

   public float TargetSteeringAngle {
      get => JointAccess.GetFloat(Entity, Kind, JointField.TargetSteeringAngle);
      set => JointAccess.SetFloat(Entity, Kind, JointField.TargetSteeringAngle, value);
   }

   // As of the last physics step.
   public float CurrentSteeringAngle => JointAccess.GetFloat(Entity, Kind, JointField.Current);
   public float CurrentSpinSpeed => JointAccess.GetFloat(Entity, Kind, JointField.CurrentSpinSpeed);
}

}
