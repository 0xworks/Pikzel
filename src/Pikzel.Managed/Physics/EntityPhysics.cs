using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// An entity's physics, reached through the entity: its body, its character controller, its
// joints, and teleporting it. Each accessor is a small struct holding the entity's handle, made
// without asking the engine anything, so it is cheap to make and safe to keep.
public readonly partial struct Entity {
   public RigidBody RigidBody => new(this);

   public CharacterController CharacterController => new(this);

   public HingeJoint HingeJoint => new(this);

   public SliderJoint SliderJoint => new(this);

   public BallJoint BallJoint => new(this);

   public FixedJoint FixedJoint => new(this);

   public DistanceJoint DistanceJoint => new(this);

   public WheelJoint WheelJoint => new(this);

   // Puts the entity at position, in world space, at once, at rest, as for a respawn: unlike
   // setting WorldTranslation, a character or kinematic body does not sweep there through what is
   // in between, and a dynamic body loses its velocity. Its rotation is kept. A character's
   // position is its feet.
   public unsafe void Teleport(Vector3 position) => Bootstrap.Native.Teleport(ScriptRuntime.RequireContext(), Handle, &position);
}

}
