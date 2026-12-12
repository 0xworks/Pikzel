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

// How a button is drawn: its label's style, its colours, and its padding. Like TextStyle, a
// value, typically kept in a static field. The colours are linear, as every Color is.
public struct ButtonStyle {
   // The label's style. Its alignment places the label within the button.
   public TextStyle Text = new() { Align = TextAlign.Center };
   public Color Background = new(0.02f, 0.02f, 0.03f, 0.8f);
   // While the pointer is over the button, or it has the focus.
   public Color HoveredBackground = new(0.08f, 0.08f, 0.1f, 0.9f);
   // While it is held down.
   public Color PressedBackground = new(0.2f, 0.2f, 0.25f, 0.95f);
   // The ring drawn around the focused button while the keys or a gamepad are in use, and its
   // width in units. A width of 0 draws none.
   public Color FocusColor = new(1.0f, 0.6f, 0.05f);
   public float FocusWidth = 4.0f;
   // Between the label and the button's edges, in units.
   public Vector2 Padding = new(32.0f, 14.0f);
   // The smallest the button is, in units, whatever its label.
   public Vector2 MinSize = Vector2.Zero;

   public ButtonStyle() {
   }
}

// A layout stack, from UiCanvas.Column or Row, ended when it is disposed: use it with using, so
// that it ends even if the code inside returns early.
public readonly ref struct LayoutScope {
   private readonly ulong _canvas;

   internal LayoutScope(ulong canvas) {
      _canvas = canvas;
   }

   public unsafe void Dispose() {
      Bootstrap.Native.EndUiLayout(ScriptRuntime.RequireContext(), _canvas);
   }
}

// An ID pushed with UiCanvas.PushId, popped when it is disposed: use it with using.
public readonly ref struct IdScope {
   private readonly ulong _canvas;

   internal IdScope(ulong canvas) {
      _canvas = canvas;
   }

   public unsafe void Dispose() {
      Bootstrap.Native.PopUiId(ScriptRuntime.RequireContext(), _canvas);
   }
}

// Somewhere UI is drawn: the screen (Ui.Screen), and later surfaces in the world, such as a
// computer's screen (see "Canvases" in docs/RuntimeUI.md). Each has its own size, widgets, focus
// and layout. Ui's static functions draw on the screen.
//
// It is immediate mode. Nothing is created and kept: each frame, a script calls Text, Image, Rect
// and Button for whatever should be on the canvas now, typically in OnLateUpdate, after everything
// has moved. Whatever is not drawn this frame is not shown. A button is a call that returns
// whether it was clicked:
//
//    using (Ui.Column(Anchor.Center, width: 480.0f, spacing: 16.0f)) {
//       if (Ui.Button("Resume", isDefaultFocus: true)) { ... }
//       if (Ui.Button("Quit")) { ... }
//    }
//
// Units: a canvas is 1080 units tall, however many pixels it has, and as wide as its shape makes it
// (Size), so a HUD laid out for 1920 x 1080 looks the same at any resolution. Offsets are +x right
// and +y down.
//
// Inside a Column or Row, elements are placed one after another, and their anchor and offset are
// ignored. A column with a width stretches buttons to it, and aligns text in it by the text's
// alignment.
//
// A button keeps its state (held, focused) by an ID made from its label. Two buttons with the
// same label need different IDs: push an ID around one (PushId), or add a suffix after "##",
// which is not shown ("Use##slot2"). After "###" only the suffix is the ID, for a label whose text
// changes but should stay the same button ("Windowed###display", "Full Screen###display").
//
// Buttons work with the mouse, and with the keys and a gamepad through the input actions
// "UI Navigate", "UI Submit" and "UI Cancel", which every project has (arrows, Enter, Escape, the
// D-pad and face buttons) unless it defines its own. While the UI is using the input, WantsInput
// is true, for gameplay to ignore it: so that clicking Resume does not also fire a weapon.
//
// While the game is paused scripts do not run, so the last frame's UI stays on screen. Text and
// images whose font or texture is still loading are not drawn until it has loaded.
public sealed class UiCanvas {
   private static readonly ButtonStyle DefaultButton = new();

   private readonly ulong _handle;

   internal UiCanvas(ulong handle) {
      _handle = handle;
   }

   // The canvas's size in units: 1080 tall, and as wide as its aspect ratio makes it.
   public unsafe Vector2 Size {
      get {
         Vector2 size = default;
         Bootstrap.Native.GetUiScreenSize(ScriptRuntime.RequireContext(), _handle, &size);
         return size;
      }
   }

