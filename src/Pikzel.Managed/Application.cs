using Pikzel.Interop;

namespace Pikzel {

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
}

}
