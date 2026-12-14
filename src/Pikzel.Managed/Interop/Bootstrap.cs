using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

// Calls across the boundary pass only blittable types, as they are (see InteropTypes.cs). This
// makes the runtime hold to that: it never inserts marshalling into a call through a function
// pointer, so a call cannot quietly convert or copy its arguments.
[assembly: DisableRuntimeMarshalling]

namespace Pikzel.Interop {

// Where the engine and this assembly meet.
//
// The native ScriptHost fetches one method through hostfxr, by name: Initialize. Everything else
// is exchanged as tables of function pointers (see InteropTypes.cs): the engine passes its table
// in, and Initialize fills in this assembly's. From then on, calls in both directions are typed
// function pointer calls.
internal static unsafe class Bootstrap {
   // The engine's functions, copied from the table Initialize was given. The managed API (Log,
   // Entity, Input and the rest) is static, with no engine object to reach the engine
   // through, so the table is kept here. It is only set and cleared by Initialize and Shutdown,
   // on the main thread.
   internal static NativeApi Native;

   internal static bool IsInitialized => Native.Log != null;

   // [UnmanagedCallersOnly] makes a static method callable directly from native code through a
   // function pointer. The runtime generates a native entry stub for it, which switches the
   // thread into managed mode (attaching it to the runtime if needed). Its parameters and return
   // must be blittable, and an exception must not escape it: there is no managed caller to catch
   // it, so it would terminate the process. Every entry point therefore catches everything.
   [UnmanagedCallersOnly]
   internal static ScriptResult Initialize(InteropLayout* layout, NativeApi* nativeApi, ManagedApi* managedApi) {
      // Checked before the tables are touched: if the layouts differ, reading or writing them
      // would read or write the wrong memory. Nothing can be logged yet, so the engine reports it.
      // Entity must be exactly its 64-bit handle, as queries write handles straight into spans of
      // entities (see Physics.OverlapSphere).
      if (!layout->Equals(InteropLayout.Expected) || !InteropLayout.AreMathTypesPacked() || sizeof(Entity) != sizeof(ulong) || sizeof(JointTransform) != sizeof(TransformData)) {
         return ScriptResult.LayoutMismatch;
      }

      try {
         Native = *nativeApi;
         *managedApi = new ManagedApi {
            Shutdown = &Shutdown,
            Add = &Diagnostics.Add,
            MultiplyThroughNative = &Diagnostics.MultiplyThroughNative,
            Log = &Diagnostics.Log,
            ThrowException = &Diagnostics.ThrowException,
            LoadGameAssembly = &ScriptRuntime.LoadGameAssembly,
            GetScriptClasses = &ScriptRuntime.GetScriptClasses,
            UpdateScripts = &ScriptRuntime.UpdateScripts,
            DeliverEvents = &ScriptRuntime.DeliverEvents,
            GetScriptFields = &ScriptRuntime.GetScriptFields,
            SetScriptField = &ScriptRuntime.SetScriptField,
            GetComponentTable = &ComponentAccess.GetComponentTable,
            SetSaveDirectory = &SaveData.SetDirectory,
         };
         return ScriptResult.Success;
      } catch (Exception exception) {
         return ReportException(nameof(Initialize), exception);
      }
   }


   [UnmanagedCallersOnly]
   internal static ScriptResult Shutdown() {
      try {
         // Instances are dropped without OnDestroy: the engine has no scene to give them now. The
         // script system destroys them properly before the host goes.
         ScriptRuntime.Release();
         SaveData.Release();
         Native = default;
         return ScriptResult.Success;
      } catch (Exception exception) {
         return ReportException(nameof(Shutdown), exception);
      }
   }


   // Logs an exception caught at the boundary, and returns the result that tells the engine
   // the call failed.
   internal static ScriptResult ReportException(string entryPoint, Exception exception) {
      try {
         Log.Error($"Unhandled exception in {entryPoint}: {exception}");
      } catch {
         // Logging failed too. There is nowhere left to report it, and nothing may escape.
      }
      return ScriptResult.Exception;
   }


   // A UTF-8 string from the engine: a pointer to its first byte and its length in bytes.
   internal static string StringFromNative(byte* text, int length) {
      if (length < 0 || (text == null && length > 0)) {
         throw new ArgumentException($"Invalid string from the engine (length {length})");
      }
      return Encoding.UTF8.GetString(text, length);
   }
}

}
