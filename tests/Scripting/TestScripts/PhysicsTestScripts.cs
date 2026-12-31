using System;
using System.Globalization;
using System.Numerics;

using Pikzel;

// Scripts for the physics scripting tests (tests/Scripting/ScriptPhysicsTests.cpp). As in
// TestScripts.cs, they report what they see through Log, in lines the tests look for.
namespace Tests {

internal static class Format {
   public static string Vector(Vector3 vector) => string.Format(CultureInfo.InvariantCulture, "({0:F2},{1:F2},{2:F2})", vector.X, vector.Y, vector.Z);

   public static string Number(float value) => value.ToString("F2", CultureInfo.InvariantCulture);

   public static string Quaternion(Quaternion rotation) => string.Format(CultureInfo.InvariantCulture, "({0:F2},{1:F2},{2:F2},{3:F2})", rotation.X, rotation.Y, rotation.Z, rotation.W);
}


// Exercises the rigid body API on its entity, one step a frame, logging what it reads back:
//
//  1. before the first physics step: no body yet;
//  2. its type and mass; sets the linear and angular velocity and reads them back;
//  3. an impulse of mass * (0, 0, -2) at the centre;
//  4 to 6. a force of mass * (1, 0, 0), every frame, which the test measures;
//  7. teleports the entity to (10, 1, 0).
public class BodyScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      ++_frame;
      RigidBody body = Entity.RigidBody;
      switch (_frame) {
         case 1:
            Log.Info($"Body 1 type={body.SimulatedType}");
            break;
         case 2:
            Log.Info($"Body 2 type={body.SimulatedType} mass={Format.Number(body.Mass)}");
            body.LinearVelocity = new Vector3(1.0f, 2.0f, 3.0f);
            body.AngularVelocity = new Vector3(0.0f, 1.0f, 0.0f);
            Log.Info($"Body 2 linear={Format.Vector(body.LinearVelocity)} angular={Format.Vector(body.AngularVelocity)}");
            break;
         case 3:
            body.LinearVelocity = Vector3.Zero;
            body.AngularVelocity = Vector3.Zero;
            body.ApplyImpulse(new Vector3(0.0f, 0.0f, -2.0f) * body.Mass);
            Log.Info($"Body 3 linear={Format.Vector(body.LinearVelocity)}");
            body.LinearVelocity = Vector3.Zero;
            break;
         case 4:
         case 5:
         case 6:
            body.ApplyForce(new Vector3(1.0f, 0.0f, 0.0f) * body.Mass);
            break;
         case 7:
            Entity.Teleport(new Vector3(10.0f, 1.0f, 0.0f));
            Log.Info($"Body 7 at={Format.Vector(Entity.WorldTranslation)} linear={Format.Vector(body.LinearVelocity)}");
            break;
      }
   }
}


// Runs queries from its OnUpdate, on the second frame (once the bodies exist), and logs them.
// The test puts a "Floor" on the Static layer with its top at y = 0, a 1 m "Crate" on Default at
// (0, 1, 0), and this script's entity, "Asker", a 0.5 m box on Default at (0, 3, 0).
public class QueryScript : Script {
   private int _frame;
   private uint _staticOnly;
   private uint _playerOnly;

   protected override void OnCreate() {
      _staticOnly = Physics.GetLayerMask("Static");
      _playerOnly = Physics.GetLayerMask("Player");
      Log.Info($"Query layers static={Physics.GetLayer("Static")} missing={Physics.GetLayer("Nope")} mask={Physics.GetLayerMask("Static", "Player")} unknown={Physics.GetLayerMask("Nope")}");
   }

