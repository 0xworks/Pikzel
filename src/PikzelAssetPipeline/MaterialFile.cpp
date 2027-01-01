#include "PikzelAssetPipeline/MaterialFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JsonNumbers.h"
#include "Pikzel/Core/JsonText.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

using Json = nlohmann::ordered_json;

constexpr std::string_view s_Format = "Pikzel Material";
constexpr int64_t s_Version = 2;

constexpr std::array<std::string_view, 3> s_AlphaModeNames = {"Opaque", "Mask", "Blend"};
constexpr std::array<std::string_view, 2> s_GridSpaceNames = {"World", "Object"};

// The most a grid's cells can be subdivided, and the sharpest blend between its projections:
// beyond these the finer lines merge into a flat tone, and the blend is as sharp as it gets.
constexpr uint32_t s_MaxGridSubdivisions = 1000;
constexpr float s_MaxGridBlendSharpness = 100.0f;

constexpr float s_Unlimited = std::numeric_limits<float>::infinity();


// A float as the double with the shortest decimal form that reads back as the same float, so that
// 0.8f is written as 0.8 rather than as the double it widens to, 0.800000011920929.
double
ToJsonNumber(const float value) {
   const std::string text = std::format("{}", value);
   double number = value;
   std::from_chars(text.data(), text.data() + text.size(), number);
   return number;
}


template<std::size_t N>
Json
ToJsonNumbers(const std::array<float, N>& values) {
   Json array = Json::array();
   for (const float value : values) {
      array.push_back(ToJsonNumber(value));
   }
   return array;
}


std::string
WriteTexture(const std::optional<AssetId>& texture) {
   return texture ? std::format("{}", *texture) : std::string();
}


// Reads the fields of a material file, each checked as it is read, so that an error names the
// field it is in. A field that is missing keeps the value the material already has. If given
// descriptions, it adds one of each field it is asked for, whether or not it is there.
class MaterialReader {
public:
   explicit MaterialReader(const Json& json, std::vector<MaterialFieldDescription>* const descriptions = nullptr)
   : m_Json(json)
   , m_Descriptions(descriptions) {}

   void ReadFloat(const std::string_view key, float& value, const float min, const float max) const {
      Describe({.name = std::string(key), .type = MaterialFieldType::Float, .min = min, .max = max});
      const auto found = m_Json.find(key);
      if (found == m_Json.end()) {
         return;
      }
      if (!found->is_number()) {
         throw std::runtime_error(std::format("'{}' must be a number", key));
      }
      CheckRange(key, found->get<float>(), min, max);
      value = found->get<float>();
   }

   // A value that must be above 0, such as an index of refraction (an index below 1 is valid:
   // a surface less dense than its surroundings) or a size.
   void ReadPositiveFloat(const std::string_view key, float& value) const {
      float read = value;
      ReadFloat(key, read, 0.0f, s_Unlimited);
      if (m_Descriptions != nullptr) {
         m_Descriptions->back().isAboveMin = true;
      }
      if (read <= 0.0f) {
         throw std::runtime_error(std::format("'{}' has {}, which must be above 0", key, read));
      }
      value = read;
   }

   template<std::size_t N>
   void ReadColor(const std::string_view key, std::array<float, N>& color, const float max) const {
      Describe({.name = std::string(key), .type = MaterialFieldType::Color, .min = 0.0f, .max = max});
      const auto found = m_Json.find(key);
      if (found == m_Json.end()) {
         return;
      }
      if (!found->is_array() || found->size() != N || !std::ranges::all_of(*found, &Json::is_number)) {
         throw std::runtime_error(std::format("'{}' must be an array of {} numbers", key, N));
      }
      for (std::size_t i = 0; i < N; ++i) {
         CheckRange(key, (*found)[i].template get<float>(), 0.0f, max);
         color[i] = (*found)[i].template get<float>();
      }
   }

   void ReadTexture(const std::string_view key, std::optional<AssetId>& texture) const {
      Describe({.name = std::string(key), .type = MaterialFieldType::Texture});
      const auto found = m_Json.find(key);
      if (found == m_Json.end()) {
         return;
      }
      if (!found->is_string()) {
         throw std::runtime_error(std::format("'{}' must be a texture's id, or empty for none", key));
      }
      const std::string text = found->get<std::string>();
      if (text.empty()) {
         texture.reset();
         return;
      }
      const std::optional<Guid> id = ParseGuid(text);
      if (!id || id->IsNull()) {
         throw std::runtime_error(std::format("'{}' is '{}', which is not a texture's id", key, text));
      }
      texture = *id;
   }

