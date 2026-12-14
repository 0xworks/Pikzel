using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Numerics;

using Pikzel;

// Scripts for the script field tests (tests/Scripting/ScriptFieldTests.cpp): which fields are
// exposed, their defaults, and the values set on instances from Script components.
namespace Tests.Fields {

public enum Mood {
   Calm,
   Angry,
   Sleepy,
}


// One field of each kind the exposure rules decide on. Exposed: Public, _marked and Auto's hidden
// field. Not: the rest.
public class FieldRules : Script {
   public int Public = 1;
   [SerializeField]
   private float _marked = 2.5f;
   private int _hidden = 3;
   protected int Protected = 4;
   [NonSerialized]
   public int NotSaved = 5;
   public readonly int ReadOnly = 6;
   public static int Static = 7;
   public const int Constant = 8;
   public Dictionary<string, int> Unsupported = new();
   public List<int[]> ListOfLists = new();
   [field: SerializeField]
   public string Auto { get; set; } = "auto";

   // Uses the private fields, which the compiler would otherwise warn are never read.
   public override string ToString() => $"{_marked} {_hidden}";
}


// A field of every type, with a default that is not the type's own.
public class FieldDefaults : Script {
   public bool Flag = true;
   public int Count = -3;
   public uint Mask = 7;
   public long Big = 1L << 40;
   public ulong Huge = ulong.MaxValue;
   public float Speed = 2.5f;
   public double Precise = 0.125;
   public string Text = "hello";
   public Vector2 Size = new(1.0f, 2.0f);
   public Vector3 Offset = new(1.0f, 2.0f, 3.0f);
   public Vector4 Color = new(0.1f, 0.2f, 0.3f, 1.0f);
   public Quaternion Turn = Quaternion.CreateFromAxisAngle(Vector3.UnitY, 0.5f);
   public Mood Mood = Mood.Angry;
   public Entity Target;
   public RigidBody Body;
   public string? Nothing;
   public float[] Speeds = { 1.0f, 2.5f };
   public List<Mood> Moods = new() { Mood.Sleepy };
   public List<string>? NoList;

   [Range(0.0f, 10.0f), Units("m/s"), Tooltip("How fast it goes")]
   public float Ranged = 5.0f;

   // Set by the constructor, rather than an initialiser: a default all the same.
   public int FromConstructor;

   public FieldDefaults() {
      FromConstructor = 42;
   }
}


// A constructor that uses the engine, which it cannot while the defaults are read.
public class EngineInConstructor : Script {
   public float Speed = 3.0f;
   public bool HasTarget;

   public EngineInConstructor() {
      HasTarget = !Entity.FindByName("Target").IsNull;
   }
}


// Logs its fields as OnCreate and each OnUpdate see them:
// "FieldReporter Cube OnCreate Count=5 Speed=2.50 ...".
public class FieldReporter : Script {
   public int Count = 1;
   public float Speed = 1.0f;
   public string Text = "default";
   public Mood Mood = Mood.Calm;
   public Entity Target;
   public Vector3 Offset;
   public HingeJoint Hinge;
   public Quaternion Turn = Quaternion.Identity;

   protected override void OnCreate() => Log.Info($"FieldReporter {Entity.Name} OnCreate {Describe()}");

   protected override void OnUpdate(float deltaTime) => Log.Info($"FieldReporter {Entity.Name} OnUpdate {Describe()}");

   private string Describe() {
      return string.Format(CultureInfo.InvariantCulture, "Count={0} Speed={1:F2} Text={2} Mood={3} Target={4} Offset=({5},{6},{7}) Hinge={8} TurnW={9:F2}",
         Count, Speed, Text, Mood, Target.IsNull ? "null" : Target.Name, Offset.X, Offset.Y, Offset.Z, Hinge.Entity.IsNull ? "null" : Hinge.Entity.Name, Turn.W);
   }
}


// Logs its list fields as OnCreate and each OnUpdate see them:
// "ListReporter Cube OnCreate Counts=[1,2] Moods=[] Targets=[] Names=null".
public class ListReporter : Script {
   public List<int> Counts = new() { 1, 2 };
   public Mood[] Moods = Array.Empty<Mood>();
   public List<Entity> Targets = new();
   public string[]? Names;

   protected override void OnCreate() => Log.Info($"ListReporter {Entity.Name} OnCreate {Describe()}");

   protected override void OnUpdate(float deltaTime) => Log.Info($"ListReporter {Entity.Name} OnUpdate {Describe()}");

   private string Describe() {
      string targets = string.Join(",", Targets.Select(target => target.IsNull ? "null" : target.Name));
      string names = Names == null ? "null" : $"[{string.Join(",", Names)}]";
      return $"Counts=[{string.Join(",", Counts)}] Moods=[{string.Join(",", Moods)}] Targets=[{targets}] Names={names}";
   }
}

}
