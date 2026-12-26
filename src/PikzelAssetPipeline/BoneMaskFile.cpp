#include "PikzelAssetPipeline/BoneMaskFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JsonText.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace Pikzel {

namespace {

using Json = nlohmann::ordered_json;

constexpr std::string_view s_Format = "Pikzel Bone Mask";
constexpr int64_t s_Version = 1;

}


std::string
WriteBoneMaskSource(const BoneMaskSource& source) {
   // The weights are a map, so they are written sorted by name.
   Json weights = Json::object();
   for (const auto& [joint, weight] : source.mask.weights) {
      weights[joint] = weight;
   }
   const Json json = {
      {"format", s_Format},
      {"version", s_Version},
      {"skeleton", source.skeleton.IsNull() ? std::string() : std::format("{}", source.skeleton)},
      {"weights", std::move(weights)},
   };
   return WriteJsonText(json);
}


BoneMaskSource
ParseBoneMaskSource(const std::string_view text) {
   Json json;
   try {
      json = Json::parse(text);
   } catch (const Json::exception& e) {
      throw std::runtime_error(e.what());
   }
   // Fields of the wrong type count as missing, so that any file that is not a bone mask is
   // reported as one, rather than by the JSON library.
   const auto getString = [&](const std::string_view key) {
      const auto found = json.find(key);
      return found != json.end() && found->is_string() ? found->get<std::string>() : std::string();
   };
   if (!json.is_object() || getString("format") != s_Format) {
      throw std::runtime_error("it is not a bone mask file");
   }
   const auto versionField = json.find("version");
   if (const int64_t version = versionField != json.end() && versionField->is_number_integer() ? versionField->get<int64_t>() : 0; version < 1 || version > s_Version) {
      throw std::runtime_error(std::format("version {} is not supported (this engine reads up to version {})", version, s_Version));
   }

   BoneMaskSource source;
   if (const std::string skeleton = getString("skeleton"); !skeleton.empty()) {
      const std::optional<Guid> id = ParseGuid(skeleton);
      if (!id) {
         throw std::runtime_error(std::format("'{}' is not a skeleton's id", skeleton));
      }
      source.skeleton = *id;
   }
   if (const auto weights = json.find("weights"); weights != json.end()) {
      if (!weights->is_object()) {
         throw std::runtime_error("'weights' must be an object of joint names and weights");
      }
      for (const auto& [joint, weight] : weights->items()) {
         if (!weight.is_number() || !(weight.get<float>() >= 0.0f && weight.get<float>() <= 1.0f)) {
            throw std::runtime_error(std::format("joint '{}' has a weight of {}, which must be a number from 0 to 1", joint, weight.dump()));
         }
         source.mask.weights[joint] = weight.get<float>();
      }
   }
   return source;
}


BoneMaskSource
LoadBoneMaskSource(const std::filesystem::path& path) {
   try {
      const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(path);
      return ParseBoneMaskSource(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the bone mask '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void
SaveBoneMaskSource(const std::filesystem::path& path, const BoneMaskSource& source) {
   try {
      const std::string text = WriteBoneMaskSource(source);
      Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to write the bone mask '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}

}