   protected override void OnUpdate(float deltaTime) {
      if (++_frame != 2) {
         return;
      }
      // Straight down from 2 m above the asker, through it, the crate and the floor.
      Vector3 origin = Entity.WorldTranslation + new Vector3(0.0f, 2.0f, 0.0f);
      LogRay("ignoring", Physics.CastRay(origin, -Vector3.UnitY, 10.0f, out PhysicsHit hit, ignored: Entity), hit);
      LogRay("all", Physics.CastRay(origin, -Vector3.UnitY, 10.0f, out hit), hit);
      LogRay("static", Physics.CastRay(origin, -Vector3.UnitY, 10.0f, out hit, _staticOnly, Entity), hit);
      LogRay("player", Physics.CastRay(origin, -Vector3.UnitY, 10.0f, out hit, _playerOnly, Entity), hit);
      // Sideways, at the crate's height, from 3 m away.
      // Box3D stops a cast a little short, by its contact skin, so this distance is logged to 0.1 m.
      bool isHit = Physics.CastSphere(new Vector3(3.0f, 1.0f, 0.0f), 0.5f, -Vector3.UnitX, 10.0f, out hit);
      Log.Info(isHit ? $"Query sphere hit={hit.Entity.Name} distance={hit.Distance.ToString("F1", CultureInfo.InvariantCulture)} normal={Format.Vector(hit.Normal)}" : "Query sphere miss");
      isHit = Physics.CastCapsule(new Vector3(3.0f, 0.8f, 0.0f), new Vector3(3.0f, 1.2f, 0.0f), 0.5f, -Vector3.UnitX, 10.0f, out hit);
      Log.Info(isHit ? $"Query capsule hit={hit.Entity.Name} distance={hit.Distance.ToString("F1", CultureInfo.InvariantCulture)} normalX={Format.Number(hit.Normal.X)}" : "Query capsule miss");

      Span<Entity> found = stackalloc Entity[8];
      int count = Physics.OverlapSphere(new Vector3(0.0f, 1.0f, 0.0f), 3.0f, found);
      Log.Info($"Query overlap count={count} names={Names(found[..Math.Min(count, found.Length)])}");
      Span<Entity> one = stackalloc Entity[1];
      count = Physics.OverlapSphere(new Vector3(0.0f, 1.0f, 0.0f), 3.0f, one);
      Log.Info($"Query overlap small count={count} written={!one[0].IsNull}");
      count = Physics.OverlapSphere(new Vector3(0.0f, 1.0f, 0.0f), 3.0f, found, _staticOnly);
      Log.Info($"Query overlap static count={count} names={Names(found[..Math.Min(count, found.Length)])}");
   }

   private static void LogRay(string label, bool isHit, PhysicsHit hit) {
      Log.Info(isHit ? $"Query {label} hit={hit.Entity.Name} distance={Format.Number(hit.Distance)} normal={Format.Vector(hit.Normal)}" : $"Query {label} miss");
   }

   private static string Names(ReadOnlySpan<Entity> entities) {
      var names = new string[entities.Length];
      for (int i = 0; i < entities.Length; ++i) {
         names[i] = entities[i].Name;
      }
      Array.Sort(names, StringComparer.Ordinal);
      return string.Join(",", names);
   }
}


// Logs every physics event its entity gets: "Event Sensor SensorEnter Ball".
public class EventScript : Script {
   protected override void OnSensorEnter(Entity other) => Log.Info($"Event {Entity.Name} SensorEnter {other.Name}");

   protected override void OnSensorExit(Entity other) => Log.Info($"Event {Entity.Name} SensorExit {other.Name}");

   protected override void OnContactBegin(Entity other) => Log.Info($"Event {Entity.Name} ContactBegin {other.Name}");

   protected override void OnContactEnd(Entity other) => Log.Info($"Event {Entity.Name} ContactEnd {other.Name}");

   protected override void OnContactHit(ContactHit hit) {
      Log.Info($"Event {Entity.Name} ContactHit {hit.Other.Name} fast={hit.ApproachSpeed > 1.0f} normal={Format.Vector(hit.Normal)}");
   }

   protected override void OnJointBreak(JointBreak jointBreak) {
      string connected = jointBreak.ConnectedBody.IsNull ? "world" : jointBreak.ConnectedBody.Name;
      Log.Info($"Event {Entity.Name} JointBreak joint={jointBreak.JointEntity.Name} connected={connected} type={jointBreak.Type}");
   }
}


// An EventScript that also logs its OnUpdate, to show where events fall in the frame.
public class OrderedEventScript : EventScript {
   private int _frame;

   protected override void OnUpdate(float deltaTime) => Log.Info($"Event {Entity.Name} OnUpdate {++_frame}");
}


