using System;
using System.Diagnostics.CodeAnalysis;
using System.Numerics;
using System.Text;

using Pikzel.Interop;

namespace Pikzel {

// A handle to an entity in the scene that is playing.
//
// An Entity is a small value: a 64-bit handle, made of the engine's entity handle (its slot and
// the slot's version) and the play session it was made in. It refers to the entity without
// keeping it alive, so a script can hold one in a field for as long as it likes. If the entity
// is destroyed, or play stops and starts again, the handle goes stale: IsValid is false, and
// the engine ignores any call made with it (logging it, once), returning defaults. A stale
// handle never reaches another entity, even one that has taken the same slot.
//
// Transforms
// ----------
// Translation, Rotation and Scale are the entity's own Transform, relative to its parent (or to
// the scene, for a root). The World ones are relative to the scene, worked out when read from
// the entity's and its ancestors' transforms (and set by working out the local transform that
// gives them). Units are metres. The scene is right-handed, with +Y up; a camera, or a
// character, looks down its -Z axis.
//
// Rotations are System.Numerics quaternions, whose X, Y, Z, W are the engine's x, y, z, w, W
// being the scalar part. Scale applies first, then rotation, then translation. Combining two
// rotations follows System.Numerics: Quaternion.Concatenate(first, second) is the rotation first,
// then second, as the engine's rtm::quat_mul(first, second) is; written with *, that is
// second * first.
//
// Every property reads or writes the engine's scene at once, so reading the same property twice
// in a frame asks the engine twice. Keep a value in a local while working with it.
//
// Hierarchy
// ---------
// Parent is the entity's parent, or Null for a root. SetParent moves the entity, and everything
// below it, under another entity (or to the root, with Entity.Null), as the last child: by default
// it stays where it is in the world, its local transform worked out again for the new parent, as
// when an item is picked up and should not jump; with keepWorldTransform false, it keeps its
// local transform, and so moves with the new parent, as when the item is then placed in a hand by
// setting Translation and Rotation. GetChildren lists the children, in order, in a new array.
//
// Scripts
// -------
// GetScript<T>() finds the script running on another entity, to call it: a coin telling the game
// it was collected, say. T is the script's class, a base class of it, or an interface it
// implements. The instances are kept on the managed side, so this is a dictionary lookup, plus one
// call to the engine to check that the entity is still alive.
//
// Hold the Entity, not the script: look the script up when it is needed. Hot reload replaces
// every script instance with a new one of the rebuilt class, and does not carry a field holding a
// script over: it is null afterwards. An Entity stays the same across a reload.
//
// Physics
// -------
// An entity's body, character controller and joints are reached through it (RigidBody,
// CharacterController, HingeJoint and the rest; see Physics/EntityPhysics.cs).
public readonly partial struct Entity : IEquatable<Entity> {
   // No entity.
   public static readonly Entity Null = default;

   internal Entity(ulong handle) {
      Handle = handle;
   }

   // The raw handle, for logging and comparing. Zero for Null.
   public ulong Handle { get; }

   public bool IsNull => Handle == 0;

   // Whether the entity is still in the scene, and the handle from this play.
   public unsafe bool IsValid => Handle != 0 && Bootstrap.Native.IsEntityValid(ScriptRuntime.RequireContext(), Handle) != 0;

   // The entity's Name component, or an empty string if it has none or the handle is stale.
   public unsafe string Name {
      get {
         byte* name = null;
         int length = 0;
         if (Handle == 0 || Bootstrap.Native.GetEntityName(ScriptRuntime.RequireContext(), Handle, &name, &length) == 0) {
            return string.Empty;
         }
         return Bootstrap.StringFromNative(name, length);
      }
   }

   // The first entity named name, or Null if there is none. This searches every named entity, so
   // find what a script needs once, in OnCreate, and keep it.
   public static unsafe Entity FindByName(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         return new Entity(Bootstrap.Native.FindEntityByName(ScriptRuntime.RequireContext(), text, utf8.Length));
      }
   }

   // Destroys the entity, and everything below it in the hierarchy, at the end of the current
   // batch: once every script has had its OnUpdate this frame, or every physics event handler has
   // run. Until then it is whole, so scripts and events later in the same batch still find it.
   // Its own script's OnDestroy follows next frame, when the entity has gone.
   public unsafe void Destroy() {
      if (Handle != 0) {
         Bootstrap.Native.DestroyEntity(ScriptRuntime.RequireContext(), Handle);
      }
   }

   // The script running on the entity, if it is a T: null if the entity has no script, a script
   // of another class, one disabled by an exception, or if the entity has been destroyed (a script
   // whose entity is destroyed this frame gets its OnDestroy next frame, but is not found
   // meanwhile). A script created this frame is found once its instance exists: in OnCreate,
   // scripts created later in the same frame are not there yet, so look others up when they are
   // first needed rather than in OnCreate.
   public T? GetScript<T>() where T : class {
      return ScriptRuntime.FindScript(Handle) is T script && IsValid ? script : null;
   }

   public bool TryGetScript<T>([NotNullWhen(true)] out T? script) where T : class {
      script = GetScript<T>();
      return script != null;
   }

