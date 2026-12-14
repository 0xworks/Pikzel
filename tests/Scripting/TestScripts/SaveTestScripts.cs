using System;
using System.Collections.Generic;
using System.Globalization;

using Pikzel;

// Scripts for the tests of SaveData (tests/Scripting/ScriptSaveDataTests.cpp). As in TestScripts.cs,
// they report what they see through Log, in lines the tests look for.
namespace Tests {

// A save of the kinds a game keeps: a record with a list and a dictionary in it.
public record SaveProgress(int Level, float BestTime, List<string> Unlocked, Dictionary<string, float> Times);

// A plain class of public fields, which System.Text.Json leaves out unless asked.
public class SaveSettings {
   public float Volume = 1.0f;
   public bool IsFullscreen;
}


// Saves, reads back, and deletes, logging what it finds at each step.
public class SaveRoundTripScript : Script {
   protected override void OnCreate() {
      var progress = new SaveProgress(3, 41.5f, new List<string> { "Route1", "Route2" }, new Dictionary<string, float> { ["Route1"] = 41.5f });
      Log.Info($"Save written={SaveData.Save("Progress", progress)} exists={SaveData.Exists("Progress")}");
      if (SaveData.TryLoad<SaveProgress>("Progress", out var loaded)) {
         Log.Info(string.Format(CultureInfo.InvariantCulture, "Save loaded level={0} best={1} unlocked={2} route1={3}", loaded.Level, loaded.BestTime, string.Join(",", loaded.Unlocked), loaded.Times["Route1"]));
      }

      Log.Info($"Save settings written={SaveData.Save("Settings", new SaveSettings { Volume = 0.25f, IsFullscreen = true })}");
      if (SaveData.TryLoad<SaveSettings>("Settings", out var settings)) {
         Log.Info(string.Format(CultureInfo.InvariantCulture, "Save settings volume={0} fullscreen={1}", settings.Volume, settings.IsFullscreen));
      }

      Log.Info($"Save deleted={SaveData.Delete("Settings")} exists={SaveData.Exists("Settings")} missing={SaveData.TryLoad<SaveSettings>("Settings", out _)}");
   }
}


// Reads the save SaveRoundTripScript wrote, as a later run of the game would.
public class SaveLoadScript : Script {
   protected override void OnCreate() {
      if (SaveData.TryLoad<SaveProgress>("Progress", out var loaded)) {
         Log.Info($"Save found level={loaded.Level}");
      } else {
         Log.Info("Save not found");
      }
   }
}


// Tries names that must be refused, as they could reach outside the save directory or mean
// something to a file system.
public class SaveBadNameScript : Script {
   protected override void OnCreate() {
      foreach (string name in new[] { "", "../Escape", "a/b", "C:", "Has space", new string('x', SaveData.MaxNameLength + 1) }) {
         try {
            SaveData.Save(name, 1);
            Log.Info($"Save bad name accepted '{name}'");
         } catch (ArgumentException) {
            Log.Info("Save bad name refused");
         }
      }
   }
}


// Logs the save directory, and tries to save, for a host given none.
public class SaveNoDirectoryScript : Script {
   protected override void OnCreate() {
      Log.Info($"Save directory={SaveData.Directory ?? "none"} written={SaveData.Save("Progress", 1)}");
   }
}

}
