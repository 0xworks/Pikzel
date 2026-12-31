#include "PikzelContent/MaterialContent.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "PikzelAssetPipeline/MaterialFile.h"
#include "PikzelContent/ContentLookup.h"
#include "PikzelContent/FieldPath.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

namespace Pikzel {

namespace {

std::string_view
GetTypeName(const MaterialFieldType type) {
   switch (type) {
      case MaterialFieldType::Bool:
         return "Bool";
      case MaterialFieldType::Uint:
         return "Uint32";
      case MaterialFieldType::Float:
         return "Float";
      case MaterialFieldType::Color:
         return "Color";
      case MaterialFieldType::Texture:
         return "Texture";
      case MaterialFieldType::Choice:
         return "Enum";
   }
   return {};
}


// The file that holds the material, which has every field.
Json
WriteMaterial(const MaterialAsset& material) {
   return Json::parse(WriteMaterialSource(material));
}


MaterialFieldDescription
FindMaterialField(const std::string_view name) {
   const std::vector<MaterialFieldDescription> fields = DescribeMaterialFields();
   const auto found = std::ranges::find(fields, name, &MaterialFieldDescription::name);
   if (found == fields.end()) {
      std::string names;
      for (const MaterialFieldDescription& field : fields) {
         names += std::format("{}{}", names.empty() ? "" : ", ", field.name);
      }
      throw std::runtime_error(std::format("a material has no field '{}', only: {}", name, names));
   }
   return *found;
}


Json
ParseMaterialValue(const MaterialFieldDescription& field, const std::string& text, const ContentLookup& lookup) {
   if (field.type == MaterialFieldType::Texture) {
      return text.empty() || text == "none" ? std::string() : std::format("{}", ResolveAsset(lookup, text, GetAssetTypeName(AssetType::Texture)).id);
   }
   if (field.type == MaterialFieldType::Choice) {
      return text;
   }
   Json value = ParseLooseJson(text);
   if (value.is_discarded()) {
      throw std::runtime_error(std::format("'{}' is a {}, which '{}' is not", field.name, GetTypeName(field.type), text));
   }
   return value;
}

}


std::vector<std::string>
FindUnknownMaterialFields(const Json& file) {
   std::vector<std::string> unknown;
   if (!file.is_object()) {
      return unknown;
   }
   const std::vector<MaterialFieldDescription> fields = DescribeMaterialFields();
   for (const auto& [key, value] : file.items()) {
      if (key != "format" && key != "version" && !std::ranges::contains(fields, key, &MaterialFieldDescription::name)) {
         unknown.push_back(key);
      }
   }
   return unknown;
}


std::string
OutlineMaterial(const MaterialAsset& material) {
   const Json file = WriteMaterial(material);
   const Json defaults = WriteMaterial({});
   std::string outline = "material\n";
   for (const MaterialFieldDescription& field : DescribeMaterialFields()) {
      if (file.contains(field.name) && file[field.name] != defaults[field.name]) {
         outline += std::format("   {}  {}\n", field.name, file[field.name].dump());
      }
   }
   return outline;
}


std::string
QueryMaterial(const MaterialAsset& material, const ContentTarget& target) {
   const Json file = WriteMaterial(material);
   const std::string name = FindMaterialField(target.text).name;
   return Json{{name, file.at(name)}}.dump() + "\n";
}


std::string
ApplyMaterialEdit(MaterialAsset& material, const ContentEdit& edit, const ContentLookup& lookup) {
   const MaterialFieldDescription field = FindMaterialField(edit.target.text);
   if (edit.kind == ContentEdit::Kind::Add) {
      throw std::runtime_error(std::format("nothing can be added to a material, which always has all of its fields. Set '{}' instead", field.name));
   }
   Json file = WriteMaterial(material);
   if (edit.kind == ContentEdit::Kind::Set) {
      file[field.name] = ParseMaterialValue(field, edit.value, lookup);
   } else {
      // What is left out of a file has its default.
      file.erase(field.name);
   }
   const std::string name = material.name;
   material = ParseMaterialSource(file.dump());
   material.name = name;
   return QueryMaterial(material, edit.target);
}


Json
DescribeMaterial() {
   const Json defaults = WriteMaterial({});
   Json fields = Json::array();
   for (const MaterialFieldDescription& field : DescribeMaterialFields()) {
      Json json = {{"name", field.name}, {"type", GetTypeName(field.type)}, {"default", defaults.at(field.name)}};
      if (std::isfinite(field.min)) {
         json[field.isAboveMin ? "above" : "min"] = field.min;
      }
      if (std::isfinite(field.max)) {
         json["max"] = field.max;
      }
      if (!field.choices.empty()) {
         json["values"] = field.choices;
      }
      fields.push_back(std::move(json));
   }
   return {{"file", "material"}, {"fields", std::move(fields)}};
}

}
