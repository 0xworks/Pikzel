using Pikzel.Interop;

namespace Pikzel {

// How well the game is drawn, against how much of the GPU's time it takes. Low and Medium draw the
// scene smaller than the screen and enlarge it, with simpler shadows and smoothing; Low also leaves
// out ambient occlusion. The UI is sharp at each. The values must match RenderQuality in
// Renderer/RenderQuality.h.
public enum RenderQuality {
   Low,
   Medium,
   High,
}

// The program the game is running in.
public static class Application {
   // Ends the game once this frame is over, such as from a menu's Quit button. The rest of the
   // frame still runs, OnLateUpdate included, and scripts get their OnDestroy as the game ends.
   //
   // What ending means depends on where the game is playing: a player closes its window, PikzelRun
   // stops, and the editor stops playing and goes back to editing the scene, as its Stop button
   // does. Call it only from OnCreate, OnFixedUpdate, OnUpdate, OnLateUpdate, OnDestroy or an event
   // handler, as with the rest of the engine API.
   public static unsafe void Quit() {
      Bootstrap.Native.RequestQuit(ScriptRuntime.RequireContext());
   }

   // Whether the game fills the screen, rather than playing in a window, such as for a settings
   // menu's toggle. It starts as the project's window settings have it.
   //
   // A change is read back at once, and the window follows once this frame is over, as with Quit. In
   // the editor, which keeps its own window, a change has no effect. Use it only where the rest of
   // the engine API may be used.
   public static unsafe bool IsFullscreen {
      get {
         int isFullscreen = 0;
         Bootstrap.Native.GetFullscreen(ScriptRuntime.RequireContext(), &isFullscreen);
         return isFullscreen != 0;
      }
      set {
         Bootstrap.Native.SetFullscreen(ScriptRuntime.RequireContext(), value ? 1 : 0);
      }
   }

   // How well the game is drawn, such as for a settings menu. It starts as a guess from the kind of
   // GPU: Low on one built into the CPU, High on a graphics card. Save the player's choice
   // (SaveData), not the guess, so that the game still suits another computer.
   //
   // A change is read back at once, and lasts from scene to scene. In the editor, whose viewport has
   // settings of its own, a change has no effect. Use it only where the rest of the engine API may be
   // used.
   public static unsafe RenderQuality RenderQuality {
      get {
         int quality = (int)RenderQuality.High;
         Bootstrap.Native.GetRenderQuality(ScriptRuntime.RequireContext(), &quality);
         return (RenderQuality)quality;
      }
      set {
         Bootstrap.Native.SetRenderQuality(ScriptRuntime.RequireContext(), (int)value);
      }
   }
}

}
