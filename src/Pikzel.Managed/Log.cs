using System;
using System.Text;

using Pikzel.Interop;

namespace Pikzel {

// The severity of a logged message. Matches Pikzel::ScriptLogLevel.
public enum LogLevel : int {
   Info = 0,
   Warning = 1,
   Error = 2,
}

// Logging from C#, to the engine's application logger: messages appear with the engine's own
// output, and in the editor's console.
public static class Log {
   public static void Info(string message) => Write(LogLevel.Info, message);

   public static void Warn(string message) => Write(LogLevel.Warning, message);

   public static void Error(string message) => Write(LogLevel.Error, message);


   public static unsafe void Write(LogLevel level, string message) {
      if (!Bootstrap.IsInitialized) {
         // Only reachable from code running outside the engine, such as before the host has
         // initialised this assembly. The message is still worth seeing.
         Console.Error.WriteLine($"[{level}] {message}");
         return;
      }

      // .NET strings are UTF-16; the engine takes UTF-8. The bytes are pinned (fixed) for the
      // call, so the garbage collector cannot move them while the engine reads them. The engine
      // copies what it needs before returning.
      byte[] utf8 = Encoding.UTF8.GetBytes(message);
      fixed (byte* text = utf8) {
         Bootstrap.Native.Log(level, text, utf8.Length);
      }
   }
}

}
