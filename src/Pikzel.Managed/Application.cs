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
}

}
