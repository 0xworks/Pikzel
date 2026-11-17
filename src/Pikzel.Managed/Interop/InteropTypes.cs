using System.Numerics;
using System.Runtime.InteropServices;

// The managed half of the native/managed boundary. Each type here has an exact twin in
// src/Pikzel/Scripting/ScriptInterop.h, and the two must describe the same memory: same fields, in
// the same order, of the same sizes. Bootstrap.Initialize checks the native layout against this
// one and refuses to start if they differ.
//
// Every field is a blittable type (integers, floats, enums with an int underlying type, pointers,
// and structs of those), so the runtime passes them as they are, with no marshalling.
namespace Pikzel.Interop {

// What a managed entry point reports back to the engine. Matches Pikzel::ScriptResult.
internal enum ScriptResult : int {
   Success = 0,
   Exception = 1,
   LayoutMismatch = 2,
}

// Matches Pikzel::ScriptSpace.
internal enum ScriptSpace : int {
   Local = 0,
   World = 1,
}

// An entity's transform. Matches Pikzel::ScriptTransform, whose Vector3 and Quaternion are
// System.Numerics' own layouts: packed floats, X, Y, Z (and W).
[StructLayout(LayoutKind.Sequential)]
internal struct TransformData {
   public Vector3 Translation;
   public Quaternion Rotation;
   public Vector3 Scale;

   public static readonly TransformData Identity = new() { Translation = Vector3.Zero, Rotation = Quaternion.Identity, Scale = Vector3.One };
}

// Matches Pikzel::ScriptCreate.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ScriptCreate {
   public ulong Entity;
   public byte* ClassName;
   public int ClassNameLength;
   public int Reserved;
}

// Matches Pikzel::ScriptUpdate. Context is the engine's ScriptContext, which managed code only
// hands back to it.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ScriptUpdate {
   public void* Context;
   public ulong* Destroyed;
   public ScriptCreate* Created;
   public ulong* Updated;
   public int DestroyedCount;
   public int CreatedCount;
   public int UpdatedCount;
   public float DeltaTime;
   public float ElapsedTime;
   public int Reserved;
}

// The engine functions managed code can call. Matches Pikzel::NativeApi.
//
// delegate* unmanaged<...> is a C# function pointer to native code. The compiler checks every
// call against its signature, and the call is a plain indirect call: no delegate object, no
// marshalling stub, no lookup by name.
//
// Entities are script handles (see Pikzel.Entity). Functions returning int return 1 for success
// (or true) and 0 for failure (or false).
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeApi {
   public delegate* unmanaged<LogLevel, byte*, int, void> Log;
   public delegate* unmanaged<int, int, int> Multiply;

   public delegate* unmanaged<void*, ulong, int> IsEntityValid;
   public delegate* unmanaged<void*, ulong, byte**, int*, int> GetEntityName;
   public delegate* unmanaged<void*, byte*, int, ulong> FindEntityByName;

   public delegate* unmanaged<void*, ulong, ScriptSpace, TransformData*, int> GetTransform;
   public delegate* unmanaged<void*, ulong, ScriptSpace, TransformData*, int> SetTransform;

   public delegate* unmanaged<void*, byte*, int, int> IsActionDown;
   public delegate* unmanaged<void*, byte*, int, int> IsActionPressed;
   public delegate* unmanaged<void*, byte*, int, int> IsActionReleased;
   public delegate* unmanaged<void*, byte*, int, float> GetActionAxis;
   public delegate* unmanaged<void*, byte*, int, Vector2*, void> GetActionAxis2D;
}

// The managed functions the engine can call, filled in by Bootstrap.Initialize. Matches
// Pikzel::ManagedApi.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ManagedApi {
   public delegate* unmanaged<ScriptResult> Shutdown;

   public delegate* unmanaged<int, int, int*, ScriptResult> Add;
   public delegate* unmanaged<int, int, int*, ScriptResult> MultiplyThroughNative;
   public delegate* unmanaged<LogLevel, byte*, int, ScriptResult> Log;
   public delegate* unmanaged<byte*, int, ScriptResult> ThrowException;

   public delegate* unmanaged<byte*, int, ScriptResult> LoadGameAssembly;
   public delegate* unmanaged<void*, delegate* unmanaged<void*, byte*, int, void>, ScriptResult> GetScriptClasses;
   public delegate* unmanaged<ScriptUpdate*, ScriptResult> UpdateScripts;
}

// The size of each shared type, and the offsets most likely to differ. Matches
// Pikzel::InteropLayout. Initialize compares the engine's with Expected.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct InteropLayout : System.IEquatable<InteropLayout> {
   public int NativeApiSize;
   public int ManagedApiSize;
   public int Vector2Size;
   public int Vector3Size;
   public int QuaternionSize;
   public int TransformSize;
   public int TransformRotationOffset;
   public int TransformScaleOffset;
   public int CreateSize;
   public int UpdateSize;
   public int UpdateDeltaTimeOffset;

   public static InteropLayout Expected {
      get {
         TransformData transform = default;
         ScriptUpdate update = default;
         return new InteropLayout {
            NativeApiSize = sizeof(NativeApi),
            ManagedApiSize = sizeof(ManagedApi),
            Vector2Size = sizeof(Vector2),
            Vector3Size = sizeof(Vector3),
            QuaternionSize = sizeof(Quaternion),
            TransformSize = sizeof(TransformData),
            TransformRotationOffset = (int)((byte*)&transform.Rotation - (byte*)&transform),
            TransformScaleOffset = (int)((byte*)&transform.Scale - (byte*)&transform),
            CreateSize = sizeof(ScriptCreate),
            UpdateSize = sizeof(ScriptUpdate),
            UpdateDeltaTimeOffset = (int)((byte*)&update.DeltaTime - (byte*)&update),
         };
      }
   }

   // System.Numerics' math types are what the engine's ScriptVector2, ScriptVector3 and
   // ScriptQuaternion copy: packed floats in X, Y, Z, W order. Their sizes are checked against the
   // engine's; this checks the order of their fields, which sizes cannot show.
   public static bool AreMathTypesPacked() {
      Vector3 vector = default;
      Quaternion quaternion = default;
      byte* v = (byte*)&vector;
      byte* q = (byte*)&quaternion;
      return (byte*)&vector.X - v == 0 && (byte*)&vector.Y - v == 4 && (byte*)&vector.Z - v == 8
         && (byte*)&quaternion.X - q == 0 && (byte*)&quaternion.Y - q == 4 && (byte*)&quaternion.Z - q == 8 && (byte*)&quaternion.W - q == 12;
   }

   public bool Equals(InteropLayout other) {
      return NativeApiSize == other.NativeApiSize && ManagedApiSize == other.ManagedApiSize && Vector2Size == other.Vector2Size
         && Vector3Size == other.Vector3Size && QuaternionSize == other.QuaternionSize && TransformSize == other.TransformSize
         && TransformRotationOffset == other.TransformRotationOffset && TransformScaleOffset == other.TransformScaleOffset
         && CreateSize == other.CreateSize && UpdateSize == other.UpdateSize && UpdateDeltaTimeOffset == other.UpdateDeltaTimeOffset;
   }

   public override bool Equals(object? other) => other is InteropLayout layout && Equals(layout);

   public override int GetHashCode() => System.HashCode.Combine(NativeApiSize, ManagedApiSize, TransformSize, CreateSize, UpdateSize);
}

}
