using System;
using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// The game's input actions, by name, as the project's settings define them ("Move", "Jump"; see
// docs/Input.md). The same queries as the engine's InputMap, as of the frame scripts are running
// in:
//
//  - IsDown: held now. IsPressed: went down this frame. IsReleased: went up this frame. A key
//    tapped within one frame is down for that frame and released in the next, so no tap is missed.
//    Read presses and releases in OnUpdate: a frame may run no OnFixedUpdate, or several, which
//    would miss them or see them twice (see "Fixed steps" in docs/Scripting.md).
//  - GetAxis: a value from -1 to 1 (0 or 1 for a button). GetAxis2D: a vector no longer than 1,
//    such as a stick's direction. Delta actions (such as "Look") give this frame's amount.
//
// An action the project does not define reads as nothing (not down, zero), and the engine logs a
// warning the first time it is asked about it. Names are passed to the engine without allocating,
// so these are fine to call every frame.
public static class Input {
   public static unsafe bool IsDown(string action) => Query(action, Bootstrap.Native.IsActionDown);

   public static unsafe bool IsPressed(string action) => Query(action, Bootstrap.Native.IsActionPressed);

   public static unsafe bool IsReleased(string action) => Query(action, Bootstrap.Native.IsActionReleased);


   public static unsafe float GetAxis(string action) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(action, buffer);
      fixed (byte* name = utf8) {
         return Bootstrap.Native.GetActionAxis(ScriptRuntime.RequireContext(), name, utf8.Length);
      }
   }


   public static unsafe Vector2 GetAxis2D(string action) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(action, buffer);
      Vector2 value = Vector2.Zero;
      fixed (byte* name = utf8) {
         Bootstrap.Native.GetActionAxis2D(ScriptRuntime.RequireContext(), name, utf8.Length, &value);
      }
      return value;
   }


   private static unsafe bool Query(string action, delegate* unmanaged<void*, byte*, int, int> query) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(action, buffer);
      fixed (byte* name = utf8) {
         return query(ScriptRuntime.RequireContext(), name, utf8.Length) != 0;
      }
   }
}

}
