using System;
using System.Collections.Generic;
using System.Globalization;
using System.Numerics;
using System.Reflection;
using System.Text.Json.Nodes;

namespace Pikzel.Interop {

// A script instance's fields as JSON, and back: what hot reload carries from an old instance to
// the new one that replaces it (see "Hot reload" in docs/Scripting.md).
//
//    {
//       "Speed":   { "type": "float",   "value": 2.5 },
//       "_target": { "type": "Entity",  "value": 4294967297 },
//       "Offset":  { "type": "Vector3", "value": [0, 1.5, 0] },
//       "Mode":    { "type": "enum",    "value": "Chasing" }
//    }
//
// Each field is named as it is in C#, and its value is tagged with its type. A value is restored
// only into a field of the same name whose type has the same tag, so a field whose type changed
// keeps what the new class's constructor gave it, as does a field that is new; a value for a
// field that no longer exists is ignored.
//
// The state is captured as text, not kept as objects: nothing in it can refer to the old
// assembly's types (a boxed enum would), which would stop the old assembly unloading. The same
// format, of the same encoder, is meant for script fields shown in the editor and saved with the
// scene (phase 5), which is why it is JSON, like the scene files, rather than something private to
// reloading. Phase 5 will save a narrower set of fields (public ones, and those marked to be
// saved), but in this format.
//
// The types are a closed set, as the engine's component fields are (see ComponentReflection.md):
// bool, int, uint, long, ulong, float, double, string, Vector2, Vector3, Vector4, Quaternion,
// Entity, any enum, stored by name, and the engine's views of an entity's physics (RigidBody,
// CharacterController and the joints), which are an Entity and nothing else, and are stored as
// its handle. Fields of other types (arrays, lists, classes, other scripts) are not carried, and
// start again from the new constructor's value.
internal static class ScriptFields {
   // Fields already reported as not carried over, by "Class.field", so each is reported once.
   // Strings only: nothing here refers to a game type.
   private static readonly HashSet<string> s_reportedFields = new();


   // The fields that make up an instance's state: every instance field declared by its class and
   // the classes between it and Script, public or private, except readonly fields (the
   // constructor sets those, and the new constructor's value is the right one) and fields marked
   // [NonSerialized]. A private field of a base class with the name of one further down is left
   // out, as the names identify the fields.
   internal static List<FieldInfo> GetStateFields(Type type) {
      var fields = new List<FieldInfo>();
      var names = new HashSet<string>();
      const BindingFlags flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;
      for (Type? current = type; current != null && current != typeof(Script); current = current.BaseType) {
         foreach (FieldInfo field in current.GetFields(flags)) {
            if (field.IsInitOnly || field.IsLiteral || field.IsDefined(typeof(NonSerializedAttribute), false)) {
               continue;
            }
            if (names.Add(field.Name)) {
               fields.Add(field);
            }
         }
      }
      return fields;
   }


   // The script's state fields as JSON text. A field of a type that cannot be carried is left out,
   // and reported once (as a warning if it holds another script, which the rules say not to do).
   internal static string Capture(Script script) {
      Type type = script.GetType();
      var state = new JsonObject();
      foreach (FieldInfo field in GetStateFields(type)) {
         string? tag = GetTypeTag(field.FieldType);
         if (tag == null) {
            ReportNotCarried(type, field);
            continue;
         }
         state[field.Name] = new JsonObject {
            ["type"] = tag,
            ["value"] = ToJson(field.GetValue(script), field.FieldType),
         };
      }
      return state.ToJsonString();
   }


