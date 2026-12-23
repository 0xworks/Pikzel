using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Numerics;
using System.Reflection;
using System.Text.Json.Nodes;

namespace Pikzel.Interop {

// A script instance's fields as JSON, and back. Two things use it, with one format:
//
//  - Hot reload carries every field it can from an old instance to the new one that replaces it
//    (see "Hot reload" in docs/Scripting.md): Capture and Restore.
//  - The editor shows a script's exposed fields, and the Script component saves the values
//    changed there with the scene, which are set on each new instance before its OnCreate (see
//    "Script fields" in docs/Scripting.md): Describe, CaptureExposed, ApplyOverrides and
//    SetExposedField.
//
//    {
//       "Speed":   { "type": "float",   "value": 2.5 },
//       "_target": { "type": "Entity",  "value": 4294967297 },
//       "Offset":  { "type": "Vector3", "value": [0, 1.5, 0] },
//       "Mode":    { "type": "enum",    "value": "Chasing" },
//       "Routes":  { "type": "Scene[]", "value": ["7f3c...", "a01b..."] }
//    }
//
// Each field is named as it is in C#, and its value is tagged with its type. A value is set only
// on a field of the same name whose type has the same tag, so a field whose type changed keeps
// what the class's constructor gave it, as does a field that is new; a value for a field that no
// longer exists is ignored (and, in a scene, kept, for the editor to show as stale).
//
// The two uses differ only in how they write entities (Entity, and the physics views of one).
// A reload is within one play, and writes the script handle, a number. A scene outlives the play
// session, and handles with it, so the scene form writes the entity's Id instead, as 16
// hexadecimal digits, as a scene file writes Ids everywhere else, or "" for none (FieldForm).
// A Prefab, Font, Texture, Scene, AudioClip or Material is written as its asset id in both: 32 hexadecimal digits, or "" for none.
//
// The state is captured as text, not kept as objects: nothing in it can refer to the old
// assembly's types (a boxed enum would), which would stop the old assembly unloading.
//
// The types are a closed set, as the engine's component fields are (see ComponentReflection.md):
// bool, int, uint, long, ulong, float, double, string, Vector2, Vector3, Vector4, Quaternion,
// Entity, any enum, stored by name, the engine's views of an entity's physics (RigidBody,
// CharacterController and the joints), which are an Entity and nothing else, and the assets Prefab, Font, Texture, Scene, AudioClip and Material.
// A list of one of those, an array (T[]) or a List<T>, is tagged with its element's tag and "[]",
// and written as a JSON array: both kinds share the tag, so a field changed from one to the other
// keeps its values. Fields of other types (lists of lists, dictionaries, classes, other scripts)
// are neither carried nor exposed.
internal static class ScriptFields {
   // How entities are written: as script handles, for a reload, or as Ids, for a scene.
   internal enum FieldForm {
      Reload,
      Scene,
   }

   // Fields already reported as not carried over, by "Class.field", so each is reported once.
   // Strings only: nothing here refers to a game type.
   private static readonly HashSet<string> s_reportedFields = new();


   // The fields that make up an instance's state, for a reload: every instance field declared by
   // its class and the classes between it and Script, public or private, except readonly fields
   // (the constructor sets those, and the new constructor's value is the right one) and fields
   // marked [NonSerialized]. A private field of a base class with the name of one further down is
   // left out, as the names identify the fields.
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


   // The fields the editor shows and a scene saves: public instance fields, and private or
   // protected ones marked [SerializeField], of a supported type, except readonly ones and those
   // marked [NonSerialized]. Narrower than a reload's, which carries private state too: these are
   // the script's settings, chosen by whoever wrote it, not its workings.
   //
   // In the order they are declared, base classes' first, as an inspector lists them. (Reflection
   // does not promise declaration order, but metadata tokens follow it.) A field hidden by one of
   // the same name further down is left out.
   internal static List<FieldInfo> GetExposedFields(Type type) {
      var declared = new List<List<FieldInfo>>();
      var names = new HashSet<string>();
      const BindingFlags flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;
      for (Type? current = type; current != null && current != typeof(Script); current = current.BaseType) {
         var fields = new List<FieldInfo>();
         foreach (FieldInfo field in current.GetFields(flags).OrderBy(field => field.MetadataToken)) {
            if (IsExposed(field) && names.Add(field.Name)) {
               fields.Add(field);
            }
         }
         declared.Add(fields);
      }
      declared.Reverse();
      return declared.SelectMany(fields => fields).ToList();
   }


