using System.Runtime.InteropServices;

// The managed half of the native/managed boundary. Each type here has an exact twin in
// src/Pikzel/Scripting/ScriptInterop.h, and the two must describe the same memory: same fields, in
// the same order, of the same sizes. Bootstrap.Initialize checks the table sizes against the
// native ones and refuses to start if they differ.
//
// Every field is a blittable type (integers, enums with an int underlying type, pointers), so
// the runtime passes them as they are, with no marshalling.
namespace Pikzel.Interop {

// What a managed entry point reports back to the engine. Matches Pikzel::ScriptResult.
internal enum ScriptResult : int {
   Success = 0,
   Exception = 1,
   LayoutMismatch = 2,
}

// The engine functions managed code can call. Matches Pikzel::NativeApi.
//
// delegate* unmanaged<...> is a C# function pointer to native code. The compiler checks every
// call against its signature, and the call is a plain indirect call: no delegate object, no
// marshalling stub, no lookup by name.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeApi {
   public delegate* unmanaged<LogLevel, byte*, int, void> Log;
   public delegate* unmanaged<int, int, int> Multiply;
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
}

}