   void ReadUint(const std::string_view key, uint32_t& value, const uint32_t min, const uint32_t max) const {
      Describe({.name = std::string(key), .type = MaterialFieldType::Uint, .min = static_cast<float>(min), .max = static_cast<float>(max)});
      const auto found = m_Json.find(key);
      if (found == m_Json.end()) {
         return;
      }
      if (!found->is_number_integer() || found->get<int64_t>() < min || found->get<int64_t>() > max) {
         throw std::runtime_error(std::format("'{}' has {}, which must be a whole number from {} to {}", key, found->dump(), min, max));
      }
      value = static_cast<uint32_t>(found->get<int64_t>());
   }

   // An enumerator, written as its name: names[i] is the name of the enumerator whose value is i.
   template<typename Enum, std::size_t N>
   void ReadChoice(const std::string_view key, const std::array<std::string_view, N>& names, Enum& value) const {
      Describe({.name = std::string(key), .type = MaterialFieldType::Choice, .choices = {names.begin(), names.end()}});
      const auto found = m_Json.find(key);
      if (found == m_Json.end()) {
         return;
      }
      const std::string name = found->is_string() ? found->get<std::string>() : found->dump();
      const auto known = std::ranges::find(names, name);
      if (known == names.end()) {
         std::string choices;
         for (std::size_t i = 0; i < N; ++i) {
            choices += std::format("{}{}", i == 0 ? "" : (i == N - 1 ? " or " : ", "), names[i]);
         }
         throw std::runtime_error(std::format("'{}' is '{}', which must be {}", key, name, choices));
      }
      value = static_cast<Enum>(known - names.begin());
   }

   void ReadBool(const std::string_view key, bool& value) const {
      Describe({.name = std::string(key), .type = MaterialFieldType::Bool});
      const auto found = m_Json.find(key);
      if (found == m_Json.end()) {
         return;
      }
      if (!found->is_boolean()) {
         throw std::runtime_error(std::format("'{}' must be true or false", key));
      }
      value = found->get<bool>();
   }

private:
   static void CheckRange(const std::string_view key, const float value, const float min, const float max) {
      // Written so that NaN fails too.
      if (!(value >= min && value <= max)) {
         throw std::runtime_error(max == s_Unlimited ? std::format("'{}' has {}, which must be at least {}", key, value, min) : std::format("'{}' has {}, which must be from {} to {}", key, value, min, max));
      }
   }

   void Describe(MaterialFieldDescription description) const {
      if (m_Descriptions != nullptr) {
         m_Descriptions->push_back(std::move(description));
      }
   }

   const Json& m_Json;
   std::vector<MaterialFieldDescription>* m_Descriptions = nullptr;
};


