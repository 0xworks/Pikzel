using System.Globalization;
using System.Numerics;

using Pikzel;

// Scripts for the tests of the UI (tests/Scripting/ScriptSystemTests.cpp). As in TestScripts.cs,
// they report what they see through Log, in lines the tests look for.
namespace Tests {

// Draws a HUD each frame: outlined text in the top right corner, a panel behind it, and an image
// with no texture (which draws nothing). Logs the screen's size and the text's measured size.
public class HudScript : Script {
   private static readonly TextStyle Timer = new() { Size = 40.0f, OutlineWidth = 0.05f };

   protected override void OnLateUpdate(float deltaTime) {
      Vector2 screen = Ui.ScreenSize;
      Vector2 measured = Ui.MeasureText("12.34", Timer);
      Log.Info(string.Format(CultureInfo.InvariantCulture, "Hud screen={0:F0}x{1:F0} measured={2}", screen.X, screen.Y, measured.X > 0.0f && measured.Y > 0.0f));
      Ui.Rect(Anchor.TopRight, new Vector2(-20.0f, 20.0f), measured + new Vector2(40.0f, 40.0f), new Color(0.0f, 0.0f, 0.0f, 0.5f));
      Ui.Text("12.34", Anchor.TopRight, new Vector2(-40.0f, 40.0f), Timer);
      Ui.Image(Texture.Null, Anchor.Center, Vector2.Zero, new Vector2(100.0f, 100.0f));
   }
}


// A pause menu: a column of two buttons, the first focused by default, and a button for each of
// two save slots with the same label, kept apart by their IDs. Logs what is clicked, and whether
// the UI wants the input.
public class MenuScript : Script {
   private static readonly TextStyle Title = new() { Size = 48.0f, Align = TextAlign.Center };

   protected override void OnLateUpdate(float deltaTime) {
      Ui.SetCursorVisible(true);
      using (Ui.Column(Anchor.Center, width: 480.0f, spacing: 16.0f)) {
         Ui.Text("Paused", Anchor.TopLeft, Vector2.Zero, Title);
         if (Ui.Button("Resume", isDefaultFocus: true)) {
            Log.Info("Menu clicked Resume");
         }
         if (Ui.Button("Quit")) {
            Log.Info("Menu clicked Quit");
         }
         using (Ui.Row(spacing: 8.0f)) {
            for (int slot = 0; slot < 2; ++slot) {
               using (Ui.PushId(slot.ToString(CultureInfo.InvariantCulture))) {
                  if (Ui.Button("Load")) {
                     Log.Info($"Menu clicked Load {slot}");
                  }
               }
            }
         }
      }
      Log.Info($"Menu wantsInput={Ui.WantsInput} cancel={Ui.IsCancelPressed}");
   }
}


// Draws with an anchor that does not exist, which is refused.
public class BadAnchorScript : Script {
   protected override void OnLateUpdate(float deltaTime) {
      Ui.Rect((Anchor)42, Vector2.Zero, new Vector2(10.0f, 10.0f), Color.White);
   }
}

}