   // Whether the UI is using the input: the pointer is over a button, a button is held, or a
   // button has the focus. Gameplay that reads the same keys and buttons should ignore them then.
   public unsafe bool WantsInput {
      get {
         int wantsInput = 0;
         int isCancelPressed = 0;
         Bootstrap.Native.GetUiState(ScriptRuntime.RequireContext(), _handle, &wantsInput, &isCancelPressed);
         return wantsInput != 0;
      }
   }

   // Whether "UI Cancel" was pressed this frame, for a menu to go back or close.
   public unsafe bool IsCancelPressed {
      get {
         int wantsInput = 0;
         int isCancelPressed = 0;
         Bootstrap.Native.GetUiState(ScriptRuntime.RequireContext(), _handle, &wantsInput, &isCancelPressed);
         return isCancelPressed != 0;
      }
   }

   // text, in the default style but for its size and colour, with the text block's anchor point
   // offset from the canvas's.
   public void Text(string text, Anchor anchor = Anchor.TopLeft, Vector2 offset = default, float size = 32.0f, Color? color = null, Font font = default) {
      Text(text, anchor, offset, new TextStyle { Font = font, Size = size, Color = color ?? Color.White });
   }

   // text, in style.
   public unsafe void Text(string text, Anchor anchor, Vector2 offset, in TextStyle style) {
      UiTextData data = ToData(style, anchor, offset);
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(text, buffer);
      fixed (byte* bytes = utf8) {
         Bootstrap.Native.DrawUiText(ScriptRuntime.RequireContext(), _handle, bytes, utf8.Length, &data);
      }
   }

   // The size text would take in style, in units, without drawing it: for fitting a panel behind
   // it. Zero until the font has loaded.
   public unsafe Vector2 MeasureText(string text, in TextStyle style) {
      UiTextData data = ToData(style, Anchor.TopLeft, Vector2.Zero);
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(text, buffer);
      Vector2 size = default;
      fixed (byte* bytes = utf8) {
         Bootstrap.Native.MeasureUiText(ScriptRuntime.RequireContext(), _handle, bytes, utf8.Length, &data, &size);
      }
      return size;
   }

   // A solid rectangle, size units across: a panel behind text, a bar, a fade over the screen.
   public unsafe void Rect(Anchor anchor, Vector2 offset, Vector2 size, Color color) {
      Bootstrap.Native.DrawUiRect(ScriptRuntime.RequireContext(), _handle, (int)anchor, &offset, &size, &color);
   }

   // A texture stretched over a rectangle size units across, multiplied by tint (white by
   // default, which leaves it as it is).
   public unsafe void Image(Texture texture, Anchor anchor, Vector2 offset, Vector2 size, Color? tint = null) {
      AssetId id = texture.Id;
      Color color = tint ?? Color.White;
      Bootstrap.Native.DrawUiImage(ScriptRuntime.RequireContext(), _handle, &id, (int)anchor, &offset, &size, &color);
   }

   // A button labelled label, in the default style. Returns whether it was clicked this frame: the
   // pointer pressed and released over it, or "UI Submit" pressed while it has the focus. With
   // isDefaultFocus, it takes the focus when nothing has it, so that a gamepad player has
   // something to press when a menu opens.
   public bool Button(string label, Anchor anchor = Anchor.TopLeft, Vector2 offset = default, bool isDefaultFocus = false) {
      return Button(label, DefaultButton, anchor, offset, isDefaultFocus);
   }

   // A button labelled label, in style.
   public unsafe bool Button(string label, in ButtonStyle style, Anchor anchor = Anchor.TopLeft, Vector2 offset = default, bool isDefaultFocus = false) {
      UiButtonData data = new() {
         Text = ToData(style.Text, anchor, offset),
         Background = style.Background,
         HoveredBackground = style.HoveredBackground,
         PressedBackground = style.PressedBackground,
         FocusColor = style.FocusColor,
         Padding = style.Padding,
         MinSize = style.MinSize,
         FocusWidth = style.FocusWidth,
         IsDefaultFocus = isDefaultFocus ? 1 : 0,
      };
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(label, buffer);
      fixed (byte* bytes = utf8) {
         return Bootstrap.Native.UiButton(ScriptRuntime.RequireContext(), _handle, bytes, utf8.Length, &data) != 0;
      }
   }

   // Places what is drawn until the scope is disposed down a column, placed by anchor and offset
   // (unless it is inside another stack). width stretches buttons, and 0 fits the column to them.
   // spacing is the gap between elements. A column is placed by the size it had last frame, so one
   // whose contents change size settles a frame later.
   public LayoutScope Column(Anchor anchor = Anchor.Center, Vector2 offset = default, float width = 0.0f, float spacing = 0.0f) {
      return BeginLayout(0, anchor, offset, width, spacing);
   }