   // Sets the script's fields from state, where the name and type tag both match. A value that
   // cannot be read as its type (a hand-edited file, say) leaves its field as it was.
   internal static void Restore(Script script, string state) {
      if (JsonNode.Parse(state) is not JsonObject fields) {
         return;
      }
      foreach (FieldInfo field in GetStateFields(script.GetType())) {
         string? tag = GetTypeTag(field.FieldType);
         if (tag == null || fields[field.Name] is not JsonObject saved || (string?)saved["type"] != tag) {
            continue;
         }
         try {
            if (TryFromJson(saved["value"], field.FieldType, out object? value)) {
               field.SetValue(script, value);
            }
         } catch (Exception exception) when (exception is FormatException or InvalidOperationException or OverflowException) {
            // Left as the constructor set it.
         }
      }
   }


   // The tag a field's type is saved under, or null if it cannot be.
   private static string? GetTypeTag(Type type) {
      if (type.IsEnum) {
         return "enum";
      }
      return type switch {
         _ when type == typeof(bool) => "bool",
         _ when type == typeof(int) => "int",
         _ when type == typeof(uint) => "uint",
         _ when type == typeof(long) => "long",
         _ when type == typeof(ulong) => "ulong",
         _ when type == typeof(float) => "float",
         _ when type == typeof(double) => "double",
         _ when type == typeof(string) => "string",
         _ when type == typeof(Vector2) => "Vector2",
         _ when type == typeof(Vector3) => "Vector3",
         _ when type == typeof(Vector4) => "Vector4",
         _ when type == typeof(Quaternion) => "Quaternion",
         _ when type == typeof(Entity) => "Entity",
         _ when IsEntityView(type) => type.Name,
         _ => null,
      };
   }


   // The engine's structs that hold an Entity and nothing else, and reach a component of it
   // through the engine (see Physics/): a script typically finds one in OnCreate and keeps it in a
   // field, which a reload must carry, as OnCreate does not run again.
   private static bool IsEntityView(Type type) {
      return type == typeof(RigidBody) || type == typeof(CharacterController) || type == typeof(HingeJoint) || type == typeof(SliderJoint)
         || type == typeof(BallJoint) || type == typeof(FixedJoint) || type == typeof(DistanceJoint) || type == typeof(WheelJoint);
   }


   private static object FromEntity(Entity entity, Type type) {
      return type switch {
         _ when type == typeof(RigidBody) => entity.RigidBody,
         _ when type == typeof(CharacterController) => entity.CharacterController,
         _ when type == typeof(HingeJoint) => entity.HingeJoint,
         _ when type == typeof(SliderJoint) => entity.SliderJoint,
         _ when type == typeof(BallJoint) => entity.BallJoint,
         _ when type == typeof(FixedJoint) => entity.FixedJoint,
         _ when type == typeof(DistanceJoint) => entity.DistanceJoint,
         _ when type == typeof(WheelJoint) => entity.WheelJoint,
         _ => throw new ArgumentException($"{type} is not a view of an entity"),
      };
   }


   private static JsonNode? ToJson(object? value, Type type) {
      return value switch {
         null => null,
         Enum enumValue => JsonValue.Create(enumValue.ToString()),
         bool b => JsonValue.Create(b),
         int i => JsonValue.Create(i),
         uint u => JsonValue.Create(u),
         long l => JsonValue.Create(l),
         ulong ul => JsonValue.Create(ul),
         float f => FloatToJson(f),
         double d => DoubleToJson(d),
         string s => JsonValue.Create(s),
         Vector2 v => new JsonArray(FloatToJson(v.X), FloatToJson(v.Y)),
         Vector3 v => new JsonArray(FloatToJson(v.X), FloatToJson(v.Y), FloatToJson(v.Z)),
         Vector4 v => new JsonArray(FloatToJson(v.X), FloatToJson(v.Y), FloatToJson(v.Z), FloatToJson(v.W)),
         Quaternion q => new JsonArray(FloatToJson(q.X), FloatToJson(q.Y), FloatToJson(q.Z), FloatToJson(q.W)),
         Entity e => JsonValue.Create(e.Handle),
         RigidBody view => JsonValue.Create(view.Entity.Handle),
         CharacterController view => JsonValue.Create(view.Entity.Handle),
         HingeJoint view => JsonValue.Create(view.Entity.Handle),
         SliderJoint view => JsonValue.Create(view.Entity.Handle),
         BallJoint view => JsonValue.Create(view.Entity.Handle),
         FixedJoint view => JsonValue.Create(view.Entity.Handle),
         DistanceJoint view => JsonValue.Create(view.Entity.Handle),
         WheelJoint view => JsonValue.Create(view.Entity.Handle),
         _ => throw new ArgumentException($"{type} cannot be saved as a script field"),
      };
   }