// The ranges are OpenPBR's hard ranges. Most values are 0 to 1, but a specular weight above 1
// is allowed (the renderer limits the reflectance it gives to 1), and so is an emission color
// above 1, for brighter emission without a larger luminance. The index of refraction must be
// above 0; below 1 describes a surface less dense than its surroundings, such as an air bubble
// in water. The normal scales only stretch the normals' x and y, and the tangent rotation is an
// angle, so any value is valid for them.
//
// The grid fields describe the engine's procedural grid pattern (see MaterialGrid), which is not
// part of OpenPBR. Its sizes and widths are in metres; a cell must have a size, but a line may
// have no width, which hides it.
//
// The coat, fuzz, thin film, anisotropy and transmission fields, the thickness and the grid were
// added to version 2 rather than starting version 3: each is optional, and its default leaves its layer
// out, so every version 2 file written before them still means exactly what it did. A new
// version is for a change that would make old files read differently.
void
ReadFields(const MaterialReader& reader, MaterialAsset& material) {
   reader.ReadFloat("base_weight", material.baseWeight, 0.0f, 1.0f);
   reader.ReadColor("base_color", material.baseColor, 1.0f);
   reader.ReadFloat("base_metalness", material.baseMetalness, 0.0f, 1.0f);
   reader.ReadFloat("base_diffuse_roughness", material.baseDiffuseRoughness, 0.0f, 1.0f);
   reader.ReadTexture("base_color_texture", material.baseColorTexture);
   reader.ReadTexture("metalness_roughness_texture", material.metalnessRoughnessTexture);
   reader.ReadFloat("specular_weight", material.specularWeight, 0.0f, s_Unlimited);
   reader.ReadColor("specular_color", material.specularColor, 1.0f);
   reader.ReadFloat("specular_roughness", material.specularRoughness, 0.0f, 1.0f);
   reader.ReadPositiveFloat("specular_ior", material.specularIor);
   reader.ReadTexture("specular_weight_texture", material.specularWeightTexture);
   reader.ReadTexture("specular_color_texture", material.specularColorTexture);
   reader.ReadFloat("specular_roughness_anisotropy", material.specularRoughnessAnisotropy, 0.0f, 1.0f);
   reader.ReadTexture("specular_roughness_anisotropy_texture", material.specularAnisotropyTexture);
   reader.ReadFloat("transmission_weight", material.transmissionWeight, 0.0f, 1.0f);
   reader.ReadColor("transmission_color", material.transmissionColor, 1.0f);
   reader.ReadFloat("transmission_depth", material.transmissionDepth, 0.0f, s_Unlimited);
   reader.ReadTexture("transmission_weight_texture", material.transmissionWeightTexture);
   reader.ReadFloat("coat_weight", material.coatWeight, 0.0f, 1.0f);
   reader.ReadColor("coat_color", material.coatColor, 1.0f);
   reader.ReadFloat("coat_roughness", material.coatRoughness, 0.0f, 1.0f);
   reader.ReadPositiveFloat("coat_ior", material.coatIor);
   reader.ReadFloat("coat_darkening", material.coatDarkening, 0.0f, 1.0f);
   reader.ReadTexture("coat_weight_texture", material.coatWeightTexture);
   reader.ReadTexture("coat_roughness_texture", material.coatRoughnessTexture);
   reader.ReadFloat("fuzz_weight", material.fuzzWeight, 0.0f, 1.0f);
   reader.ReadColor("fuzz_color", material.fuzzColor, 1.0f);
   reader.ReadFloat("fuzz_roughness", material.fuzzRoughness, 0.0f, 1.0f);
   reader.ReadTexture("fuzz_color_texture", material.fuzzColorTexture);
   reader.ReadTexture("fuzz_roughness_texture", material.fuzzRoughnessTexture);
   reader.ReadFloat("emission_luminance", material.emissionLuminance, 0.0f, s_Unlimited);
   reader.ReadColor("emission_color", material.emissionColor, s_Unlimited);
   reader.ReadTexture("emission_color_texture", material.emissionColorTexture);
   reader.ReadFloat("geometry_opacity", material.geometryOpacity, 0.0f, 1.0f);
   reader.ReadBool("geometry_thin_walled", material.isThinWalled);
   reader.ReadTexture("geometry_normal_texture", material.normalTexture);
   reader.ReadFloat("normal_scale", material.normalScale, -s_Unlimited, s_Unlimited);
   reader.ReadTexture("geometry_coat_normal_texture", material.coatNormalTexture);
   reader.ReadFloat("coat_normal_scale", material.coatNormalScale, -s_Unlimited, s_Unlimited);
   reader.ReadFloat("geometry_tangent_rotation", material.tangentRotation, -s_Unlimited, s_Unlimited);
   reader.ReadFloat("thin_film_weight", material.thinFilmWeight, 0.0f, 1.0f);
   reader.ReadFloat("thin_film_thickness", material.thinFilmThickness, 0.0f, s_Unlimited);
   reader.ReadPositiveFloat("thin_film_ior", material.thinFilmIor);
   reader.ReadTexture("thin_film_weight_texture", material.thinFilmWeightTexture);
   reader.ReadTexture("thin_film_thickness_texture", material.thinFilmThicknessTexture);
   reader.ReadFloat("thin_film_thickness_texture_min", material.thinFilmThicknessMin, 0.0f, s_Unlimited);
   reader.ReadTexture("occlusion_texture", material.occlusionTexture);
   reader.ReadFloat("occlusion_strength", material.occlusionStrength, 0.0f, 1.0f);
   reader.ReadFloat("thickness", material.transmissionThickness, 0.0f, s_Unlimited);
   reader.ReadTexture("thickness_texture", material.transmissionThicknessTexture);
   reader.ReadChoice("alpha_mode", s_AlphaModeNames, material.alphaMode);
   reader.ReadFloat("alpha_cutoff", material.alphaCutoff, 0.0f, 1.0f);
   reader.ReadBool("double_sided", material.isDoubleSided);
   MaterialGrid& grid = material.grid;
   reader.ReadBool("grid_enabled", grid.isEnabled);
   reader.ReadChoice("grid_space", s_GridSpaceNames, grid.space);
   reader.ReadPositiveFloat("grid_cell_size", grid.cellSize);
   reader.ReadFloat("grid_line_width", grid.lineWidth, 0.0f, s_Unlimited);
   reader.ReadColor("grid_line_color", grid.lineColor, 1.0f);
   reader.ReadUint("grid_subdivisions", grid.subdivisions, 1, s_MaxGridSubdivisions);
   reader.ReadFloat("grid_secondary_line_width", grid.secondaryLineWidth, 0.0f, s_Unlimited);
   reader.ReadFloat("grid_secondary_strength", grid.secondaryStrength, 0.0f, 1.0f);
   reader.ReadFloat("grid_checker_strength", grid.checkerStrength, 0.0f, 1.0f);
   reader.ReadColor("grid_floor_color", grid.floorColor, 1.0f);
   reader.ReadColor("grid_wall_color", grid.wallColor, 1.0f);
   reader.ReadFloat("grid_blend_sharpness", grid.blendSharpness, 1.0f, s_MaxGridBlendSharpness);
}