   public bool HasScript<T>() where T : class => GetScript<T>() != null;

   // The entity's parent, or Null if it is a root (or the handle is stale).
   public unsafe Entity Parent => Handle == 0 ? Null : new Entity(Bootstrap.Native.GetParent(ScriptRuntime.RequireContext(), Handle));

   // Makes the entity the last child of parent, or a root if parent is Null. Moving an entity
   // under itself, or under one of its own children, is refused, and logged.
   public unsafe void SetParent(Entity parent, bool keepWorldTransform = true) {
      if (Handle != 0) {
         Bootstrap.Native.SetParent(ScriptRuntime.RequireContext(), Handle, parent.Handle, keepWorldTransform ? 1 : 0);
      }
   }

   // The entity's children, in order. Empty for an entity with none, or a stale handle.
   public unsafe Entity[] GetChildren() {
      if (Handle == 0) {
         return [];
      }
      // Most entities have few children: ask with room for some, and again with room for all if
      // there are more. An Entity is exactly its handle, so the engine writes into the array.
      Span<Entity> some = stackalloc Entity[16];
      int count;
      fixed (Entity* children = some) {
         count = Bootstrap.Native.GetChildren(ScriptRuntime.RequireContext(), Handle, (ulong*)children, some.Length);
      }
      if (count <= some.Length) {
         return some[..count].ToArray();
      }
      var all = new Entity[count];
      fixed (Entity* children = all) {
         count = Bootstrap.Native.GetChildren(ScriptRuntime.RequireContext(), Handle, (ulong*)children, all.Length);
      }
      return count == all.Length ? all : all[..Math.Min(count, all.Length)];
   }

   // The first child named name, or Null. Only the entity's own children are searched.
   public Entity FindChild(string name) {
      foreach (Entity child in GetChildren()) {
         if (child.Name == name) {
            return child;
         }
      }
      return Null;
   }

   public Vector3 Translation {
      get => GetTransform(ScriptSpace.Local).Translation;
      set {
         if (BeginChange(ScriptSpace.Local, out TransformData transform)) {
            transform.Translation = value;
            EndChange(ScriptSpace.Local, transform);
         }
      }
   }

   public Quaternion Rotation {
      get => GetTransform(ScriptSpace.Local).Rotation;
      set {
         if (BeginChange(ScriptSpace.Local, out TransformData transform)) {
            transform.Rotation = value;
            EndChange(ScriptSpace.Local, transform);
         }
      }
   }

   public Vector3 Scale {
      get => GetTransform(ScriptSpace.Local).Scale;
      set {
         if (BeginChange(ScriptSpace.Local, out TransformData transform)) {
            transform.Scale = value;
            EndChange(ScriptSpace.Local, transform);
         }
      }
   }

   public Vector3 WorldTranslation {
      get => GetTransform(ScriptSpace.World).Translation;
      set {
         if (BeginChange(ScriptSpace.World, out TransformData transform)) {
            transform.Translation = value;
            EndChange(ScriptSpace.World, transform);
         }
      }
   }

   public Quaternion WorldRotation {
      get => GetTransform(ScriptSpace.World).Rotation;
      set {
         if (BeginChange(ScriptSpace.World, out TransformData transform)) {
            transform.Rotation = value;
            EndChange(ScriptSpace.World, transform);
         }
      }
   }

   // The world transform has no shear, so its scale is always along the entity's own axes (see
   // CombineTransforms in Scene/Components/Transform.h).
   public Vector3 WorldScale {
      get => GetTransform(ScriptSpace.World).Scale;
      set {
         if (BeginChange(ScriptSpace.World, out TransformData transform)) {
            transform.Scale = value;
            EndChange(ScriptSpace.World, transform);
         }
      }
   }

   public bool Equals(Entity other) => Handle == other.Handle;

   public override bool Equals(object? other) => other is Entity entity && Equals(entity);

   public override int GetHashCode() => Handle.GetHashCode();

   public override string ToString() => IsNull ? "Entity(null)" : $"Entity({Handle:x16})";

   public static bool operator ==(Entity left, Entity right) => left.Equals(right);

   public static bool operator !=(Entity left, Entity right) => !left.Equals(right);


   // The identity, if the handle is stale.
   private unsafe TransformData GetTransform(ScriptSpace space) {
      TransformData transform = TransformData.Identity;
      if (Handle != 0) {
         Bootstrap.Native.GetTransform(ScriptRuntime.RequireContext(), Handle, space, &transform);
      }
      return transform;
   }


   // A property is set by reading the whole transform, changing one part and writing it back, as
   // the engine takes a transform whole. Nothing is written if the handle is stale.
   private unsafe bool BeginChange(ScriptSpace space, out TransformData transform) {
      transform = TransformData.Identity;
      if (Handle == 0) {
         return false;
      }
      fixed (TransformData* data = &transform) {
         return Bootstrap.Native.GetTransform(ScriptRuntime.RequireContext(), Handle, space, data) != 0;
      }
   }


   private unsafe void EndChange(ScriptSpace space, TransformData transform) {
      Bootstrap.Native.SetTransform(ScriptRuntime.RequireContext(), Handle, space, &transform);
   }
}

}
