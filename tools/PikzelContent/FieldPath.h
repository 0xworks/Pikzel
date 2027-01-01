#pragma once

#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Id.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Reading and changing one described field (see Pikzel/Core/Reflection.h), or part of one, by name.
//
// Values are the JSON that files hold, so what is read is what is saved, and every FieldType is
// covered by the code that reads and writes files. Within a field that holds several values, a path
// says which: a name in a map ("inputs.Speed"), or an index in a list, and a field of that element
// ("materials.0.material"). Paths here are what comes after the field's own name.
namespace Pikzel {

struct ContentLookup;
struct FieldDescription;

// What text given for a value is read against.
struct ValueContext {
   const ContentLookup& lookup;
   // The Id of the entity text names, for a field that refers to one. Throws std::runtime_error if
   // there is no such entity. Null where there are no entities.
   std::function<Id(std::string_view text)> resolveEntity;
   // The type of asset wanted by a field whose description does not say. May be empty.
   std::string_view assetType;
   // What the file's paths are relative to.
   std::filesystem::path baseDirectory;
};

// A target of a command: what in the file to look at or change.
//
//    Player                      an entity, by name or by Id
//    Player:Light                a component of it
//    Player:Light.intensity      a field of that, which may go on into the field, as above
//
// A graph's nodes have fields but no components: "Locomotion/Walk:speed" (see GraphContent.h).
struct ContentTarget {
   std::string text;
   std::string owner;
   // What follows the colon, or empty.
   std::string member;

   // member up to its first dot, and after it.
   std::string_view GetFirst() const;
   std::string_view GetRest() const;
};

// Splits text at its last colon, as an owner's name may hold one, and the rest cannot.
ContentTarget ParseTarget(std::string_view text);

// The value of the field of object, or of the part of it at path. Nothing if there is none: an
// optional that is not set, a name the map does not hold, or an index past the list's end. what
// names the field in errors.
std::optional<Json> ReadFieldAt(const FieldDescription& field, const void* object, std::string_view path, std::string_view what, const std::filesystem::path& baseDirectory);

// Sets the field of object, or the part of it at path, to the value text says. Text, names and
// paths are taken as they are, an asset or entity by any name it has (or "none"), a vector with or
// without its brackets, and anything else is JSON, in which assets and entities may be named too.
// Setting the element after a list's last adds one.
// Throws std::runtime_error, naming what, if text is not such a value.
void SetFieldAt(const FieldDescription& field, void* object, std::string_view path, std::string_view text, std::string_view what, const ValueContext& context);

// Puts the field of object back to its value in defaults, an object of the same type; or removes
// the entry of a map, or the element of a list, at path.
void ResetFieldAt(const FieldDescription& field, void* object, const void* defaults, std::string_view path, std::string_view what, const std::filesystem::path& baseDirectory);

// JSON for text given on the command line for a value that is not text itself. A list of numbers
// may leave out its brackets, which shells give meanings of their own. Discarded if it is not JSON.
Json ParseLooseJson(std::string_view text);

// The names in a list of them: a JSON array of strings, or names with commas between them, which is
// easier to type but no use for a name with a comma in it. Empty, or "none", is an empty list.
std::vector<std::string> ParseNameList(std::string_view text);

// The keys in value, a saved value of the field, that the field's description does not have, such as
// "MeshInstance.materials[0].matrial". Loading ignores them.
std::vector<std::string> FindUnknownKeys(const FieldDescription& field, const Json& value, std::string_view what);

// The names of the fields that are saved, for saying what there is: "type, color, intensity".
std::string ListFieldNames(const std::vector<FieldDescription>& fields);

}