// Whether a material file can hold value for the field key: whether it is in the field's range.
bool
IsReadable(const std::string& key, const Json& value) {
   try {
      ParseMaterialSource(Json{{"format", s_Format}, {"version", s_Version}, {key, value}}.dump());
      return true;
   } catch (const std::runtime_error&) {
      return false;
   }
}

}


std::string
WriteMaterialSource(const MaterialAsset& material) {
   Json json = {
      {"format", s_Format},
      {"version", s_Version},
      {"base_weight", ToJsonNumber(material.baseWeight)},
      {"base_color", ToJsonNumbers(material.baseColor)},
      {"base_metalness", ToJsonNumber(material.baseMetalness)},
      {"base_diffuse_roughness", ToJsonNumber(material.baseDiffuseRoughness)},
      {"base_color_texture", WriteTexture(material.baseColorTexture)},
      {"metalness_roughness_texture", WriteTexture(material.metalnessRoughnessTexture)},
      {"specular_weight", ToJsonNumber(material.specularWeight)},
      {"specular_color", ToJsonNumbers(material.specularColor)},
      {"specular_roughness", ToJsonNumber(material.specularRoughness)},
      {"specular_ior", ToJsonNumber(material.specularIor)},
      {"specular_weight_texture", WriteTexture(material.specularWeightTexture)},
      {"specular_color_texture", WriteTexture(material.specularColorTexture)},
      {"specular_roughness_anisotropy", ToJsonNumber(material.specularRoughnessAnisotropy)},
      {"specular_roughness_anisotropy_texture", WriteTexture(material.specularAnisotropyTexture)},
      {"transmission_weight", ToJsonNumber(material.transmissionWeight)},
      {"transmission_color", ToJsonNumbers(material.transmissionColor)},
      {"transmission_depth", ToJsonNumber(material.transmissionDepth)},
      {"transmission_weight_texture", WriteTexture(material.transmissionWeightTexture)},
      {"coat_weight", ToJsonNumber(material.coatWeight)},
      {"coat_color", ToJsonNumbers(material.coatColor)},
      {"coat_roughness", ToJsonNumber(material.coatRoughness)},
      {"coat_ior", ToJsonNumber(material.coatIor)},
      {"coat_darkening", ToJsonNumber(material.coatDarkening)},
      {"coat_weight_texture", WriteTexture(material.coatWeightTexture)},
      {"coat_roughness_texture", WriteTexture(material.coatRoughnessTexture)},
      {"fuzz_weight", ToJsonNumber(material.fuzzWeight)},
      {"fuzz_color", ToJsonNumbers(material.fuzzColor)},
      {"fuzz_roughness", ToJsonNumber(material.fuzzRoughness)},
      {"fuzz_color_texture", WriteTexture(material.fuzzColorTexture)},
      {"fuzz_roughness_texture", WriteTexture(material.fuzzRoughnessTexture)},
      {"emission_luminance", ToJsonNumber(material.emissionLuminance)},
      {"emission_color", ToJsonNumbers(material.emissionColor)},
      {"emission_color_texture", WriteTexture(material.emissionColorTexture)},
      {"geometry_opacity", ToJsonNumber(material.geometryOpacity)},
      {"geometry_thin_walled", material.isThinWalled},
      {"geometry_normal_texture", WriteTexture(material.normalTexture)},
      {"normal_scale", ToJsonNumber(material.normalScale)},
      {"geometry_coat_normal_texture", WriteTexture(material.coatNormalTexture)},
      {"coat_normal_scale", ToJsonNumber(material.coatNormalScale)},
      {"geometry_tangent_rotation", ToJsonNumber(material.tangentRotation)},
      {"thin_film_weight", ToJsonNumber(material.thinFilmWeight)},
      {"thin_film_thickness", ToJsonNumber(material.thinFilmThickness)},
      {"thin_film_ior", ToJsonNumber(material.thinFilmIor)},
      {"thin_film_weight_texture", WriteTexture(material.thinFilmWeightTexture)},
      {"thin_film_thickness_texture", WriteTexture(material.thinFilmThicknessTexture)},
      {"thin_film_thickness_texture_min", ToJsonNumber(material.thinFilmThicknessMin)},
      {"occlusion_texture", WriteTexture(material.occlusionTexture)},
      {"occlusion_strength", ToJsonNumber(material.occlusionStrength)},
      {"thickness", ToJsonNumber(material.transmissionThickness)},
      {"thickness_texture", WriteTexture(material.transmissionThicknessTexture)},
      {"alpha_mode", s_AlphaModeNames[static_cast<std::size_t>(material.alphaMode)]},
      {"alpha_cutoff", ToJsonNumber(material.alphaCutoff)},
      {"double_sided", material.isDoubleSided},
      {"grid_enabled", material.grid.isEnabled},
      {"grid_space", s_GridSpaceNames[static_cast<std::size_t>(material.grid.space)]},
      {"grid_cell_size", ToJsonNumber(material.grid.cellSize)},
      {"grid_line_width", ToJsonNumber(material.grid.lineWidth)},
      {"grid_line_color", ToJsonNumbers(material.grid.lineColor)},
      {"grid_subdivisions", material.grid.subdivisions},
      {"grid_secondary_line_width", ToJsonNumber(material.grid.secondaryLineWidth)},
      {"grid_secondary_strength", ToJsonNumber(material.grid.secondaryStrength)},
      {"grid_checker_strength", ToJsonNumber(material.grid.checkerStrength)},
      {"grid_floor_color", ToJsonNumbers(material.grid.floorColor)},
      {"grid_wall_color", ToJsonNumbers(material.grid.wallColor)},
      {"grid_blend_sharpness", ToJsonNumber(material.grid.blendSharpness)},
   };
   for (auto field = json.begin(); field != json.end();) {
      const std::vector<std::string> replaced = ReplaceNonFinite(*field, field.key());
      WarnReplacedNumbers("Material file", replaced);
      // Most fields have a range, which the largest float, or 0, may be outside, and the file would
      // then not load. Such a field is left out instead, and so reads back as its default.
      field = replaced.empty() || IsReadable(field.key(), *field) ? std::next(field) : json.erase(field);
   }
   return WriteJsonText(json);
}