// A sensor that destroys whatever enters it, and logs it.
public class CollectorScript : Script {
   protected override void OnSensorEnter(Entity other) {
      Log.Info($"Event {Entity.Name} collects {other.Name}");
      other.Destroy();
   }

   protected override void OnSensorExit(Entity other) => Log.Info($"Event {Entity.Name} SensorExit {other.Name}");
}


// Throws when its entity begins touching anything, which disables it: it logs no more updates.
public class ThrowingEventScript : Script {
   protected override void OnUpdate(float deltaTime) => Log.Info($"ThrowingEvent {Entity.Name} update");

   protected override void OnContactBegin(Entity other) => throw new InvalidOperationException("Deliberate failure in an event");
}


// Drives the hinge on its entity: logs its settings, switches its motor on at 2 rad/s from the
// second frame, and logs its angle each frame; on the frame after its hinge reads broken, mends it.
public class HingeScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      HingeJoint hinge = Entity.HingeJoint;
      ++_frame;
      if (_frame == 1) {
         Log.Info($"Hinge exists={hinge.Exists} slider={Entity.SliderJoint.Exists} motor={hinge.IsMotorEnabled} torque={Format.Number(hinge.MaxMotorTorque)}");
         hinge.IsMotorEnabled = true;
         hinge.MotorSpeed = 2.0f;
         hinge.MaxMotorTorque = 1000.0f;
         hinge.TargetAngle = 0.25f;
         Log.Info($"Hinge set motor={hinge.IsMotorEnabled} speed={Format.Number(hinge.MotorSpeed)} torque={Format.Number(hinge.MaxMotorTorque)} target={Format.Number(hinge.TargetAngle)}");
      }
      Log.Info($"Hinge angle={Format.Number(hinge.CurrentAngle)} broken={hinge.IsBroken}");
      if (hinge.IsBroken) {
         hinge.IsBroken = false;
         Log.Info("Hinge mended");
      }
   }
}


// Logs, on its first update, which physics components its own entity and the entities named
// "Floor" and "Character" have: "Exists self body=True character=False hinge=False ...".
public class ExistsScript : Script {
   private bool _isLogged;

   protected override void OnUpdate(float deltaTime) {
      if (_isLogged) {
         return;
      }
      _isLogged = true;
      Entity floor = Entity.FindByName("Floor");
      Entity character = Entity.FindByName("Character");
      Log.Info($"Exists self body={Entity.RigidBody.Exists} character={Entity.CharacterController.Exists} hinge={Entity.HingeJoint.Exists}");
      Log.Info($"Exists floor body={floor.RigidBody.Exists} character={floor.CharacterController.Exists}");
      Log.Info($"Exists character body={character.RigidBody.Exists} character={character.CharacterController.Exists}");
      Log.Info($"Exists null body={Entity.Null.RigidBody.Exists} character={Entity.Null.CharacterController.Exists}");
   }
}


// A sensor that logs what is inside it whenever that changes: "Inside count=2 names=Box A,Box B",
// with names sorted. It also checks that a span too small for them all is given the full count,
// and that an entity that is not a sensor has nothing inside it.
public class SensorWatchScript : Script {
   private string _last = "";

   protected override void OnUpdate(float deltaTime) {
      Span<Entity> inside = stackalloc Entity[8];
      int count = Physics.GetSensorOverlaps(Entity, inside);
      var names = new string[Math.Min(count, inside.Length)];
      for (int i = 0; i < names.Length; ++i) {
         names[i] = inside[i].Name;
      }
      Array.Sort(names, StringComparer.Ordinal);
      string report = $"Inside count={count} names={string.Join(",", names)}";
      if (report != _last) {
         _last = report;
         Log.Info(report);
         Span<Entity> one = stackalloc Entity[1];
         Log.Info($"Inside small={Physics.GetSensorOverlaps(Entity, one)} floor={Physics.GetSensorOverlaps(Entity.FindByName("Floor"), inside)}");
      }
   }
}