   private static bool TryFromJson(JsonNode? node, Type type, out object? value) {
      value = null;
      if (type.IsEnum) {
         return node != null && Enum.TryParse(type, (string?)node, ignoreCase: false, out value);
      }
      if (type == typeof(string)) {
         value = (string?)node;
         return true;
      }
      if (node == null) {
         return false;
      }
      value = type switch {
         _ when type == typeof(bool) => (bool)node,
         _ when type == typeof(int) => (int)node,
         _ when type == typeof(uint) => (uint)node,
         _ when type == typeof(long) => (long)node,
         _ when type == typeof(ulong) => (ulong)node,
         _ when type == typeof(float) => FloatFromJson(node),
         _ when type == typeof(double) => DoubleFromJson(node),
         _ when type == typeof(Vector2) => new Vector2(Component(node, 0, 2), Component(node, 1, 2)),
         _ when type == typeof(Vector3) => new Vector3(Component(node, 0, 3), Component(node, 1, 3), Component(node, 2, 3)),
         _ when type == typeof(Vector4) => new Vector4(Component(node, 0, 4), Component(node, 1, 4), Component(node, 2, 4), Component(node, 3, 4)),
         _ when type == typeof(Quaternion) => new Quaternion(Component(node, 0, 4), Component(node, 1, 4), Component(node, 2, 4), Component(node, 3, 4)),
         _ when type == typeof(Entity) => new Entity((ulong)node),
         _ when IsEntityView(type) => FromEntity(new Entity((ulong)node), type),
         _ => null,
      };
      return value != null;
   }


   // JSON has no NaN or infinity, so those are written as strings, as System.Text.Json's own
   // AllowNamedFloatingPointLiterals does.
   private static JsonNode FloatToJson(float value) {
      return float.IsFinite(value) ? JsonValue.Create(value) : JsonValue.Create(value.ToString(CultureInfo.InvariantCulture));
   }


   private static JsonNode DoubleToJson(double value) {
      return double.IsFinite(value) ? JsonValue.Create(value) : JsonValue.Create(value.ToString(CultureInfo.InvariantCulture));
   }


   private static float FloatFromJson(JsonNode node) {
      return node.GetValueKind() == System.Text.Json.JsonValueKind.String ? float.Parse((string)node!, CultureInfo.InvariantCulture) : (float)node;
   }


   private static double DoubleFromJson(JsonNode node) {
      return node.GetValueKind() == System.Text.Json.JsonValueKind.String ? double.Parse((string)node!, CultureInfo.InvariantCulture) : (double)node;
   }


   private static float Component(JsonNode node, int index, int count) {
      if (node is not JsonArray array || array.Count != count || array[index] is not JsonNode component) {
         throw new FormatException($"Expected an array of {count} numbers");
      }
      return FloatFromJson(component);
   }


   private static void ReportNotCarried(Type type, FieldInfo field) {
      string name = $"{type.FullName}.{field.Name}";
      if (!s_reportedFields.Add(name)) {
         return;
      }
      if (typeof(Script).IsAssignableFrom(field.FieldType)) {
         Log.Warn($"{name} holds a script, which hot reload cannot carry over: it will be null after a reload. Keep the script's Entity instead, and look the script up with GetScript when it is needed.");
      } else {
         Log.Info($"{name} ({field.FieldType.Name}) is not carried over by hot reload: it starts again from its initial value after a reload.");
      }
   }
}

}