MaterialAsset
ParseMaterialSource(const std::string_view text) {
   Json json;
   try {
      json = Json::parse(text);
   } catch (const Json::exception& e) {
      throw std::runtime_error(e.what());
   }
   const auto getString = [&](const std::string_view key) {
      const auto found = json.find(key);
      return found != json.end() && found->is_string() ? found->get<std::string>() : std::string();
   };
   if (!json.is_object() || getString("format") != s_Format) {
      throw std::runtime_error("it is not a material file");
   }
   const auto versionField = json.find("version");
   const int64_t version = versionField != json.end() && versionField->is_number_integer() ? versionField->get<int64_t>() : 0;
   if (version == 1) {
      throw std::runtime_error("it is a version 1 material file, a glTF metallic-roughness material, which this engine no longer reads. Materials are now OpenPBR materials (version 2): delete the file and make the material again");
   }
   if (version != s_Version) {
      throw std::runtime_error(std::format("version {} is not supported (this engine reads version {})", version, s_Version));
   }

   MaterialAsset material;
   const MaterialReader reader(json);
   ReadFields(reader, material);
   return material;
}


MaterialAsset
LoadMaterialSource(const std::filesystem::path& path) {
   try {
      const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(path);
      return ParseMaterialSource(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the material '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void
SaveMaterialSource(const std::filesystem::path& path, const MaterialAsset& material) {
   try {
      const std::string text = WriteMaterialSource(material);
      Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to write the material '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


MaterialAsset
CreateNewMaterial() {
   return {.specularRoughness = 0.5f};
}


std::vector<MaterialFieldDescription>
DescribeMaterialFields() {
   std::vector<MaterialFieldDescription> descriptions;
   const Json empty = Json::object();
   MaterialAsset material;
   ReadFields(MaterialReader(empty, &descriptions), material);
   return descriptions;
}

}
