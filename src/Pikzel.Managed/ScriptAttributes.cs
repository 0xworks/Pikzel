using System;

namespace Pikzel {

// Attributes that decide which of a script's fields the editor shows, and how (see "Script fields"
// in docs/Scripting.md).
//
// A script's exposed fields are its public instance fields, and private or protected ones marked
// [SerializeField], of the types a field can be saved as (numbers, bool, string, enums, the
// System.Numerics vectors and Quaternion, Entity, and the physics views of one, such as
// RigidBody). Not readonly or static fields, nor those marked [NonSerialized]. The editor shows
// each in the Script component's section, and a value changed there is saved with the scene and
// set on the instance before its OnCreate:
//
//    public class Coin : Script {
//       [Tooltip("Points the player scores for collecting it")]
//       public int Value = 1;
//
//       [SerializeField, Range(0.0f, 10.0f), Units("rad/s")]
//       private float _turnSpeed = 3.0f;
//
//       [NonSerialized]
//       public bool IsCollected;
//    }
//
// SerializeField, Range and Tooltip are Unity's names, whose meaning most C# game programmers
// already know. Units is the engine's own, and shows a unit after the value, as the engine's
// components and a graph's inputs do. They are as few as that: one to choose what is shown, three
// to help whoever edits it.

// Exposes a private or protected field in the editor, and saves it with the scene, as a public
// field is. Fields stay private to other code, while their values are set in the editor. On an
// auto-property, mark its hidden field: [field: SerializeField].
[AttributeUsage(AttributeTargets.Field)]
public sealed class SerializeFieldAttribute : Attribute {
}

// The range of values the editor lets a number field be dragged or typed to. Nothing enforces it
// in code, or on a value saved before the range changed.
[AttributeUsage(AttributeTargets.Field)]
public sealed class RangeAttribute : Attribute {
   public RangeAttribute(float min, float max) {
      Min = min;
      Max = max;
   }

   public float Min { get; }
   public float Max { get; }
}

// Text the editor shows when the mouse is over the field's name: what it is for.
[AttributeUsage(AttributeTargets.Field)]
public sealed class TooltipAttribute : Attribute {
   public TooltipAttribute(string text) {
      Text = text;
   }

   public string Text { get; }
}

// The unit of a number or vector field, which the editor shows after its value: "m", "m/s",
// "rad/s", "N·m", "%", spelt as the engine's components spell theirs. Only shown: values are not converted, so the field's value is in this unit.
[AttributeUsage(AttributeTargets.Field)]
public sealed class UnitsAttribute : Attribute {
   public UnitsAttribute(string text) {
      Text = text;
   }

   public string Text { get; }
}

}