   // Places what is drawn until the scope is disposed across a row, as Column does down one.
   public LayoutScope Row(Anchor anchor = Anchor.Center, Vector2 offset = default, float height = 0.0f, float spacing = 0.0f) {
      return BeginLayout(1, anchor, offset, height, spacing);
   }

   // Gives the buttons drawn until the scope is disposed IDs of their own, for repeated labels: a
   // list of save slots, each with a "Load" button.
   public unsafe IdScope PushId(string id) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(id, buffer);
      fixed (byte* bytes = utf8) {
         Bootstrap.Native.PushUiId(ScriptRuntime.RequireContext(), _handle, bytes, utf8.Length);
      }
      return new IdScope(_handle);
   }

   // Gives the button labelled label (here, in the ID stack) the focus, if nothing has it.
   public unsafe void SetFocusIfNone(string label) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(label, buffer);
      fixed (byte* bytes = utf8) {
         Bootstrap.Native.SetUiFocusIfNone(ScriptRuntime.RequireContext(), _handle, bytes, utf8.Length);
      }
   }


   private unsafe LayoutScope BeginLayout(int direction, Anchor anchor, Vector2 offset, float size, float spacing) {
      Bootstrap.Native.BeginUiLayout(ScriptRuntime.RequireContext(), _handle, direction, (int)anchor, &offset, size, spacing);
      return new LayoutScope(_handle);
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

// The game's user interface on the screen (see UiCanvas and docs/RuntimeUI.md). Each function
// draws on Ui.Screen; a timer is one line:
//
//    protected override void OnLateUpdate(float deltaTime) {
//       Ui.Text($"{_elapsed:0.00}", Anchor.TopRight, new Vector2(-40.0f, 40.0f), Timer);
//    }
public static class Ui {
   // The game's screen: its view, in the editor's viewport or the player's window.
   public static UiCanvas Screen { get; } = new(0);

   // The screen's size in units: 1080 tall, and as wide as its aspect ratio makes it.
   public static Vector2 ScreenSize => Screen.Size;

   // See UiCanvas.WantsInput.
   public static bool WantsInput => Screen.WantsInput;

   // See UiCanvas.IsCancelPressed.
   public static bool IsCancelPressed => Screen.IsCancelPressed;

   public static void Text(string text, Anchor anchor = Anchor.TopLeft, Vector2 offset = default, float size = 32.0f, Color? color = null, Font font = default) {
      Screen.Text(text, anchor, offset, size, color, font);
   }

   public static void Text(string text, Anchor anchor, Vector2 offset, in TextStyle style) {
      Screen.Text(text, anchor, offset, style);
   }

   public static Vector2 MeasureText(string text, in TextStyle style) {
      return Screen.MeasureText(text, style);
   }

   public static void Rect(Anchor anchor, Vector2 offset, Vector2 size, Color color) {
      Screen.Rect(anchor, offset, size, color);
   }

   public static void Image(Texture texture, Anchor anchor, Vector2 offset, Vector2 size, Color? tint = null) {
      Screen.Image(texture, anchor, offset, size, tint);
   }

   public static bool Button(string label, Anchor anchor = Anchor.TopLeft, Vector2 offset = default, bool isDefaultFocus = false) {
      return Screen.Button(label, anchor, offset, isDefaultFocus);
   }

   public static bool Button(string label, in ButtonStyle style, Anchor anchor = Anchor.TopLeft, Vector2 offset = default, bool isDefaultFocus = false) {
      return Screen.Button(label, style, anchor, offset, isDefaultFocus);
   }

   public static LayoutScope Column(Anchor anchor = Anchor.Center, Vector2 offset = default, float width = 0.0f, float spacing = 0.0f) {
      return Screen.Column(anchor, offset, width, spacing);
   }

   public static LayoutScope Row(Anchor anchor = Anchor.Center, Vector2 offset = default, float height = 0.0f, float spacing = 0.0f) {
      return Screen.Row(anchor, offset, height, spacing);
   }

   public static IdScope PushId(string id) {
      return Screen.PushId(id);
   }

   public static void SetFocusIfNone(string label) {
      Screen.SetFocusIfNone(label);
   }

   // Asks for the cursor to be shown and free to move, for a menu, or hidden again (as it starts),
   // for a camera turned by the mouse. The host has the final say: in the editor, Alt+M still
   // gives the mouse back to the editor.
   public static unsafe void SetCursorVisible(bool isVisible) {
      Bootstrap.Native.SetUiCursorVisible(ScriptRuntime.RequireContext(), isVisible ? 1 : 0);
   }
}

}
