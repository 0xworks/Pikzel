using System;
using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// Which point of the screen an element is placed from, and the same point of the element: a
// TopRight element with an offset of (-40, 40) has its top right corner 40 units in from the
// screen's top right corner. See Ui.
public enum Anchor {
   TopLeft,
   Top,
   TopRight,
   Left,
   Center,
   Right,
   BottomLeft,
   Bottom,
   BottomRight,
}

// How the lines of a block of text are placed within its widest.
public enum TextAlign {
   Left,
   Center,
   Right,
}

// How text is drawn: its font, size and colour, how it wraps and aligns, and an outline, which
// keeps it readable over a busy scene. A style is a value, typically kept in a static field and
// passed to every Ui.Text that should look alike:
//
//    static readonly TextStyle Timer = new() { Size = 56.0f, OutlineWidth = 0.08f };
//
// new TextStyle() has the defaults below; default(TextStyle) has none of them (no size, no
// colour), so draws nothing.
public struct TextStyle {
   // Font.Null for the engine's own font.
   public Font Font;
   // The font's em, in the UI's units.
   public float Size = 32.0f;
   public Color Color = Color.White;
   public TextAlign Align = TextAlign.Left;
   // Lines longer than this, in units, wrap at their last space that fits. 0 for no wrapping.
   public float MaxWidth = 0.0f;
   // How far the outline reaches beyond the glyphs, in ems: 0.05 is a thin outline, 0.1 a bold
   // one. 0 for none. No wider than the font's distance field reaches (an eighth of an em, for
   // the fonts the engine compiles).
   public float OutlineWidth = 0.0f;
   public Color OutlineColor = Color.Black;

   public TextStyle() {
   }
}

// The game's user interface: text, images and rectangles drawn on the screen (see
// docs/RuntimeUI.md).
//
// It is immediate mode. Nothing is created and kept: each frame, a script calls Text, Image and
// Rect for whatever should be on screen now, typically in OnLateUpdate, after everything has
// moved. Whatever is not drawn this frame is not shown. A timer is one line:
//
//    protected override void OnLateUpdate(float deltaTime) {
//       Ui.Text($"{_elapsed:0.00}", Anchor.TopRight, new Vector2(-40.0f, 40.0f), Timer);
//    }
//
// Units: the screen is 1080 units tall, however many pixels it has, and as wide as its shape makes
// it (ScreenSize), so a HUD laid out for 1920 x 1080 looks the same at any resolution. Offsets are
// +x right and +y down.
//
// While the game is paused scripts do not run, so the last frame's UI stays on screen. Text and
// images whose font or texture is still loading are not drawn until it has loaded.
public static class Ui {
   // The screen's size in units: 1080 tall, and as wide as its aspect ratio makes it.
   public static unsafe Vector2 ScreenSize {
      get {
         Vector2 size = default;
         Bootstrap.Native.GetUiScreenSize(ScriptRuntime.RequireContext(), &size);
         return size;
      }
   }

   // text, in the default style but for its size and colour, with the text block's anchor point
   // offset from the screen's.
   public static void Text(string text, Anchor anchor = Anchor.TopLeft, Vector2 offset = default, float size = 32.0f, Color? color = null, Font font = default) {
      Text(text, anchor, offset, new TextStyle { Font = font, Size = size, Color = color ?? Color.White });
   }

   // text, in style.
   public static unsafe void Text(string text, Anchor anchor, Vector2 offset, in TextStyle style) {
      UiTextData data = ToData(style, anchor, offset);
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(text, buffer);
      fixed (byte* bytes = utf8) {
         Bootstrap.Native.DrawUiText(ScriptRuntime.RequireContext(), bytes, utf8.Length, &data);
      }
   }

   // The size text would take in style, in units, without drawing it: for fitting a panel behind
   // it. Zero until the font has loaded.
   public static unsafe Vector2 MeasureText(string text, in TextStyle style) {
      UiTextData data = ToData(style, Anchor.TopLeft, Vector2.Zero);
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(text, buffer);
      Vector2 size = default;
      fixed (byte* bytes = utf8) {
         Bootstrap.Native.MeasureUiText(ScriptRuntime.RequireContext(), bytes, utf8.Length, &data, &size);
      }
      return size;
   }

   // A solid rectangle, size units across: a panel behind text, a bar, a fade over the screen.
   public static unsafe void Rect(Anchor anchor, Vector2 offset, Vector2 size, Color color) {
      Bootstrap.Native.DrawUiRect(ScriptRuntime.RequireContext(), (int)anchor, &offset, &size, &color);
   }

   // A texture stretched over a rectangle size units across, multiplied by tint (white by
   // default, which leaves it as it is).
   public static unsafe void Image(Texture texture, Anchor anchor, Vector2 offset, Vector2 size, Color? tint = null) {
      AssetId id = texture.Id;
      Color color = tint ?? Color.White;
      Bootstrap.Native.DrawUiImage(ScriptRuntime.RequireContext(), &id, (int)anchor, &offset, &size, &color);
   }


   private static UiTextData ToData(in TextStyle style, Anchor anchor, Vector2 offset) {
      return new UiTextData {
         Font = style.Font.Id,
         Color = style.Color,
         OutlineColor = style.OutlineColor,
         Offset = offset,
         Size = style.Size,
         MaxWidth = style.MaxWidth,
         OutlineWidth = style.OutlineWidth,
         Anchor = (int)anchor,
         Align = (int)style.Align,
      };
   }
}

}
