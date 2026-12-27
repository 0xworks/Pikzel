using System.Numerics;
using System.Reflection;

using Pikzel;

// Scripts for the component access tests (tests/Scripting/ScriptComponentTests.cpp). As in
// TestScripts.cs, they report what they see through Log, in lines the tests look for.
namespace Tests {

// Reads every kind of field the test set up on the entities named below, logs what it read, then
// writes new values to each, which the test checks on the C++ side:
//
//    "Components read ..." with what C++ set, and "Components wrote ..." with what it set, read back.
//
// The kinds: Bool (Animator.IsLooping), Float (Animator.Speed), Uint32 (Collider.Layer), Float3
// (Light.Color), Vector3 (Collider.Center), Quaternion (Transform.Rotation), Enum (Light.Type),
// Guid with FieldHint::Asset (Animator.Graph), and Id with FieldHint::Entity
// (ThirdPersonCamera.Target).
public class ComponentRoundTripScript : Script {
   protected override void OnCreate() {
      Entity lamp = Entity.FindByName("Lamp");
      Entity camera = Entity.FindByName("Camera");
      Light light = lamp.Get<Light>();
      Animator animator = Entity.Get<Animator>();
      Collider collider = Entity.Get<Collider>();
      Transform transform = Entity.Get<Transform>();
      ThirdPersonCamera follow = camera.Get<ThirdPersonCamera>();

      Log.Info($"Components read looping={animator.IsLooping} speed={Format.Number(animator.Speed)} layer={collider.Layer} color={Format.Vector(light.Color)} center={Format.Vector(collider.Center)} rotation={Format.Quaternion(transform.Rotation)} type={light.Type} graph={animator.Graph} target={follow.Target.Name}");

      animator.IsLooping = true;
      animator.Speed = 1.5f;
      collider.Layer = 3;
      light.Color = new Vector3(0.25f, 0.5f, 1.0f);
      collider.Center = new Vector3(1.0f, 2.0f, 3.0f);
      transform.Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitY, 0.5f);
      light.Type = LightType.Spot;
      animator.Graph = AssetId.Parse("0123456789abcdef0011223344556677");
      follow.Target = Entity;

      Log.Info($"Components wrote looping={animator.IsLooping} speed={Format.Number(animator.Speed)} layer={collider.Layer} color={Format.Vector(light.Color)} center={Format.Vector(collider.Center)} rotation={Format.Quaternion(transform.Rotation)} type={light.Type} graph={animator.Graph} target={follow.Target.Name}");
   }
}


// Sends its SteeringAgent to a moving goal on its first frame, and stops it on its second.
public class SteeringScript : Script {
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      SteeringAgent agent = Entity.Get<SteeringAgent>();
      if (++_frame == 1) {
         agent.SteerTo(new Vector3(1.0f, 2.0f, 3.0f), new Vector3(4.0f, 0.0f, 0.0f));
      } else if (_frame == 2) {
         agent.Stop();
      }
   }
}


// Asks for components the entity does or does not have, and uses one it does not have, once in
// OnCreate and once more in OnUpdate: the second is not reported again. Then the test destroys
// the lamp, whose Light the script keeps using.
public class MissingComponentScript : Script {
   private Light _lamp;
   private int _frame;

   protected override void OnCreate() {
      _lamp = Entity.FindByName("Lamp").Get<Light>();
      bool hasLight = Entity.TryGet(out Light light);
      Log.Info($"Missing has={Entity.Has<Light>()} try={hasLight} lamp={_lamp.Entity.Has<Light>()} null={Entity.Null.Has<Light>()}");
      // Not there: reported once, and defaults read.
      light.Intensity = 5.0f;
      Log.Info($"Missing read intensity={Format.Number(light.Intensity)} type={light.Type} color={Format.Vector(light.Color)}");
   }

   protected override void OnUpdate(float deltaTime) {
      ++_frame;
      Light light = Entity.Get<Light>();
      light.Intensity = 6.0f;
      Log.Info($"Missing frame={_frame} lamp={Format.Number(_lamp.Intensity)} valid={_lamp.Entity.IsValid}");
      _lamp.Intensity = 7.0f;
   }
}


