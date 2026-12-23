#pragma once

#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Id.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// Script fields on the native side: what a script class exposes to the editor, and the values a
// Script component saves for them (see "Script fields" in docs/Scripting.md).
//
// The managed side decides which fields a class exposes, and reports them, with their types and
// defaults, when the game's scripts are loaded (ScriptHost::GetScriptClassDescriptions). A Script
// component keeps only the values that differ from those defaults, in its Fields, as the text of
// a JSON object in the same format hot reload carries fields in:
//
//    { "Speed": { "type": "float", "value": 2.5 }, "Target": { "type": "Entity", "value": "00c0ffee12345678" } }
//
// Each value is tagged with its type ("float", "Vector3", "enum", "Entity", "RigidBody", and so
// on: ScriptFieldType), with "[]" after it for a list of them ("Scene[]"), whose value is a JSON
// array. An entity is written as its Id, as scene files write Ids everywhere else,
// or "" for none, and a prefab as its asset id, likewise. These functions read and change that text for the editor without disturbing
// entries they cannot read: a value for a field the class no longer has, or has with another
// type, stays in the component, and the editor shows it as stale, until someone removes it.
namespace Pikzel {

// See Asset/AssetTypes.h.
enum class AssetType : uint8_t;

// The types a script field can have, by the tag the JSON format gives each.
enum class ScriptFieldType {
   Bool,                // "bool"
   Int,                 // "int": 32-bit
   Uint,                // "uint"
   Long,                // "long": 64-bit
   Ulong,               // "ulong"
   Float,               // "float"
   Double,              // "double"
   String,              // "string"
   Vector2,             // "Vector2"
   Vector3,             // "Vector3"
   Vector4,             // "Vector4"
   Quaternion,          // "Quaternion": x, y, z, w
   Enum,                // "enum": a value of a C# enum, by name
   Entity,              // "Entity"
   RigidBody,           // the physics views of an entity, each tagged with its C# type's name:
   CharacterController, // a field holding one is saved as the entity it is a view of
   HingeJoint,
   SliderJoint,
   BallJoint,
   FixedJoint,
   DistanceJoint,
   WheelJoint,
   Prefab,    // "Prefab": a prefab asset (Pikzel.Prefab), by its asset id
   Font,      // "Font": a font asset (Pikzel.Font), by its asset id
   Texture,   // "Texture": a texture asset (Pikzel.Texture), by its asset id
   Scene,     // "Scene": a scene asset (Pikzel.Scene), by its asset id
   AudioClip, // "AudioClip": an audio clip asset (Pikzel.AudioClip), by its asset id
   Material,  // "Material": a material asset (Pikzel.Material), by its asset id
};

// Whether fields of the type name an asset (a Guid value), and the type of asset they name.
bool IsScriptAssetFieldType(ScriptFieldType type);
AssetType GetScriptAssetFieldType(ScriptFieldType type);

std::string_view GetScriptFieldTag(ScriptFieldType type);
std::optional<ScriptFieldType> FindScriptFieldType(std::string_view tag);

// A field's full tag: its type's, with "[]" after it for a list ("Scene[]").
std::string MakeScriptFieldTag(ScriptFieldType type, bool isList);

// A full tag split into the type of its values and whether it is a list of them. Nothing if the
// type is not one this engine knows.
struct ScriptFieldTag {
   ScriptFieldType type = ScriptFieldType::Float;
   bool isList = false;
};
std::optional<ScriptFieldTag> ParseScriptFieldTag(std::string_view tag);

// Whether a field of the type holds an entity: Entity, or one of the physics views of one.
bool IsScriptEntityType(ScriptFieldType type);

// For a physics view, the name of the component its entity must have to be of use ("RigidBody",
// "HingeJoint", and so on), as the ComponentRegistry names it. Empty for every other type.
std::string_view GetScriptViewComponent(ScriptFieldType type);

// A field's value. Which alternative it holds follows from the type: bool for Bool; int64_t for
// Int and Long; uint64_t for Uint and Ulong; double for Float and Double; std::string for String
// and Enum; four floats for the vectors and Quaternion (unused ones zero); an Id for Entity and
// the physics views; a Guid, the asset's id, for Prefab, Font, Texture, Scene, AudioClip and
// Material.
using ScriptValue = std::variant<bool, int64_t, uint64_t, double, std::string, std::array<float, 4>, Id, Guid>;

// A field's value: one value of its type, or, for a list (a C# array or List<T>), any number of
// them, in items. A list's value is unused, and a single value's items empty.
struct ScriptFieldValue {
   ScriptFieldType type = ScriptFieldType::Float;
   ScriptValue value = 0.0;
   bool isList = false;
   std::vector<ScriptValue> items;

