using System;
using System.Globalization;
using System.Numerics;

using Pikzel;

// Scripts the scripting tests put on entities. They report what they see through Log, in lines
// the tests look for, as the tests can only see the managed side through the engine.
namespace Tests {

// Logs each lifecycle call, with its entity's name: "Lifecycle Cube OnCreate".
public class LifecycleScript : Script {
   protected override void OnCreate() => Log.Info($"Lifecycle {Entity.Name} OnCreate");

   protected override void OnUpdate(float deltaTime) => Log.Info($"Lifecycle {Entity.Name} OnUpdate");

   protected override void OnDestroy() => Log.Info($"Lifecycle {Entity.Name} OnDestroy");
}


// Logs its updates, for checking that OnLateUpdate comes after OnUpdate, with the frame's time.
public class LateUpdateScript : Script {
   protected override void OnUpdate(float deltaTime) => Log.Info($"Late {Entity.Name} OnUpdate");

   protected override void OnLateUpdate(float deltaTime) => Log.Info($"Late {Entity.Name} OnLateUpdate {deltaTime:F3}");
}


// Does nothing, for counting calls.
public class EmptyScript : Script {
}


// Keeps the entity named "Target", and every frame tries to move it to (5, 5, 5).
public class StaleHandleScript : Script {
   private Entity _target;

   protected override void OnCreate() {
      _target = Entity.FindByName("Target");
      Log.Info($"StaleHandle found={!_target.IsNull}");
   }

   protected override void OnUpdate(float deltaTime) {
      _target.Translation = new Vector3(5.0f, 5.0f, 5.0f);
      Log.Info($"StaleHandle valid={_target.IsValid} name='{_target.Name}'");
   }
}


// Sets its entity's transform to known values in OnCreate, and logs what it reads back in each
// OnUpdate, which the test changes in between.
public class TransformScript : Script {
   public static readonly Quaternion First = Quaternion.Normalize(new Quaternion(0.1f, 0.2f, 0.3f, 0.9f));
   public static readonly Quaternion Second = Quaternion.CreateFromAxisAngle(Vector3.UnitY, 0.5f);

   protected override void OnCreate() {
      Entity.Translation = new Vector3(1.0f, 2.0f, 3.0f);
      // The engine's quat_mul(First, Second): First, then Second.
      Entity.Rotation = Quaternion.Concatenate(First, Second);
      Entity.Scale = new Vector3(2.0f, 3.0f, 4.0f);
   }

   protected override void OnUpdate(float deltaTime) {
      Log.Info("Transform local " + Format(Entity.Translation, Entity.Rotation, Entity.Scale));
      Log.Info("Transform world " + Format(Entity.WorldTranslation, Entity.WorldRotation, Entity.WorldScale));
      if (Entity.Name == "MoveInWorld") {
         Entity.WorldTranslation = new Vector3(0.0f, 10.0f, 0.0f);
      }
   }

   private static string Format(Vector3 translation, Quaternion rotation, Vector3 scale) {
      return string.Format(CultureInfo.InvariantCulture, "T=({0:F3},{1:F3},{2:F3}) R=({3:F3},{4:F3},{5:F3},{6:F3}) S=({7:F3},{8:F3},{9:F3})",
         translation.X, translation.Y, translation.Z, rotation.X, rotation.Y, rotation.Z, rotation.W, scale.X, scale.Y, scale.Z);
   }
}


// Logs every input query for the "Jump", "Throttle" and "Move" actions.
public class InputScript : Script {
   protected override void OnUpdate(float deltaTime) {
      Vector2 move = Input.GetAxis2D("Move");
      Log.Info(string.Format(CultureInfo.InvariantCulture, "Input down={0} pressed={1} released={2} throttle={3:F2} move=({4:F2},{5:F2})",
         Input.IsDown("Jump"), Input.IsPressed("Jump"), Input.IsReleased("Jump"), Input.GetAxis("Throttle"), move.X, move.Y));
   }
}


// Ends the game on its second frame, as a menu's Quit button would.
public class QuitScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      if (++_frame == 2) {
         Application.Quit();
      }
   }
}


// Lowers the render quality a step each frame, as a settings menu's button would, and logs what it
// reads before and after. Past the lowest, it sets a value that is not a quality.
public class QualityScript : Script {
   protected override void OnUpdate(float deltaTime) {
      RenderQuality before = Application.RenderQuality;
      Application.RenderQuality = before - 1;
      Log.Info($"Quality {before} to {Application.RenderQuality}");
   }
}


