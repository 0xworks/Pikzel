using System;
using System.Runtime.InteropServices;

namespace Pikzel.Interop {

// Boundary checks: one small entry point for each kind of call across the boundary, used by the
// engine's tests (tests/Scripting) and as examples of the pattern every entry point follows.
internal static unsafe class Diagnostics {
   // Native -> managed, with a result returned through a pointer.
   [UnmanagedCallersOnly]
   internal static ScriptResult Add(int a, int b, int* result) {
      try {
         *result = a + b;
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(Add), exception);
      }
   }


   // Native -> managed -> native: the result comes from the engine's Multiply.
   [UnmanagedCallersOnly]
   internal static ScriptResult MultiplyThroughNative(int a, int b, int* result) {
      try {
         *result = Bootstrap.Native.Multiply(a, b);
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(MultiplyThroughNative), exception);
      }
   }


   // A string in each direction: from the engine, then back to it through Pikzel.Log.
   [UnmanagedCallersOnly]
   internal static ScriptResult Log(LogLevel level, byte* message, int length) {
      try {
         Pikzel.Log.Write(level, Bootstrap.StringFromNative(message, length));
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(Log), exception);
      }
   }


   // An exception that must be caught here and reported, not crash the engine.
   [UnmanagedCallersOnly]
   internal static ScriptResult ThrowException(byte* message, int length) {
      try {
         throw new InvalidOperationException(Bootstrap.StringFromNative(message, length));
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(ThrowException), exception);
      }
   }
}

}
