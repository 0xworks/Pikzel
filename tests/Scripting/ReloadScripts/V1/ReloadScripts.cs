using System;
using System.Collections.Generic;
using System.Globalization;
using System.Numerics;
using System.Threading.Tasks;

using Pikzel;

// The scripts as they are before the edit: version 1. Each logs what it does, with its version,
// for the tests to see which code ran. V2/ReloadScripts.cs is the same file after an edit.
namespace Tests.Reload {

public enum Mood {
   Calm,
   Angry,
}


// Logs every call it gets.
public class Greeter : Script {
   protected override void OnCreate() => Log.Info($"Greeter v1 OnCreate {Entity.Name}");

   protected override void OnUpdate(float deltaTime) => Log.Info($"Greeter v1 OnUpdate {Entity.Name}");

   protected override void OnDestroy() => Log.Info($"Greeter v1 OnDestroy {Entity.Name}");

   protected override void OnBeforeReload() => Log.Info($"Greeter v1 OnBeforeReload {Entity.Name}");

   protected override void OnAfterReload() => Log.Info($"Greeter v1 OnAfterReload {Entity.Name}");
}


// Has a field of every kind hot reload carries over, and some it does not, set to values other
// than their initial ones. Version 2 changes the type of Changed, removes Removed, and adds Added.
public class Stateful : Script {
   public bool Flag;
   public int Count;
   public uint Unsigned;
   public long Long;
   public ulong Big;
   private float _speed = 1.0f;
   public double Precise;
   public string? Label = "initial";
   public Vector2 Size;
   public Vector3 Offset;
   public Vector4 Color;
   public Quaternion Turn = Quaternion.Identity;
   public Mood Mood;
   private Entity _self;
   private CharacterController _character;
   public float NotANumber;

   public int Changed = 1;
   public int Removed = 1;

   public readonly int ReadOnly = 1;
   [NonSerialized] public int NotSaved;
   public List<int> Items = new();
   public Greeter? Friend;
   public static int StaticCount;

   protected override void OnCreate() {
      Flag = true;
      Unsigned = 4000000000u;
      Long = -9000000000L;
      Big = 18000000000000000000UL;
      _speed = 7.5f;
      Precise = 0.1;
      Label = "changed";
      Size = new Vector2(1.5f, 2.5f);
      Offset = new Vector3(1.0f, 2.0f, 3.0f);
      Color = new Vector4(0.25f, 0.5f, 0.75f, 1.0f);
      Turn = Quaternion.CreateFromAxisAngle(Vector3.UnitY, 0.5f);
      Mood = Mood.Angry;
      _self = Entity;
      _character = Entity.CharacterController;
      NotANumber = float.NaN;
      Changed = 5;
      Removed = 5;
      NotSaved = 5;
      Items.Add(1);
      Friend = new Greeter();
      StaticCount = 5;
   }

   protected override void OnUpdate(float deltaTime) {
      ++Count;
   }
}


// Version 2 does not have this class.
public class Doomed : Script {
   protected override void OnCreate() => Log.Info("Doomed v1 OnCreate");

   protected override void OnUpdate(float deltaTime) => Log.Info("Doomed v1 OnUpdate");
}


// Version 2's OnAfterReload throws.
public class Fragile : Script {
   protected override void OnUpdate(float deltaTime) => Log.Info("Fragile v1 OnUpdate");
}


// Throws in its first OnUpdate, and is disabled. Version 2 does not throw.
public class Thrower : Script {
   protected override void OnCreate() => Log.Info("Thrower v1 OnCreate");

   protected override void OnUpdate(float deltaTime) => throw new InvalidOperationException("Thrower v1 fails");
}


// Keeps itself, and so its assembly, alive for a second after it is created, through a timer's
// continuation: what a script that starts work it never stops does to a reload.
public class Leaky : Script {
   protected override void OnCreate() {
      Task.Delay(1000).ContinueWith(_ => GC.KeepAlive(this));
   }
}


// Keeps its timer in a field, and lets it go in OnBeforeReload, as the docs say to.
public class Tidy : Script {
   private System.Threading.Timer? _timer;

   protected override void OnCreate() {
      _timer = new System.Threading.Timer(_ => GC.KeepAlive(this), null, 1000, 1000);
   }

   protected override void OnBeforeReload() {
      _timer?.Dispose();
      _timer = null;
   }

   protected override void OnDestroy() => _timer?.Dispose();
}


// Has fields hot reload cannot carry, for the test that they are reported. Used by no other test,
// as each field is reported once per run.
public class Holder : Script {
   public Greeter? Friend;
   public int[][] Numbers = new int[3][];
}


// Exposes fields for the script field tests (ScriptFieldTests.cpp). V2 changes Speed's default,
// makes Count a float, and drops Label.
public class Tuned : Script {
   public float Speed = 1.0f;
   public int Count = 1;
   public string Label = "v1";

   protected override void OnCreate() => Log.Info(string.Format(CultureInfo.InvariantCulture, "Tuned v1 {0} Speed={1:F2} Count={2} Label={3}", Entity.Name, Speed, Count, Label));
}


// Saves and loads a type of its own, so that a test can check that SaveData, through
// System.Text.Json, keeps nothing of the old assembly once it is reloaded. Version 2 has neither.
public record SaverState(int Count, List<string> Names);

public class Saver : Script {
   protected override void OnCreate() {
      SaveData.Save("ReloadSaver", new SaverState(7, new List<string> { "a" }));
      SaveData.TryLoad("ReloadSaver", out SaverState? state);
      Log.Info($"Saver v1 loaded {state?.Count}");
   }
}

}