   bool operator==(const ScriptFieldValue&) const = default;
};

// The value a field of the type has with nothing set: zero, false, empty, the identity rotation,
// no entity, no prefab.
ScriptFieldValue MakeDefaultScriptFieldValue(ScriptFieldType type);

// One entry of a Script component's Fields: a field's name, and its value as saved.
struct ScriptFieldEntry {
   std::string name;
   // The type tag as saved, which may be one this engine does not know.
   std::string tag;
   // The value, unless the tag is unknown or the value is not one of its type.
   std::optional<ScriptFieldValue> value;
   // The saved value as JSON, for showing one that cannot be read.
   std::string text;
};

// The entries of a Script component's Fields (or of a script instance's live values, which are
// in the same format), sorted by name. Empty text is no entries. Returns nothing if the text is
// not a JSON object.
std::optional<std::vector<ScriptFieldEntry>> ReadScriptFields(std::string_view fields);

// One value as the format writes it: {"type": ..., "value": ...}. A float is written as the
// shortest text that reads back as the same float, as C# writes it.
std::string WriteScriptFieldValue(const ScriptFieldValue& value);

// Fields with name's entry set to value, or removed. Every other entry is kept as it is. An
// object left with no entries is written as empty text, which the scene file leaves out. Fields
// that is not a JSON object is returned unchanged.
std::string SetScriptField(std::string_view fields, std::string_view name, const ScriptFieldValue& value);
std::string RemoveScriptField(std::string_view fields, std::string_view name);

// One field a script class exposes.
struct ScriptFieldDescription {
   // As named in C#, and as the Fields entries are keyed.
   std::string name;
   // For people: "Walk Speed" for WalkSpeed or _walkSpeed.
   std::string label;
   // For a list, the type of its elements.
   ScriptFieldType type = ScriptFieldType::Float;
   bool isList = false;
   // What the class's constructor and field initialisers give it.
   ScriptFieldValue defaultValue;
   // For an Enum, or a list of one: the names of its values, in the order C# lists them.
   std::vector<std::string> enumValues;
   // From [Range(min, max)], for each element of a list: min == max means none.
   float min = 0.0f;
   float max = 0.0f;
   // From [Units]: shown after a number's value, or each of a vector's. Empty for none.
   std::string units;
   // From [Tooltip].
   std::string tooltip;

   // Whether a saved entry is a value for this field, which the instance takes: the same type,
   // readable, both lists or both not, and for an enum, the names of its values. Otherwise the instance keeps its
   // default, and the entry is stale.
   bool Accepts(const ScriptFieldEntry& entry) const;
};

// A script class, and the fields it exposes, in the order the class declares them.
struct ScriptClassDescription {
   // The class's full name: "Sandbox.Coin".
   std::string name;
   std::vector<ScriptFieldDescription> fields;

   const ScriptFieldDescription* FindField(std::string_view fieldName) const;
};

// A class's description from the JSON the managed side reports for it (see
// ManagedApi::getScriptClasses). A field whose type or default cannot be read is left out, and
// logged.
ScriptClassDescription ParseScriptClassDescription(std::string className, std::string_view fields);

}
