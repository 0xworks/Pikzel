namespace Pikzel {

// The game's clock, as of the frame scripts are running in.
public static class Time {
   // How far the clock advanced this frame, in seconds: the same as OnUpdate's deltaTime. The
   // engine limits it (to a tenth of a second), so a long frame does not throw the game far ahead.
   public static float DeltaTime { get; internal set; }

   // How far the clock has advanced since play started, in seconds. Pausing stops it.
   public static float ElapsedTime { get; internal set; }
}

}