// Adds a Light to its entity, sets it, and removes a Collider; then tries to add and remove a
// Transform, which every entity has.
public class AddRemoveComponentScript : Script {
   protected override void OnCreate() {
      Light light = Entity.Add<Light>();
      light.Intensity = 12.0f;
      Light again = Entity.Add<Light>();
      bool removed = Entity.Remove<Collider>();
      bool removedAgain = Entity.Remove<Collider>();
      bool removedTransform = Entity.Remove<Transform>();
      Log.Info($"AddRemove light={Entity.Has<Light>()} intensity={Format.Number(again.Intensity)} removed={removed} again={removedAgain} collider={Entity.Has<Collider>()} transform={removedTransform}");
   }
}


// Sets fields to values the engine refuses: a float that is not finite, a vector with one that is
// not, and an enum value the enum does not name. Each is reported, and the field keeps its value.
public class InvalidValuesScript : Script {
   protected override void OnCreate() {
      Light light = Entity.Get<Light>();
      light.Intensity = float.NaN;
      light.Color = new Vector3(float.PositiveInfinity, 0.0f, 0.0f);
      light.Type = (LightType)99;
      Log.Info($"Invalid intensity={Format.Number(light.Intensity)} color={Format.Vector(light.Color)} type={light.Type}");
   }
}


// Asks the generated types whether their read-only fields have setters, by reflection. Whether
// they do is a matter of the C# compiler: "joint.CurrentAngle = 1.0f;" does not compile, as there
// is no setter to call. Reflection is the way to check that from a test, without a test that
// fails to compile.
public class ReadOnlyFieldsScript : Script {
   protected override void OnCreate() {
      Log.Info($"ReadOnly mesh={CanWrite(typeof(MeshInstance), "Mesh")} angle={CanWrite(typeof(HingeJoint), "CurrentAngle")} broken={CanWrite(typeof(HingeJoint), "IsBroken")} speed={CanWrite(typeof(Animator), "Speed")}");
   }

   private static bool CanWrite(System.Type type, string property) => type.GetProperty(property, BindingFlags.Public | BindingFlags.Instance)!.CanWrite;
}


// Swaps the materials its entity's mesh is drawn with: gives part 1 one of its fields', then, the next
// update, gives it back to the mesh, and tries a part no mesh has.
public class MaterialScript : Script {
   public Material Alarm;
   public Material[] Others = [];
   private int _frame;

   protected override void OnUpdate(float deltaTime) {
      MeshInstance mesh = Entity.Get<MeshInstance>();
      if (++_frame == 1) {
         mesh.SetMaterial(1, Alarm);
         mesh.SetMaterial(-1, Alarm);
         Log.Info($"Material own={mesh.GetMaterial(0).IsNull} given={mesh.GetMaterial(1) == Alarm} others={Others.Length}");
      } else {
         mesh.SetMaterial(1, Material.Null);
      }
   }
}


// Drives the Animator's graph inputs, as the C++ PlayerCharacter does: a Float, a Bool, a Vector3
// and a Quaternion input, a trigger, and a target, then reads them back, and
// reads a curve of the pose.
public class AnimatorInputScript : Script {
   protected override void OnUpdate(float deltaTime) {
      Animator animator = Entity.Get<Animator>();
      animator.SetInput("Speed", 2.5f);
      animator.SetInput("IsCrouching", true);
      animator.SetInput("LookAt", new Vector3(1.0f, 2.0f, 3.0f));
      animator.SetInput("Aim", Quaternion.CreateFromAxisAngle(Vector3.UnitX, 0.25f));
      animator.FireTrigger("Jump");
      animator.SetTarget("Hand", Entity.FindByName("Lamp"));
      animator.SetTargetTransform("Grip", new Vector3(4.0f, 5.0f, 6.0f), Quaternion.Identity);
      animator.SetTargetTransform("Dropped", Vector3.One, Quaternion.Identity);
      animator.ClearTargetTransform("Dropped");
      animator.TryGetInput("Speed", out float speed);
      animator.TryGetInput("IsCrouching", out float crouching);
      animator.TryGetInput("LookAt", out Vector3 lookAt);
      bool hasMissing = animator.TryGetInput("Missing", out float _);
      Log.Info($"Animator speed={Format.Number(speed)} crouching={Format.Number(crouching)} lookAt={Format.Vector(lookAt)} missing={hasMissing}");
      Log.Info($"Animator curves grip={Format.Number(animator.GetCurve("RightHandGrip"))} missing={Format.Number(animator.GetCurve("Missing"))}");
   }
}

}