// Moves its character at 2 m/s along -Z, and jumps on its tenth frame, logging what the
// controller reports.
public class CharacterScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      CharacterController character = Entity.CharacterController;
      ++_frame;
      character.Move(new Vector3(0.0f, 0.0f, -2.0f * deltaTime));
      CharacterState state = character.State;
      if (_frame == 10) {
         Log.Info($"Character grounded={state.IsGrounded} hasGround={state.HasGround} normal={Format.Vector(state.GroundNormal)} dynamic={state.IsDynamic}");
         Log.Info($"Character jump={character.Jump(4.0f)} again={character.Jump(4.0f)} speed={Format.Number(character.VerticalSpeed)} grounded={character.IsGrounded}");
      }
   }
}

// Takes its character out of the physics world on its first frame and lifts it 0.1 m a frame, as
// a climb's root motion would, then puts it back on its eleventh.
public class SuspendCharacterScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      CharacterController character = Entity.CharacterController;
      ++_frame;
      if (_frame == 1) {
         character.IsSuspended = true;
         Log.Info($"Suspend suspended={character.IsSuspended}");
      }
      if (_frame <= 10) {
         Entity.WorldTranslation += new Vector3(0.0f, 0.1f, 0.0f);
      } else if (_frame == 11) {
         Log.Info($"Suspend height={Format.Number(Entity.WorldTranslation.Y)}");
         character.IsSuspended = false;
         Log.Info($"Suspend suspended={character.IsSuspended}");
      }
   }
}

// On a character with a Ragdoll, high in the air:
//
//  1. its bones, by name and number;
//  3. a ray from above, which hits its kinematic body and names the bone; it switches the ragdoll
//     on and pushes that bone along +Z, in the same frame;
//  5. where its first bone is and which way it lies, now that it simulates.
public class RagdollScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      Ragdoll ragdoll = Entity.Get<Ragdoll>();
      ++_frame;
      if (_frame == 1) {
         Log.Info($"Ragdoll count={ragdoll.BoneCount} spine={ragdoll.FindBone("Spine")} missing={ragdoll.FindBone("Chest")} name={ragdoll.GetBoneName(1)} none={ragdoll.GetBoneName(9) ?? "null"}");
      } else if (_frame == 3) {
         Vector3 origin = Entity.WorldTranslation + new Vector3(0.0f, 3.0f, 0.0f);
         if (Physics.CastRay(origin, -Vector3.UnitY, 10.0f, out PhysicsHit hit)) {
            Log.Info($"Ragdoll hit={hit.Entity.Name} bone={hit.Bone} name={ragdoll.GetBoneName(hit.Bone)}");
            ragdoll.Mode = RagdollMode.Falling;
            ragdoll.ApplyImpulse(hit.Bone, new Vector3(0.0f, 0.0f, 10.0f), hit.Point);
         } else {
            Log.Info("Ragdoll miss");
         }
      } else if (_frame == 5) {
         bool isPosed = ragdoll.TryGetBonePose(0, out Vector3 position, out Quaternion rotation);
         Log.Info($"Ragdoll posed={isPosed} high={position.Y > 5.0f} facing={ragdoll.TryGetFacing(out RagdollFacing facing)}");
      }
   }
}


// Starts its ragdoll moving along +Z on its third frame, after two calls that are refused.
public class MovingRagdollScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      if (++_frame != 3) {
         return;
      }
      SkeletonPose skeleton = Entity.Get<SkeletonPose>();
      JointTransform[] earlier = new JointTransform[skeleton.JointCount];
      skeleton.GetJointTransforms(0, earlier);
      foreach (ref JointTransform joint in earlier.AsSpan()) {
         joint.Translation -= new Vector3(0.0f, 0.0f, 0.05f);
      }
      Ragdoll ragdoll = Entity.Get<Ragdoll>();
      bool isShort = ragdoll.StartMoving(earlier.AsSpan(1), 0.01f);
      bool isTimeless = ragdoll.StartMoving(earlier, 0.0f);
      Log.Info($"Moving short={isShort} timeless={isTimeless} started={ragdoll.StartMoving(earlier, 0.01f)} falling={ragdoll.Mode == RagdollMode.Falling}");
   }
}


// Sets off a blast a metre to its -X side on its second frame, once its body is built.
public class BlastScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      if (++_frame == 2) {
         Physics.Blast(Entity.WorldTranslation - Vector3.UnitX, 5.0f, 10.0f);
      }
   }
}

}
