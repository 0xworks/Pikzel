using Pikzel.Interop;

namespace Pikzel {

// The game's clock, as of the frame scripts are running in.
public static class Time {
   // How far the clock advanced this frame, in seconds: the same as OnUpdate's deltaTime. It is
   // scaled by TimeScale. The engine limits it (to a tenth of a second), so a long frame does not
   // throw the game far ahead.
   public static float DeltaTime { get; private set; }

   // How far the clock advanced this frame before TimeScale, in seconds: for what should keep its
   // pace whatever the game's speed, such as a menu's animation.
   public static float UnscaledDeltaTime { get; private set; }

   // How far the clock has advanced since play started, in seconds, scaled by TimeScale. Pausing
   // stops it.
   public static float ElapsedTime { get; private set; }

   // The length of a fixed step, in seconds: the same as OnFixedUpdate's fixedDeltaTime. Set by
   // the project (fixedUpdateRate in its settings), and not scaled: a slower game takes fewer
   // steps, not shorter ones.
   public static float FixedDeltaTime { get; private set; }

   // How far the clock is into the next fixed step, from 0 to 1, once this frame's steps have
   // been taken. Something a script moves in OnFixedUpdate is drawn smoothly by placing it, in
   // OnUpdate, between where its last two steps put it, by this much:
   //
   //    Entity.Translation = Vector3.Lerp(_previousPosition, _position, Time.FixedStepFraction);
   public static float FixedStepFraction { get; private set; }

   // How fast the game runs: 1 at normal speed, 0.1 at a tenth of it, 2 at double. It scales
   // DeltaTime, ElapsedTime and how often fixed steps come, and so everything that moves by them:
   // scripts, animation and physics alike. 0 stops the game's time without pausing it: scripts
   // still update, with a DeltaTime of 0, so one can read input and set the scale back. Pausing
   // (in the editor) is separate, and stops scripts too.
   //
   // A new scale takes effect from the next frame, as this frame's times are already worked out;
   // reading it back in the same frame gives the new scale. Negative and non-finite scales are
   // refused, and logged. It goes back to 1 when play stops. Set it only from OnCreate,
   // OnFixedUpdate, OnUpdate, OnDestroy or an event handler, as with the rest of the engine API.
   public static unsafe float TimeScale {
      get => s_timeScale;
      set {
         if (Bootstrap.Native.SetTimeScale(ScriptRuntime.RequireContext(), value) != 0) {
            s_timeScale = value;
         }
      }
   }

   private static float s_timeScale = 1.0f;


   // The clock of the frame the engine is about to run scripts for.
   internal static unsafe void Set(ScriptUpdate* update) {
      DeltaTime = update->DeltaTime;
      UnscaledDeltaTime = update->UnscaledDeltaTime;
      ElapsedTime = update->ElapsedTime;
      FixedDeltaTime = update->FixedDeltaTime;
      FixedStepFraction = update->FixedStepFraction;
      s_timeScale = update->TimeScale;
   }
}

}
