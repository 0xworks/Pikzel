#pragma once

#include "Pikzel/Core/FieldSerialization.h"
#include "PikzelContent/ContentEdit.h"

#include <string>
#include <string_view>
#include <vector>

// Looking at and changing material files (see MaterialFile.h).
//
// A material is one set of fields, so a target is just a field's name, as the file has it:
// "base_color". Fields are worked on as the file's JSON, as a material is not described with
// FieldDescriptions. ParseMaterialSource says whether a value will do, and DescribeMaterialFields
// what fields there are, so nothing here has to be told of a new one.
namespace Pikzel {

struct ContentLookup;
struct MaterialAsset;

// The keys of a material file that are not fields of a material, nor its format or version. Loading
// ignores them, and saving would lose them.
std::vector<std::string> FindUnknownMaterialFields(const Json& file);

// The fields that differ from their defaults, a line for each. Textures are given as their ids.
std::string OutlineMaterial(const MaterialAsset& material);

// The field the target names, as a line of JSON. Throws std::runtime_error if there is none.
std::string QueryMaterial(const MaterialAsset& material, const ContentTarget& target);

// Sets a field, or for Remove, puts it back to its default. Returns the field, as QueryMaterial does.
// Throws std::runtime_error, leaving the material as it was, if there is no such field, the value is
// not one it can have, or the edit is an Add: a material always has all of its fields.
std::string ApplyMaterialEdit(MaterialAsset& material, const ContentEdit& edit, const ContentLookup& lookup);

// The fields a material can have, with their types, defaults and limits.
Json DescribeMaterial();

}
