using System;
using System.Text;

namespace Pikzel.Interop {

// A .NET string as UTF-8, for passing to the engine as a pointer and a length (see "Strings" in
// docs/Scripting.md), without allocating for the short strings scripts pass every frame, such as
// action names: those are encoded into a buffer on the stack.
//
//    Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
//    ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
//    fixed (byte* text = utf8) { ... text, utf8.Length ... }
internal static class NativeText {
   public const int StackBufferSize = 256;

   // Encodes text into buffer if it fits, or into a new array if it does not.
   public static ReadOnlySpan<byte> Encode(string text, Span<byte> buffer) {
      ArgumentNullException.ThrowIfNull(text);
      if (Encoding.UTF8.GetMaxByteCount(text.Length) > buffer.Length) {
         return Encoding.UTF8.GetBytes(text);
      }
      int length = Encoding.UTF8.GetBytes(text, buffer);
      return buffer[..length];
   }
}

}
