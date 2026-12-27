using System.Numerics;

namespace Pikzel {

// The kind of an entity's physics body (see docs/Physics.md). Matches Pikzel::BodyType, with None
// added for an entity that has no body.
public enum BodyType : int {
   // No body: no Collider, and not a character with dynamic movement.
   None = -1,
   // Never moves in the simulation: a Collider without a RigidBody.
   Static = 0,
   // Moved by its Transform, pushing dynamic bodies out of its way.
   Kinematic = 1,
   // Moved by the simulation. A character with dynamic movement is one too.
   Dynamic = 2,
}

// A kind of joint component. Matches Pikzel::JointType.
public enum JointType : int {
   Hinge = 0,
   Slider = 1,
   Ball = 2,
   Fixed = 3,
   Distance = 4,
   Wheel = 5,
}

// What a ray, sphere or capsule cast hit (Physics.CastRay, CastSphere and CastCapsule).
public readonly struct PhysicsHit {
   internal PhysicsHit(Entity entity, Vector3 point, Vector3 normal, float distance, int bone) {
      Entity = entity;
      Point = point;
      Normal = normal;
      Distance = distance;
      Bone = bone;
   }

   // The entity whose collider was hit.
   public Entity Entity { get; }
   // Where, in world space: on the collider's surface. For a sphere or capsule cast, where the
   // shape first touched it, not the shape's centre.
   public Vector3 Point { get; }
   // The surface's outward normal there, unit length.
   public Vector3 Normal { get; }
   // How far the ray or shape travelled before it hit, in metres.
   public float Distance { get; }
   // For a ragdoll's body, which of the ragdoll's bones it was (see Ragdoll), and Entity is the
   // character; -1 for anything else.
   public int Bone { get; }
}

// Two colliders hit each other harder than the engine's threshold (1 m/s along the normal): for
// impact sounds and damage, which a gentle contact should not set off (Script.OnContactHit).
public readonly struct ContactHit {
   internal ContactHit(Entity other, Vector3 point, Vector3 normal, float approachSpeed) {
      Other = other;
      Point = point;
      Normal = normal;
      ApproachSpeed = approachSpeed;
   }

   // The entity this script's entity hit, or was hit by.
   public Entity Other { get; }
   // Where they hit, in world space.
   public Vector3 Point { get; }
   // Unit length, pointing from this script's entity towards Other.
   public Vector3 Normal { get; }
   // How fast they were moving towards each other along the normal, in metres per second.
   public float ApproachSpeed { get; }
}

// A joint broke: holding its bodies together took more than its BreakForce or BreakTorque
// (Script.OnJointBreak). The joint's component stays, with IsBroken set; setting IsBroken back to
// false mends it.
public readonly struct JointBreak {
   internal JointBreak(Entity jointEntity, Entity connectedBody, JointType type) {
      JointEntity = jointEntity;
      ConnectedBody = connectedBody;
      Type = type;
   }

   // The entity the joint component is on.
   public Entity JointEntity { get; }
   // The entity it tied JointEntity to; Null for the world.
   public Entity ConnectedBody { get; }
   public JointType Type { get; }
}

}