// Loads the scene its Next field names on its second frame, as a level's Next button would.
public class SceneLoadScript : Script {
   public Scene Next;
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      if (++_frame == 2) {
         Next.Load();
      }
   }
}


// Logs the clock.
public class TimeScript : Script {
   protected override void OnUpdate(float deltaTime) {
      Log.Info(string.Format(CultureInfo.InvariantCulture, "Time delta={0:F3} argument={1:F3} elapsed={2:F3}", Time.DeltaTime, deltaTime, Time.ElapsedTime));
   }
}


// Draws with DebugDraw: on the first frame a line, a cross (three lines) and a line that is not
// finite, which the engine refuses; on every later frame a single line, so a test can tell that
// the first frame's were cleared.
public class DebugDrawScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      ++_frame;
      if (_frame == 1) {
         DebugDraw.Line(new Vector3(1.0f, 2.0f, 3.0f), new Vector3(4.0f, 5.0f, 6.0f), new Color(0.25f, 0.5f, 0.75f, 0.5f));
         DebugDraw.Cross(Vector3.Zero, 2.0f, Color.Red);
         DebugDraw.Line(Vector3.Zero, new Vector3(float.NaN, 0.0f, 0.0f), Color.White);
      } else {
         DebugDraw.Ray(Vector3.Zero, Vector3.UnitY, Color.Green);
      }
   }
}


// Works the camera stack over three frames, logging the active camera after each step:
//
//  1. The primary camera, then the cutscene's once it is pushed.
//  2. The vehicle's pushed over it, then the cutscene's removed from under it: the vehicle keeps
//     the view. An entity with no Camera is pushed too, and passed over.
//  3. Both removed: back to the primary camera.
public class CameraScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      Entity cutscene = Entity.FindByName("Cutscene Camera");
      Entity vehicle = Entity.FindByName("Vehicle Camera");
      switch (++_frame) {
         case 1:
            Log.Info($"Cameras 1 active={Cameras.Active.Name}");
            Cameras.Push(cutscene);
            Log.Info($"Cameras 1 pushed={Cameras.Active.Name}");
            break;
         case 2:
            Cameras.Push(vehicle);
            Cameras.Push(Entity);
            Cameras.Remove(cutscene);
            Log.Info($"Cameras 2 active={Cameras.Active.Name}");
            break;
         case 3:
            Cameras.Remove(vehicle);
            Cameras.Remove(Entity);
            Log.Info($"Cameras 3 active={Cameras.Active.Name}");
            break;
      }
   }
}


// Throws in its second OnUpdate.
public class ThrowingScript : Script {
   private int _updates;

   protected override void OnUpdate(float deltaTime) {
      ++_updates;
      Log.Info($"Throwing update {_updates}");
      if (_updates == 2) {
         throw new InvalidOperationException("Deliberate failure");
      }
   }
}


// Something a script can be hit through, to show GetScript finding a script by an interface.
public interface IHittable {
   int Hit();
}


// The script SeekerScript looks up. It counts how often it is hit.
public class TargetScript : Script, IHittable {
   public int Hits { get; private set; }

   public int Hit() => ++Hits;
}


// Looks up the scripts on the entities named "Target" (a TargetScript), "Thrower" (a
// ThrowingScript, disabled by its second update) and "Bare" (no script) every frame, hits the
// target through its class, and logs what it found:
// "Seek 1 typed=True hits=1 interface=True base=True wrong=False thrower=True bare=False null=False".
public class SeekerScript : Script {
   private Entity _target;
   private Entity _thrower;
   private Entity _bare;
   private int _frame;

   protected override void OnCreate() {
      _target = Entity.FindByName("Target");
      _thrower = Entity.FindByName("Thrower");
      _bare = Entity.FindByName("Bare");
   }

   protected override void OnUpdate(float deltaTime) {
      ++_frame;
      bool isTyped = _target.TryGetScript(out TargetScript? target);
      int hits = isTyped ? target!.Hit() : 0;
      IHittable? hittable = _target.GetScript<IHittable>();
      Log.Info($"Seek {_frame} typed={isTyped} hits={hits} interface={hittable != null} base={_target.HasScript<Script>()} wrong={_target.HasScript<SeekerScript>()} thrower={_thrower.HasScript<ThrowingScript>()} bare={_bare.HasScript<Script>()} null={Entity.Null.HasScript<Script>()}");
   }
}


// Not a script class: abstract, so it cannot be named by a Script component.
public abstract class AbstractScript : Script {
}

}
