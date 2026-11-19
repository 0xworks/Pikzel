using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// An entity's physics body, as the simulation has it: what kind it is, its mass and velocities,
// and the forces and impulses that move it. Get one from Entity.RigidBody.
//
// The same calls C++ gameplay makes on the PhysicsWorld (see docs/Physics.md), with the same
// rules:
//
//  - Only a dynamic body is moved by forces, impulses and velocities. They do nothing to a static
//    or kinematic body (move a kinematic one by its Transform), or to an entity with no body.
//  - Vectors are in world space; force in newtons, impulse in newton seconds, velocity in metres
//    per second, angular velocity and torque about the world axis they point along (radians per
//    second, newton metres).
//  - A body exists from the first physics step after its entity gains a Collider, so in the
//    OnCreate of the first frame of play an entity has no body yet: SimulatedType is None.
//  - A dynamic character (CharacterController with dynamic movement) is a dynamic body that
//    cannot turn. Pushing it upwards with SetLinearVelocity or an impulse launches it off the
//    ground, as an explosion would.
//
// Like Entity, it holds only the entity's handle, so it can be kept in a field. Every property
// asks the engine when read.
//
// This is the hand-written half of the RigidBody component: what the simulation does. The
// component's settings (Type, LinearDamping, AngularDamping, GravityScale, CanSleep) are in the
// generated half (Generated/Components.g.cs), and changing one rebuilds the body at the next
// physics step, as an edit in the editor does.
public readonly partial struct RigidBody {
   // Whether the entity has a RigidBody component, as Entity.Has<RigidBody>() says. A collider
   // without one is a static body, and has no RigidBody to drive. Asking does not log, as using a
   // missing body does not either.
   public bool Exists => Entity.Has<RigidBody>();

   // The kind of body the simulation has for the entity: None until the first physics step
   // after it gained its collider builds it, and then the component's Type. Type itself is the
   // setting, which the next step takes up.
   public unsafe BodyType SimulatedType {
      get {
         BodyType type = BodyType.None;
         Bootstrap.Native.GetBodyType(ScriptRuntime.RequireContext(), Entity.Handle, &type);
         return type;
      }
   }

   // In kilograms, from the collider's density and volume, or a dynamic character's Mass. Zero
   // for static and kinematic bodies, which nothing can push.
   public unsafe float Mass {
      get {
         float mass = 0.0f;
         Bootstrap.Native.GetMass(ScriptRuntime.RequireContext(), Entity.Handle, &mass);
         return mass;
      }
   }

   public unsafe Vector3 LinearVelocity {
      get {
         Vector3 velocity = Vector3.Zero;
         Bootstrap.Native.GetLinearVelocity(ScriptRuntime.RequireContext(), Entity.Handle, &velocity);
         return velocity;
      }
      set => Bootstrap.Native.SetLinearVelocity(ScriptRuntime.RequireContext(), Entity.Handle, &value);
   }

   public unsafe Vector3 AngularVelocity {
      get {
         Vector3 velocity = Vector3.Zero;
         Bootstrap.Native.GetAngularVelocity(ScriptRuntime.RequireContext(), Entity.Handle, &velocity);
         return velocity;
      }
      set => Bootstrap.Native.SetAngularVelocity(ScriptRuntime.RequireContext(), Entity.Handle, &value);
   }

   // Pushes the body through the coming physics steps. The simulation runs in fixed steps, and a
   // frame may take none, one or several, so a force applied in a frame acts, in full, at every
   // step the next physics update takes, and is then forgotten: push every frame for a steady
   // push. Two forces in one frame add up. For a single push, use an impulse, which changes the
   // velocity at once whatever the steps.
   public unsafe void ApplyForce(Vector3 force) => Bootstrap.Native.ApplyForce(ScriptRuntime.RequireContext(), Entity.Handle, &force, null);

   // As above, at a point in world space: away from the centre of mass, it also turns the body.
   public unsafe void ApplyForce(Vector3 force, Vector3 point) => Bootstrap.Native.ApplyForce(ScriptRuntime.RequireContext(), Entity.Handle, &force, &point);

   // Turns the body through the coming physics steps, as ApplyForce pushes it.
   public unsafe void ApplyTorque(Vector3 torque) => Bootstrap.Native.ApplyTorque(ScriptRuntime.RequireContext(), Entity.Handle, &torque);

   // Changes the body's momentum at once, at its centre of mass: its velocity changes by impulse
   // divided by its mass. A kick, a jump pad, an explosion.
   public unsafe void ApplyImpulse(Vector3 impulse) => Bootstrap.Native.ApplyImpulse(ScriptRuntime.RequireContext(), Entity.Handle, &impulse, null);

   // As above, at a point in world space, which also sets the body turning.
   public unsafe void ApplyImpulse(Vector3 impulse, Vector3 point) => Bootstrap.Native.ApplyImpulse(ScriptRuntime.RequireContext(), Entity.Handle, &impulse, &point);

   public unsafe void ApplyAngularImpulse(Vector3 impulse) => Bootstrap.Native.ApplyAngularImpulse(ScriptRuntime.RequireContext(), Entity.Handle, &impulse);
}

}
