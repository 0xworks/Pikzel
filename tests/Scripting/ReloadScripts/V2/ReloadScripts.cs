using System;
using System.Collections.Generic;
using System.Globalization;
using System.Numerics;

using Pikzel;

// The scripts of V1/ReloadScripts.cs after an edit: version 2.
namespace Tests.Reload {

public enum Mood {
   Calm,
   Angry,
}


public class Greeter : Script {
   protected override void OnCreate() => Log.Info($"Greeter v2 OnCreate {Entity.Name}");

   protected override void OnUpdate(float deltaTime) => Log.Info($"Greeter v2 OnUpdate {Entity.Name}");

   protected override void OnDestroy() => Log.Info($"Greeter v2 OnDestroy {Entity.Name}");

   protected override void OnBeforeReload() => Log.Info($"Greeter v2 OnBeforeReload {Entity.Name}");

   protected override void OnAfterReload() => Log.Info($"Greeter v2 OnAfterReload {Entity.Name}");
}


// Changed is a float now, Removed has gone, and Added is new. Logs every field after the reload.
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

   public float Changed = 0.5f;
   public int Added = 42;

   public readonly int ReadOnly = 2;
   [NonSerialized] public int NotSaved;
   public List<int> Items = new() { 7, 8 };
   public Greeter? Friend;
   public static int StaticCount;

   protected override void OnAfterReload() {
      Log.Info(string.Format(CultureInfo.InvariantCulture,
         "Stateful v2 Flag={0} Count={1} Unsigned={2} Long={3} Big={4} Speed={5} Precise={6} Label={7} Size=({8},{9}) Offset=({10},{11},{12}) Color=({13},{14},{15},{16}) TurnY={17:F4} Mood={18} Self={19} Character={20} NaN={21}",
         Flag, Count, Unsigned, Long, Big, _speed, Precise, Label, Size.X, Size.Y, Offset.X, Offset.Y, Offset.Z, Color.X, Color.Y, Color.Z, Color.W, Turn.Y, Mood, _self == Entity, _character.Entity == Entity, float.IsNaN(NotANumber)));
      Log.Info(string.Format(CultureInfo.InvariantCulture,
         "Stateful v2 Changed={0} Added={1} ReadOnly={2} NotSaved={3} Items={4} Friend={5} Static={6}",
         Changed, Added, ReadOnly, NotSaved, Items.Count, Friend == null ? "null" : "set", StaticCount));
   }
}


public class Fragile : Script {
   protected override void OnUpdate(float deltaTime) => Log.Info("Fragile v2 OnUpdate");

   protected override void OnAfterReload() => throw new InvalidOperationException("Fragile v2 fails to reload");
}


public class Thrower : Script {
   protected override void OnCreate() => Log.Info("Thrower v2 OnCreate");

   protected override void OnUpdate(float deltaTime) => Log.Info("Thrower v2 OnUpdate");
}


public class Leaky : Script {
}


public class Tidy : Script {
}


// New in version 2.
public class Added : Script {
}


// Has fields hot reload cannot carry, for the test that they are reported. Used by no other test,
// as each field is reported once per run.
public class Holder : Script {
   public Greeter? Friend;
   public int[][] Numbers = new int[3][];
}


// Exposes fields for the script field tests (ScriptFieldTests.cpp): Speed's default has changed
// since V1, Count is now a float, and Label has gone.
public class Tuned : Script {
   public float Speed = 2.0f;
   public float Count = 1.5f;

   protected override void OnCreate() => Log.Info(string.Format(CultureInfo.InvariantCulture, "Tuned v2 {0} Speed={1:F2} Count={2:F2}", Entity.Name, Speed, Count));
}

}