   private static bool IsExposed(FieldInfo field) {
      bool isChosen = field.IsPublic || field.IsDefined(typeof(SerializeFieldAttribute), false);
      return isChosen && !field.IsInitOnly && !field.IsLiteral && !field.IsDefined(typeof(NonSerializedAttribute), false) && GetTypeTag(field.FieldType) != null;
   }


   // --- Hot reload ---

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
         state[field.Name] = MakeEntry(tag, ToJson(field.GetValue(script), field.FieldType, FieldForm.Reload));
      }
      return state.ToJsonString();
   }


   // Sets the script's fields from state, where the name and type tag both match. A value that
   // cannot be read as its type (a hand-edited file, say) leaves its field as it was.
   internal static void Restore(Script script, string state) {
      if (JsonNode.Parse(state) is JsonObject fields) {
         SetFields(script, GetStateFields(script.GetType()), fields, FieldForm.Reload);
      }
   }


   // --- Exposed fields ---

   // The class's exposed fields, as a JSON array for the engine, which keeps it as plain data:
   //
   //    [{ "name": "Speed", "type": "float", "default": 2.5, "min": 0, "max": 10, "units": "m/s", "tooltip": "..." },
   //     { "name": "Mode", "type": "enum", "default": "Idle", "enumValues": ["Idle", "Chasing"] }]
   //
   // The defaults are what the class's constructor and field initialisers give, read from an
   // instance made for the purpose, with no entity, and dropped at once. A constructor that needs
   // the engine cannot run then (the engine API is only usable from OnCreate on): the defaults
   // are the types' own (0, false, null), and the class is reported, once.
   internal static string Describe(Type type) {
      List<FieldInfo> fields = GetExposedFields(type);
      object? instance = fields.Count > 0 ? MakeDefaultInstance(type) : null;
      var description = new JsonArray();
      foreach (FieldInfo field in fields) {
         object? value = instance != null ? field.GetValue(instance) : (field.FieldType.IsValueType ? Activator.CreateInstance(field.FieldType) : null);
         var entry = new JsonObject {
            ["name"] = field.Name,
            ["type"] = GetTypeTag(field.FieldType),
            ["default"] = ToJson(value, field.FieldType, FieldForm.Scene),
         };
         Type valueType = GetListElementType(field.FieldType) ?? field.FieldType;
         if (valueType.IsEnum) {
            entry["enumValues"] = new JsonArray(Enum.GetNames(valueType).Select(name => (JsonNode)JsonValue.Create(name)).ToArray());
         }
         if (field.GetCustomAttribute<RangeAttribute>() is RangeAttribute range) {
            entry["min"] = range.Min;
            entry["max"] = range.Max;
         }
         if (field.GetCustomAttribute<UnitsAttribute>() is UnitsAttribute units) {
            entry["units"] = units.Text;
         }
         if (field.GetCustomAttribute<TooltipAttribute>() is TooltipAttribute tooltip) {
            entry["tooltip"] = tooltip.Text;
         }
         description.Add(entry);
      }
      return description.ToJsonString();
   }


   // The current values of the script's exposed fields, as an object in the scene's form.
   internal static string CaptureExposed(Script script) {
      var values = new JsonObject();
      foreach (FieldInfo field in GetExposedFields(script.GetType())) {
         values[field.Name] = MakeEntry(GetTypeTag(field.FieldType)!, ToJson(field.GetValue(script), field.FieldType, FieldForm.Scene));
      }
      return values.ToJsonString();
   }


   // Sets the script's exposed fields from a Script component's Fields (an object in the scene's
   // form), where the name and type tag both match. Values that do not match any field are left
   // alone: the component keeps them, and the editor shows them as stale.
   internal static void ApplyOverrides(Script script, string overrides) {
      if (JsonNode.Parse(overrides) is JsonObject fields) {
         SetFields(script, GetExposedFields(script.GetType()), fields, FieldForm.Scene);
      }
   }


   // Sets one exposed field from a value in the scene's form, { "type": ..., "value": ... }.
   // Returns whether the script has the field, with that type, and the value fits it.
   internal static bool SetExposedField(Script script, string name, string value) {
      FieldInfo? field = GetExposedFields(script.GetType()).Find(field => field.Name == name);
      if (field == null || JsonNode.Parse(value) is not JsonObject entry) {
         return false;
      }
      return TrySetField(script, field, entry, FieldForm.Scene);
   }


   // --- Shared ---

   private static JsonObject MakeEntry(string tag, JsonNode? value) {
      return new JsonObject {
         ["type"] = tag,
         ["value"] = value,
      };
   }


   private static void SetFields(Script script, List<FieldInfo> fields, JsonObject values, FieldForm form) {
      foreach (FieldInfo field in fields) {
         if (values[field.Name] is JsonObject entry) {
            TrySetField(script, field, entry, form);
         }
      }
   }


   private static bool TrySetField(Script script, FieldInfo field, JsonObject entry, FieldForm form) {
      string? tag = GetTypeTag(field.FieldType);
      if (tag == null || (string?)entry["type"] != tag) {
         return false;
      }
      try {
         if (TryFromJson(entry["value"], field.FieldType, form, out object? value)) {
            field.SetValue(script, value);
            return true;
         }
      } catch (Exception exception) when (exception is FormatException or InvalidOperationException or OverflowException) {
         // Left as it was.
      }
      return false;
   }


   // An instance of the class made only to read its fields' initial values, or null, reported, if
   // its constructor throws. It has no entity, and no context to reach the engine with. Classes
   // are described once each time the scripts are loaded, so this is reported once per build.
   private static object? MakeDefaultInstance(Type type) {
      try {
         return Activator.CreateInstance(type);
      } catch (Exception exception) {
         Exception cause = exception is TargetInvocationException { InnerException: Exception inner } ? inner : exception;
         Log.Warn($"The constructor of script {type.FullName} threw when making an instance to read its fields' defaults, so the editor shows them as 0, false or empty. Constructors run with no entity, before the engine API can be used: find entities in OnCreate instead. ({cause.GetType().Name}: {cause.Message})");
         return null;
      }
   }


   // The tag a field's type is saved under, or null if it cannot be.
   private static string? GetTypeTag(Type type) {
      if (GetListElementType(type) is Type elementType) {
         return GetElementTypeTag(elementType) is string elementTag ? elementTag + "[]" : null;
      }
      return GetElementTypeTag(type);
   }


   // For a list field, an array (T[]) or a List<T>, the type of its elements; otherwise null.
   private static Type? GetListElementType(Type type) {
      if (type.IsSZArray) {
         return type.GetElementType();
      }
      if (type.IsGenericType && type.GetGenericTypeDefinition() == typeof(List<>)) {
         return type.GetGenericArguments()[0];
      }
      return null;
   }


   // The tag of a type that is one value, not a list, or null if it cannot be saved.
   private static string? GetElementTypeTag(Type type) {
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
         _ when type == typeof(Prefab) => "Prefab",
         _ when type == typeof(Font) => "Font",
         _ when type == typeof(Texture) => "Texture",
         _ when type == typeof(Scene) => "Scene",
         _ when type == typeof(AudioClip) => "AudioClip",
         _ when type == typeof(Material) => "Material",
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
         _ when type == typeof(Entity) => entity,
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


   private static Entity? ToEntity(object value) {
      return value switch {
         Entity e => e,
         RigidBody view => view.Entity,
         CharacterController view => view.Entity,
         HingeJoint view => view.Entity,
         SliderJoint view => view.Entity,
         BallJoint view => view.Entity,
         FixedJoint view => view.Entity,
         DistanceJoint view => view.Entity,
         WheelJoint view => view.Entity,
         _ => null,
      };
   }


   private static JsonNode? ToJson(object? value, Type type, FieldForm form) {
      if (GetListElementType(type) is Type elementType) {
         if (value is not System.Collections.IList list) {
            return null;
         }
         var array = new JsonArray();
         foreach (object? element in list) {
            array.Add(ToJson(element, elementType, form));
         }
         return array;
      }
      if (value != null && ToEntity(value) is Entity entity) {
         return form == FieldForm.Reload ? JsonValue.Create(entity.Handle) : JsonValue.Create(EntityToId(entity));
      }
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
         Prefab prefab => AssetIdToJson(prefab.Id),
         Font font => AssetIdToJson(font.Id),
         Texture texture => AssetIdToJson(texture.Id),
         Scene scene => AssetIdToJson(scene.Id),
         AudioClip clip => AssetIdToJson(clip.Id),
         Material material => AssetIdToJson(material.Id),
         _ => throw new ArgumentException($"{type} cannot be saved as a script field"),
      };
   }


   private static bool TryFromJson(JsonNode? node, Type type, FieldForm form, out object? value) {
      value = null;
      if (GetListElementType(type) is Type elementType) {
         return TryListFromJson(node, type, elementType, form, out value);
      }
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
      if (type == typeof(Entity) || IsEntityView(type)) {
         var entity = new Entity(form == FieldForm.Reload ? (ulong)node : IdToEntity((string)node!));
         value = FromEntity(entity, type);
         return true;
      }
      if (type == typeof(Prefab) || type == typeof(Font) || type == typeof(Texture) || type == typeof(Scene) || type == typeof(AudioClip) || type == typeof(Material)) {
         string text = (string)node!;
         AssetId id = AssetId.Parse(text);
         value = type == typeof(Prefab) ? new Prefab(id) : type == typeof(Font) ? new Font(id) : type == typeof(Texture) ? new Texture(id) : type == typeof(AudioClip) ? new AudioClip(id) : type == typeof(Material) ? new Material(id) : new Scene(id);
         return text.Length == 0 || !id.IsNull;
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
         _ => null,
      };
      return value != null;
   }


   // A new array or List<T> holding the JSON array's elements, all of which must be readable as the
   // element type: one that is not (an enum value since removed, say) leaves the whole field as it
   // was, as a single value of the wrong type would. A null list stays null.
   private static bool TryListFromJson(JsonNode? node, Type type, Type elementType, FieldForm form, out object? value) {
      value = null;
      if (node == null) {
         return true;
      }
      if (node is not JsonArray array) {
         return false;
      }
      Array elements = Array.CreateInstance(elementType, array.Count);
      for (int i = 0; i < array.Count; ++i) {
         if (!TryFromJson(array[i], elementType, form, out object? element)) {
            return false;
         }
         elements.SetValue(element, i);
      }
      value = type.IsArray ? elements : Activator.CreateInstance(type, elements);
      return true;
   }


   // An entity's Id, as a scene file writes it: 16 hexadecimal digits, or "" for none. An entity
   // that has been destroyed has none.
   private static unsafe string EntityToId(Entity entity) {
      if (entity.IsNull) {
         return "";
      }
      ulong id = 0;
      if (Bootstrap.Native.GetEntityId(ScriptRuntime.RequireContext(), entity.Handle, &id) == 0 || id == 0) {
         return "";
      }
      return id.ToString("x16", CultureInfo.InvariantCulture);
   }


   // The script handle of the entity with an Id, or 0 if there is none (it was deleted since).
   private static unsafe ulong IdToEntity(string id) {
      if (id.Length == 0) {
         return 0;
      }
      ulong value = ulong.Parse(id, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture);
      return Bootstrap.Native.FindEntityById(ScriptRuntime.RequireContext(), value);
   }


   private static JsonNode AssetIdToJson(AssetId id) {
      return JsonValue.Create(id.IsNull ? "" : id.ToString());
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
