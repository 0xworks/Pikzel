using System.Runtime.InteropServices;

namespace Pikzel {

// A color with alpha, as four floats from 0 to 1 (Pikzel::ScriptColor in the engine). The values
// are linear, as the renderer works in, not the sRGB values a color picker shows: a mid grey is
// about 0.2, not 0.5.
//
// It is passed to the engine as it is, so its fields are laid out as ScriptColor's: R, G, B, A,
// packed.
[StructLayout(LayoutKind.Sequential)]
public struct Color {
   public float R;
   public float G;
   public float B;
   public float A;

   public Color(float r, float g, float b, float a = 1.0f) {
      R = r;
      G = g;
      B = b;
      A = a;
   }

   public static Color White => new(1.0f, 1.0f, 1.0f);
   public static Color Black => new(0.0f, 0.0f, 0.0f);
   public static Color Grey => new(0.2f, 0.2f, 0.2f);
   public static Color Red => new(1.0f, 0.0f, 0.0f);
   public static Color Green => new(0.0f, 1.0f, 0.0f);
   public static Color Blue => new(0.0f, 0.0f, 1.0f);
   public static Color Yellow => new(1.0f, 1.0f, 0.0f);
   public static Color Cyan => new(0.0f, 1.0f, 1.0f);
   public static Color Magenta => new(1.0f, 0.0f, 1.0f);

   // The same color with another alpha.
   public Color WithAlpha(float alpha) => new(R, G, B, alpha);

   public override string ToString() => $"({R}, {G}, {B}, {A})";
}

}
