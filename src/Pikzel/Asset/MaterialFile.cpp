#include "Pikzel/Asset/MaterialFile.h"
#include "Pikzel/Core/Filesystem.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace Pikzel {

namespace {

using Json = nlohmann::ordered_json;

constexpr std::string_view s_Format = "Pikzel Material";
constexpr int64_t s_Version = 1;

constexpr std::array<std::string_view, 3> s_AlphaModeNames = {"Opaque", "Mask", "Blend"};

constexpr float s_Unlimited = std::numeric_limits<float>::infinity();


// A float as the double with the shortest decimal form that reads back as the same float, so that
// 0.8f is written as 0.8 rather than as the double it widens to, 0.800000011920929.
double ToJsonNumber(const float value) {
   const std::string text = std::format("{}", value);
   double number = value;
   std::from_chars(text.data(), text.data() + text.size(), number);
   return number;
}


template<std::size_t N>
Json ToJsonNumbers(const std::array<float, N>& values) {
   Json array = Json::array();
   for (const float value : values) {
      array.push_back(ToJsonNumber(value));
   }
   return array;
}


std::string WriteTexture(const std::optional<AssetId>& texture) {
   return texture ? std::format("{}", *texture) : std::string();
}


// Reads the fields of a material file, each checked as it is read, so that an error names the
// field it is in. A field that is missing keeps the value the material already has.
class MaterialReader {
public:
   explicit MaterialReader(const Json& json)
   : m_Json(json) {}

   void ReadFloat(const std::string_view key, float& value, const float min, const float max) const {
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

   template<std::size_t N>
   void ReadColor(const std::string_view key, std::array<float, N>& color, const float max) const {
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

   void ReadAlphaMode(AlphaMode& mode) const {
      const auto found = m_Json.find("alphaMode");
      if (found == m_Json.end()) {
         return;
      }
      const std::string name = found->is_string() ? found->get<std::string>() : found->dump();
      const auto known = std::ranges::find(s_AlphaModeNames, name);
      if (known == s_AlphaModeNames.end()) {
         throw std::runtime_error(std::format("'alphaMode' is '{}', which must be Opaque, Mask or Blend", name));
      }
      mode = static_cast<AlphaMode>(known - s_AlphaModeNames.begin());
   }

   void ReadBool(const std::string_view key, bool& value) const {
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

   const Json& m_Json;
};

}


std::string WriteMaterialSource(const MaterialAsset& material) {
   const Json json = {
      {"format", s_Format},
      {"version", s_Version},
      {"baseColor", ToJsonNumbers(material.baseColorFactor)},
      {"baseColorTexture", WriteTexture(material.baseColorTexture)},
      {"metallic", ToJsonNumber(material.metallicFactor)},
      {"roughness", ToJsonNumber(material.roughnessFactor)},
      {"metallicRoughnessTexture", WriteTexture(material.metallicRoughnessTexture)},
      {"normalTexture", WriteTexture(material.normalTexture)},
      {"normalScale", ToJsonNumber(material.normalScale)},
      {"occlusionTexture", WriteTexture(material.occlusionTexture)},
      {"occlusionStrength", ToJsonNumber(material.occlusionStrength)},
      {"emissive", ToJsonNumbers(material.emissiveFactor)},
      {"emissiveTexture", WriteTexture(material.emissiveTexture)},
      {"specular", ToJsonNumber(material.specularFactor)},
      {"specularTexture", WriteTexture(material.specularTexture)},
      {"specularColor", ToJsonNumbers(material.specularColorFactor)},
      {"specularColorTexture", WriteTexture(material.specularColorTexture)},
      {"alphaMode", s_AlphaModeNames[static_cast<std::size_t>(material.alphaMode)]},
      {"alphaCutoff", ToJsonNumber(material.alphaCutoff)},
      {"doubleSided", material.isDoubleSided},
   };
   return json.dump(3) + "\n";
}


// The ranges are glTF's: factors that scale a texture's 0-1 values are themselves 0 to 1, except
// the emissive color (unbounded, for KHR_materials_emissive_strength's bright emitters) and the
// specular color (KHR_materials_specular allows above 1, to make up for a dark texture). The
// normal scale only stretches the normals' x and y, so any value is valid.
MaterialAsset ParseMaterialSource(const std::string_view text) {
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
   if (const int64_t version = versionField != json.end() && versionField->is_number_integer() ? versionField->get<int64_t>() : 0; version < 1 || version > s_Version) {
      throw std::runtime_error(std::format("version {} is not supported (this engine reads up to version {})", version, s_Version));
   }

   MaterialAsset material;
   const MaterialReader reader(json);
   reader.ReadColor("baseColor", material.baseColorFactor, 1.0f);
   reader.ReadTexture("baseColorTexture", material.baseColorTexture);
   reader.ReadFloat("metallic", material.metallicFactor, 0.0f, 1.0f);
   reader.ReadFloat("roughness", material.roughnessFactor, 0.0f, 1.0f);
   reader.ReadTexture("metallicRoughnessTexture", material.metallicRoughnessTexture);
   reader.ReadTexture("normalTexture", material.normalTexture);
   reader.ReadFloat("normalScale", material.normalScale, -s_Unlimited, s_Unlimited);
   reader.ReadTexture("occlusionTexture", material.occlusionTexture);
   reader.ReadFloat("occlusionStrength", material.occlusionStrength, 0.0f, 1.0f);
   reader.ReadColor("emissive", material.emissiveFactor, s_Unlimited);
   reader.ReadTexture("emissiveTexture", material.emissiveTexture);
   reader.ReadFloat("specular", material.specularFactor, 0.0f, 1.0f);
   reader.ReadTexture("specularTexture", material.specularTexture);
   reader.ReadColor("specularColor", material.specularColorFactor, s_Unlimited);
   reader.ReadTexture("specularColorTexture", material.specularColorTexture);
   reader.ReadAlphaMode(material.alphaMode);
   reader.ReadFloat("alphaCutoff", material.alphaCutoff, 0.0f, 1.0f);
   reader.ReadBool("doubleSided", material.isDoubleSided);
   return material;
}


MaterialAsset LoadMaterialSource(const std::filesystem::path& path) {
   try {
      const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(path);
      return ParseMaterialSource(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the material '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void SaveMaterialSource(const std::filesystem::path& path, const MaterialAsset& material) {
   try {
      const std::string text = WriteMaterialSource(material);
      Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to write the material '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


MaterialAsset CreateNewMaterial() {
   return {.baseColorFactor = {0.8f, 0.8f, 0.8f, 1.0f}, .metallicFactor = 0.0f, .roughnessFactor = 0.5f};
}

}
