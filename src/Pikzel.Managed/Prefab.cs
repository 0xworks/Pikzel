using System;
using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// A prefab asset: an entity hierarchy saved as a .pkprefab file, which a script can make copies
// of while the game plays (see Scene/Prefab.h, and "Prefabs" in docs/Scripting.md). A bullet, a
// pickup's prompt, an enemy wave:
//
//    public class Gun : Script {
//       public Prefab Bullet;
//
//       protected override void OnUpdate(float deltaTime) {
//          if (Input.IsPressed("Fire")) {
//             Entity bullet = Bullet.Instantiate(Entity.WorldTranslation, Entity.WorldRotation);
//             bullet.RigidBody.LinearVelocity = Vector3.Transform(-Vector3.UnitZ, Entity.WorldRotation) * 40.0f;
//          }
//       }
//    }
//
// A Prefab field is chosen in the editor, from the project's prefabs, and saved with the scene,
// as an Entity field is; it holds the prefab's asset id, so moving or renaming the file breaks
// nothing.
//
// Instantiate makes the copy at once, so the script can work with it straight away: set its
// velocity (which its body, built at the next physics step, starts with; see "Bodies made this
// frame" in Physics/PhysicsWorld.h), parent it, find its children. Scripts on the copy start next
// frame, with OnCreate, as any script added during play does. The first Instantiate of a prefab in
// a play loads it, and waits for it to load; later ones copy what was loaded.
public readonly struct Prefab : IEquatable<Prefab> {
   public static readonly Prefab Null = default;

   public Prefab(AssetId id) {
      Id = id;
   }

   public AssetId Id { get; }

   public bool IsNull => Id.IsNull;

   // A copy placed at position, turned by rotation, in world space, as a root of the scene, or a
   // child of parent. Its scale is the prefab's. Returns its root, or Entity.Null if the prefab
   // cannot be loaded, or names none (both logged).
   public unsafe Entity Instantiate(Vector3 position, Quaternion rotation, Entity parent = default) {
      AssetId id = Id;
      return new Entity(Bootstrap.Native.InstantiatePrefab(ScriptRuntime.RequireContext(), &id, parent.Handle, &position, &rotation));
   }

   // A copy under parent (or a root, for Entity.Null), placed relative to it as the prefab's root
   // is placed in the prefab: a prompt that floats above whatever it is added to, say.
   public unsafe Entity Instantiate(Entity parent) {
      AssetId id = Id;
      return new Entity(Bootstrap.Native.InstantiatePrefab(ScriptRuntime.RequireContext(), &id, parent.Handle, null, null));
   }

   public bool Equals(Prefab other) => Id == other.Id;

   public override bool Equals(object? other) => other is Prefab prefab && Equals(prefab);

   public override int GetHashCode() => Id.GetHashCode();

   public override string ToString() => IsNull ? "Prefab(null)" : $"Prefab({Id})";

   public static bool operator ==(Prefab left, Prefab right) => left.Equals(right);

   public static bool operator !=(Prefab left, Prefab right) => !left.Equals(right);
}

}
