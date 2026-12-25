#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Reading and writing described fields (see Reflection.h) as JSON, shared by every file format
// whose contents are described structs: scenes, and node graphs.
//
// Each FieldType has one way of being saved, and it is written here once. A component's light
// intensity and a graph node's blend weight are both Floats, and both save the same way.
//
// This header is internal to the engine library. nlohmann/json is a private dependency of
// Pikzel (programs linking the engine do not get its include path), so the header is included
// from the library's own .cpp files, and from no public header other than GraphMigration.h.
// Public headers such as SceneSerializer.h deal in text and paths, and keep JSON types out of
// the engine's interface. Migrations are the exception: they rewrite saved JSON, so code that
// registers them links nlohmann_json::nlohmann_json itself.
namespace Pikzel {

struct FieldDescription;

// nlohmann::json configured for the engine's files:
//  - ordered_map keeps an object's keys in the order they were added, so files list "id",
//    "parent" and "components" in that order rather than alphabetically.
//  - Numbers with a fraction are stored as float rather than double. Everything the engine
//    saves is single precision, and the writer prints the shortest text that reads back as the
//    same value of the number type. With float, 0.1f is written as 0.1; with double, it would
//    be written as 0.10000000149011612, the exact value of the nearest float.
using Json = nlohmann::basic_json<nlohmann::ordered_map, std::vector, std::string, bool, std::int64_t, std::uint64_t, float>;

// Reading values
//
// Each Read function checks the type of what it is given and throws a std::runtime_error
// naming the value, so that a mistake in a hand-edited file produces a message that says
// where it is. nlohmann's own accessors would throw too, but with messages that do not say
// which value was wrong. what names the value, such as "Light.intensity".
float ReadFloat(const Json& value, std::string_view what);
uint32_t ReadUint32(const Json& value, std::string_view what);
const std::string& ReadString(const Json& value, std::string_view what);
void RequireObject(const Json& value, std::string_view what);

// The value of one field of object (an instance of the struct the field belongs to), as JSON.
// Paths are written relative to baseDirectory, the directory of the file being written, so that
// a project can be moved; an empty baseDirectory writes them as they are. An OptionalFloat must
// hold a value: callers leave absent ones out of the file (see IsFieldValueAbsent).
//
// JSON has no way of writing infinities or NaN, and nlohmann would write null, which does not read
// back as a number. Files hold instead the nearest number that does: the largest float for an
// infinity, 0 for NaN, and no rotation for a quaternion that is not one. That loses the least:
// failing would lose everything else being saved over one bad number, and leaving the field out
// would lose a vector's or a list's good numbers with the bad one. If isReplaced is given, it is
// set if any number was replaced (and otherwise left as it is), so that the caller can report it.
Json WriteField(const FieldDescription& field, const void* object, const std::filesystem::path& baseDirectory, bool* isReplaced = nullptr);

// A number as WriteField writes a Float, for numbers in files that are not fields.
Json WriteFloat(float value, bool* isReplaced = nullptr);

// Reads value into the field of object. Throws a std::runtime_error, naming the field by what,
// if the value is not of the field's type.
void ReadField(const FieldDescription& field, const Json& value, void* object, std::string_view what, const std::filesystem::path& baseDirectory);

// Whether the field of object has nothing to save, and is left out of the file: an OptionalFloat
// that is not set, or an empty JsonObject. Reading a file without it gives the same value back.
bool IsFieldValueAbsent(const FieldDescription& field, const void* object);

}
