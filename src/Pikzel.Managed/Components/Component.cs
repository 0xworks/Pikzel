using System;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;

using Pikzel.Interop;

namespace Pikzel {

// A component of an entity, as scripts see it: Animator, Light, Collider and the rest, each a
// struct generated from the engine's component registry (Generated/Components.g.cs), holding only
// the entity it belongs to. Get one from the entity:
//
//    if (Entity.TryGet(out Animator animator)) {
//       animator.Speed = 1.5f;
//    }
//
// Every property reads or writes the component in the scene at once, through the engine, so a
// component struct holds no copy that could go stale, and none that could dangle when the scene
// moves its storage. It is safe to keep in a field from OnCreate on. If the component is removed,
// or the entity destroyed, using it again is reported once and reads defaults, as for a stale
// Entity.
//
// The static members say, to the generic methods on Entity, which component a type is and how to
// make one; they are internal, so only the engine's generated components implement this.
public interface IComponent<TSelf> where TSelf : struct, IComponent<TSelf> {
   // The entity whose component this is.
   Entity Entity { get; }

   // The component's index in the generated table (see ComponentTable), which the engine resolved
   // to its own description of the component before any script ran.
   internal static abstract int ComponentIndex { get; }

   internal static abstract TSelf Create(Entity entity);
}

// An entity's components, by type.
public readonly partial struct Entity {
   // Whether the entity has a T. Asking is not a mistake, so a missing component is not reported,
   // as using one is.
   public bool Has<T>() where T : struct, IComponent<T> => ComponentAccess.Has(this, T.ComponentIndex);

   // The entity's T, without asking the engine whether it has one: a component that is not there
   // is reported when it is used, once, and reads defaults. For a component the entity may not
   // have, use TryGet.
   public T Get<T>() where T : struct, IComponent<T> => T.Create(this);

   // The entity's T, if it has one: one call to the engine to ask.
   public bool TryGet<T>(out T component) where T : struct, IComponent<T> {
      component = T.Create(this);
      return Has<T>();
   }

   // Adds a T to the entity, with its default settings, unless it has one already, and returns
   // it: whatever it had before is kept. A component every entity has (Transform) cannot be
   // added.
   public unsafe T Add<T>() where T : struct, IComponent<T> {
      if (Handle != 0) {
         Bootstrap.Native.AddComponent(ScriptRuntime.RequireContext(), Handle, T.ComponentIndex);
      }
      return T.Create(this);
   }

   // Removes the entity's T, and returns whether it had one. A component every entity has
   // (Transform) cannot be removed.
   public unsafe bool Remove<T>() where T : struct, IComponent<T> {
      return Handle != 0 && Bootstrap.Native.RemoveComponent(ScriptRuntime.RequireContext(), Handle, T.ComponentIndex) != 0;
   }
}

}

namespace Pikzel.Interop {

// The calls behind every generated component property: one get and one set for each kind of value
// a field can hold, each passing the component's and the field's index to the engine's generic
// function for that kind (see ScriptComponentApi.cpp). A stale entity, or one without the
// component, leaves the default given here, as a stale Entity's transform does.
internal static unsafe class ComponentAccess {
   public static bool Has(Entity entity, int component) => entity.Handle != 0 && Bootstrap.Native.HasComponent(ScriptRuntime.RequireContext(), entity.Handle, component) != 0;

   public static bool GetBool(Entity entity, int component, int field) {
      int value = 0;
      Bootstrap.Native.GetBoolField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return value != 0;
   }

   public static void SetBool(Entity entity, int component, int field, bool value) {
      Bootstrap.Native.SetBoolField(ScriptRuntime.RequireContext(), entity.Handle, component, field, value ? 1 : 0);
   }

   public static float GetFloat(Entity entity, int component, int field) {
      float value = 0.0f;
      Bootstrap.Native.GetFloatField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return value;
   }

   public static void SetFloat(Entity entity, int component, int field, float value) {
      Bootstrap.Native.SetFloatField(ScriptRuntime.RequireContext(), entity.Handle, component, field, value);
   }

   public static uint GetUint32(Entity entity, int component, int field) {
      uint value = 0;
      Bootstrap.Native.GetUint32Field(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return value;
   }

   public static void SetUint32(Entity entity, int component, int field, uint value) {
      Bootstrap.Native.SetUint32Field(ScriptRuntime.RequireContext(), entity.Handle, component, field, value);
   }

   public static Vector3 GetVector3(Entity entity, int component, int field) {
      Vector3 value = Vector3.Zero;
      Bootstrap.Native.GetVector3Field(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return value;
   }

   public static void SetVector3(Entity entity, int component, int field, Vector3 value) {
      Bootstrap.Native.SetVector3Field(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
   }

   public static Quaternion GetQuaternion(Entity entity, int component, int field) {
      Quaternion value = Quaternion.Identity;
      Bootstrap.Native.GetQuaternionField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return value;
   }

   public static void SetQuaternion(Entity entity, int component, int field, Quaternion value) {
      Bootstrap.Native.SetQuaternionField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
   }

   // An enum's value, which the generated property casts to and from its enum.
   public static long GetEnum(Entity entity, int component, int field) {
      long value = 0;
      Bootstrap.Native.GetEnumField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return value;
   }

   public static void SetEnum(Entity entity, int component, int field, long value) {
      Bootstrap.Native.SetEnumField(ScriptRuntime.RequireContext(), entity.Handle, component, field, value);
   }

   public static AssetId GetAsset(Entity entity, int component, int field) {
      AssetId value = AssetId.Null;
      Bootstrap.Native.GetAssetField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return value;
   }

   public static void SetAsset(Entity entity, int component, int field, AssetId value) {
      Bootstrap.Native.SetAssetField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
   }

   public static Entity GetEntity(Entity entity, int component, int field) {
      ulong value = 0;
      Bootstrap.Native.GetEntityField(ScriptRuntime.RequireContext(), entity.Handle, component, field, &value);
      return new Entity(value);
   }

   public static void SetEntity(Entity entity, int component, int field, Entity value) {
      Bootstrap.Native.SetEntityField(ScriptRuntime.RequireContext(), entity.Handle, component, field, value.Handle);
   }


   // Hands the engine the generated table of components, as JSON (see ScriptComponents.h).
   [UnmanagedCallersOnly]
   internal static ScriptResult GetComponentTable(void* receiver, delegate* unmanaged<void*, byte*, int, void> receive) {
      try {
         byte[] table = Encoding.UTF8.GetBytes(ComponentTable.Json);
         fixed (byte* text = table) {
            receive(receiver, text, table.Length);
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(GetComponentTable), exception);
      }
   }
}

}
