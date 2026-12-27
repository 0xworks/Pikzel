#include "PikzelAssetPipeline/AssetDatabase.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/FontImport.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobGroup.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/JsonNumbers.h"
#include "Pikzel/Core/JsonText.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "PikzelAssetPipeline/AudioImport.h"
#include "PikzelAssetPipeline/BoneMaskFile.h"
#include "PikzelAssetPipeline/CollisionCooking.h"
#include "PikzelAssetPipeline/FbxImporter.h"
#include "PikzelAssetPipeline/GltfImporter.h"
#include "PikzelAssetPipeline/MaterialFile.h"
#include "PikzelAssetPipeline/MeshOptimization.h"
#include "PikzelAssetPipeline/ProjectGuide.h"
#include "PikzelAssetPipeline/RagdollFile.h"
#include "PikzelAssetPipeline/ImageFile.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <exception>
#include <format>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace Pikzel {

namespace {

// Keeps keys in the order written, so files read in a sensible order.
using Json = nlohmann::ordered_json;

constexpr std::string_view s_MetaExtension = ".meta";
constexpr std::string_view s_MetaFormat = "Pikzel Meta";
constexpr int64_t s_MetaVersion = 1;

constexpr std::string_view s_RecordFormat = "Pikzel Import Record";
constexpr int64_t s_RecordVersion = 1;

// Each importer's name, written to .meta files, and version. Increment a version whenever
// that importer produces different output for the same input, so that every source it
// imports is compiled again.
constexpr std::string_view s_GltfImporter = "gltf";
constexpr uint32_t s_GltfImporterVersion = 11; // 2: skins and skeletons; 3: animation clips; 4: root motion and clip events; 5: KHR_materials_specular; 6: additive clips; 7: tangents for every textured mesh; 8: image files' textures shared; 9: meshes optimised, textures compressed; 10: collision meshes; 11: clip curves
constexpr std::string_view s_FbxImporter = "fbx";
constexpr uint32_t s_FbxImporterVersion = 8; // 2: Phong gloss maps inverted; specular color maps; 3: additive clips; 4: tangents for every textured mesh; 5: image files' textures shared; 6: meshes optimised, textures compressed; 7: collision meshes; 8: clip curves
constexpr std::string_view s_HdrImporter = "hdr";
constexpr uint32_t s_HdrImporterVersion = 1;
constexpr std::string_view s_GraphImporter = "graph";
constexpr uint32_t s_GraphImporterVersion = 1;
constexpr std::string_view s_MaskImporter = "mask";
constexpr uint32_t s_MaskImporterVersion = 1;
constexpr std::string_view s_MaterialImporter = "material";
constexpr uint32_t s_MaterialImporterVersion = 1;
constexpr std::string_view s_RagdollImporter = "ragdoll";
constexpr uint32_t s_RagdollImporterVersion = 1;
constexpr std::string_view s_TextureImporter = "texture";
constexpr uint32_t s_TextureImporterVersion = 2; // 2: compressed
constexpr std::string_view s_SceneImporter = "scene";
constexpr uint32_t s_SceneImporterVersion = 1;
constexpr std::string_view s_PrefabImporter = "prefab";
constexpr uint32_t s_PrefabImporterVersion = 1;
constexpr std::string_view s_AudioImporter = "audio";
constexpr uint32_t s_AudioImporterVersion = 1;
constexpr std::string_view s_FontImporter = "font";
constexpr uint32_t s_FontImporterVersion = 1;

constexpr std::array<std::string_view, 2> s_ColorSpaceNames = {"linear", "srgb"};
constexpr std::array<std::string_view, 4> s_TextureCompressionNames = {"automatic", "none", "standard", "normalMap"};

// Words that name an image as a normal map.
constexpr std::array<std::string_view, 5> s_NormalMapWords = {"normal", "normals", "norm", "nrm", "nor"};

// Words that name an image as some other data, rather than color (see GuessTextureColorSpace). Single
// letters ("Brick_N") are left out: too many names end in one for other reasons.
constexpr std::array<std::string_view, 21> s_DataImageWords = {
   "bump", "height", "displacement", "disp",
   "rough", "roughness", "smooth", "smoothness", "gloss", "glossiness",
   "metal", "metallic", "metalness",
   "ao", "occlusion", "orm", "arm", "rma", "mra",
   "opacity", "mask"
};

// The widest a panorama is kept. The renderer turns a panorama into a cube of 512 x 512
// texels per face (see EnvironmentMaps.cpp), whose faces each span 90 degrees, so about
// 2048 texels around the horizon: the most the cube can use. Panoramas are commonly made
// 4096 or 8192 wide, for viewing directly, and scaling them down here makes the compiled
// file 4 to 16 times smaller and quicker to load, for no visible difference.
constexpr uint32_t s_MaxPanoramaWidth = 2048;


// --- Small helpers ---

std::filesystem::path
GetMetaPath(const std::filesystem::path& sourcePath) {
   std::filesystem::path metaPath = sourcePath;
   metaPath += s_MetaExtension;
   return metaPath;
}


std::string
ReadTextFile(const std::filesystem::path& path) {
   const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(path);
   return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}


void
WriteTextFile(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
}


// 64-bit FNV-1a, as hexadecimal text. Only used to notice that a .meta file has changed,
// so it need not be cryptographic.
std::string
HashText(const std::string_view text) {
   uint64_t hash = 0xcbf29ce484222325ull;
   for (const char c : text) {
      hash ^= static_cast<uint8_t>(c);
      hash *= 0x100000001b3ull;
   }
   return std::format("{:016x}", hash);
}


std::string
ToLower(std::string text) {
   std::ranges::transform(text, text.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
   });
   return text;
}


// The importer for a file, by its extension, or nothing if no importer reads it.
std::optional<AssetImporter>
FindImporter(const std::filesystem::path& path) {
   const std::string extension = ToLower(Filesystem::ToUtf8(path.extension()));
   if (extension == ".gltf" || extension == ".glb") {
      return AssetImporter::Gltf;
   }
   if (extension == ".fbx") {
      return AssetImporter::Fbx;
   }
   if (extension == ".hdr") {
      return AssetImporter::Hdr;
   }
   if (extension == GraphFileExtension) {
      return AssetImporter::Graph;
   }
   if (extension == BoneMaskFileExtension) {
      return AssetImporter::Mask;
   }
   if (extension == MaterialFileExtension) {
      return AssetImporter::Material;
   }
   if (extension == RagdollFileExtension) {
      return AssetImporter::Ragdoll;
   }
   if (extension == SceneFileExtension) {
      return AssetImporter::Scene;
   }
   if (extension == PrefabFileExtension) {
      return AssetImporter::Prefab;
   }
   // The formats DecodeImage reads.
   if (extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".dds") {
      return AssetImporter::Texture;
   }
   // The formats DecodeAudio reads.
   if (extension == ".wav" || extension == ".flac" || extension == ".mp3") {
      return AssetImporter::Audio;
   }
   // The formats ImportFont reads.
   if (extension == ".ttf" || extension == ".otf") {
      return AssetImporter::Font;
   }
   return std::nullopt;
}


std::string_view
GetImporterName(const AssetImporter importer) {
   switch (importer) {
      case AssetImporter::Gltf:
         return s_GltfImporter;
      case AssetImporter::Fbx:
         return s_FbxImporter;
      case AssetImporter::Hdr:
         return s_HdrImporter;
      case AssetImporter::Graph:
         return s_GraphImporter;
      case AssetImporter::Mask:
         return s_MaskImporter;
      case AssetImporter::Material:
         return s_MaterialImporter;
      case AssetImporter::Ragdoll:
         return s_RagdollImporter;
      case AssetImporter::Texture:
         return s_TextureImporter;
      case AssetImporter::Scene:
         return s_SceneImporter;
      case AssetImporter::Prefab:
         return s_PrefabImporter;
      case AssetImporter::Audio:
         return s_AudioImporter;
      case AssetImporter::Font:
         return s_FontImporter;
   }
   return s_GltfImporter;
}


uint32_t
GetImporterVersion(const AssetImporter importer) {
   switch (importer) {
      case AssetImporter::Gltf:
         return s_GltfImporterVersion;
      case AssetImporter::Fbx:
         return s_FbxImporterVersion;
      case AssetImporter::Hdr:
         return s_HdrImporterVersion;
      case AssetImporter::Graph:
         return s_GraphImporterVersion;
      case AssetImporter::Mask:
         return s_MaskImporterVersion;
      case AssetImporter::Material:
         return s_MaterialImporterVersion;
      case AssetImporter::Ragdoll:
         return s_RagdollImporterVersion;
      case AssetImporter::Texture:
         return s_TextureImporterVersion;
      case AssetImporter::Scene:
         return s_SceneImporterVersion;
      case AssetImporter::Prefab:
         return s_PrefabImporterVersion;
      case AssetImporter::Audio:
         return s_AudioImporterVersion;
      case AssetImporter::Font:
         return s_FontImporterVersion;
   }
   return s_GltfImporterVersion;
}


template<typename T>
T
GetOr(const Json& object, const std::string_view key, const T fallback) {
   const auto found = object.find(key);
   return found != object.end() ? found->get<T>() : fallback;
}


// --- .meta files ---

// Root motion settings are written as words rather than numbers, so that a .meta can be read
// and edited by hand: {"joint": "root", "translation": "xz", "rotation": "yaw"}.
constexpr std::array<std::string_view, 3> s_RootMotionRotationNames = {"none", "yaw", "full"};


std::string
WriteAxes(const std::array<bool, 3>& axes) {
   std::string text;
   for (std::size_t i = 0; i < axes.size(); ++i) {
      if (axes[i]) {
         text += "xyz"[i];
      }
   }
   return text;
}


std::array<bool, 3>
ReadAxes(const std::string_view text) {
   std::array<bool, 3> axes = {};
   for (const char axis : text) {
      const std::size_t index = std::string_view("xyz").find(axis);
      if (index == std::string_view::npos) {
         throw std::runtime_error(std::format("'translation' must be made of the axes x, y and z, not \"{}\"", text));
      }
      axes[index] = true;
   }
   return axes;
}


Json
WriteRootMotion(const RootMotionSettings& settings) {
   return {
      {"joint", settings.joint},
      {"translation", WriteAxes(settings.mask.translationAxes)},
      {"rotation", s_RootMotionRotationNames[static_cast<std::size_t>(settings.mask.rotation)]},
      {"discard", settings.isDiscarded},
   };
}


// Missing fields take their defaults, as with the rest of the settings.
RootMotionSettings
ReadRootMotion(const Json& json) {
   if (!json.is_object()) {
      throw std::runtime_error("'rootMotion' must be an object");
   }
   RootMotionSettings settings;
   settings.joint = GetOr<std::string>(json, "joint", settings.joint);
   if (const auto axes = json.find("translation"); axes != json.end()) {
      settings.mask.translationAxes = ReadAxes(axes->get<std::string>());
   }
   if (const auto rotation = json.find("rotation"); rotation != json.end()) {
      const auto name = rotation->get<std::string>();
      const auto found = std::ranges::find(s_RootMotionRotationNames, name);
      if (found == s_RootMotionRotationNames.end()) {
         throw std::runtime_error(std::format("'rotation' must be \"none\", \"yaw\" or \"full\", not \"{}\"", name));
      }
      settings.mask.rotation = static_cast<RootMotionRotation>(found - s_RootMotionRotationNames.begin());
   }
   settings.isDiscarded = GetOr<bool>(json, "discard", settings.isDiscarded);
   return settings;
}


constexpr std::array<std::string_view, 2> s_AdditiveReferenceNames = {"rest", "frame"};


// The clip and time are written only for a reference that uses them.
Json
WriteAdditive(const AdditiveSettings& settings) {
   Json json = {{"reference", s_AdditiveReferenceNames[static_cast<std::size_t>(settings.reference)]}};
   if (settings.reference == AdditiveReference::ClipFrame) {
      json["clip"] = settings.clip;
      json["time"] = settings.time;
   }
   return json;
}


AdditiveSettings
ReadAdditive(const std::string_view clip, const Json& json) {
   if (!json.is_object()) {
      throw std::runtime_error(std::format("the additive settings of clip '{}' must be an object", clip));
   }
   AdditiveSettings settings;
   const auto name = GetOr<std::string>(json, "reference", std::string(s_AdditiveReferenceNames[0]));
   const auto found = std::ranges::find(s_AdditiveReferenceNames, name);
   if (found == s_AdditiveReferenceNames.end()) {
      throw std::runtime_error(std::format("the additive reference of clip '{}' must be \"rest\" or \"frame\", not \"{}\"", clip, name));
   }
   settings.reference = static_cast<AdditiveReference>(found - s_AdditiveReferenceNames.begin());
   settings.clip = GetOr<std::string>(json, "clip", settings.clip);
   settings.time = GetOr<float>(json, "time", settings.time);
   if (!std::isfinite(settings.time)) {
      throw std::runtime_error(std::format("the additive reference time of clip '{}' is not a number", clip));
   }
   return settings;
}


// Only what is set is written: a clip with only events has no "rootMotion".
Json
WriteClipSettings(const ClipImportSettings& settings) {
   Json json = Json::object();
   if (settings.rootMotion) {
      json["rootMotion"] = WriteRootMotion(*settings.rootMotion);
   }
   if (settings.additive) {
      json["additive"] = WriteAdditive(*settings.additive);
   }
   if (!settings.events.empty()) {
      Json events = Json::array();
      for (const ClipEvent& event : settings.events) {
         events.push_back({{"name", event.name}, {"time", event.time}});
      }
      json["events"] = std::move(events);
   }
   if (!settings.warpWindows.empty()) {
      Json windows = Json::array();
      for (const ClipWarpWindow& window : settings.warpWindows) {
         Json written = {{"name", window.name}, {"start", window.startTime}, {"end", window.endTime}, {"translation", window.isTranslationWarped}, {"rotation", window.isRotationWarped}};
         if (!window.contactJoint.empty()) {
            written["contact"] = window.contactJoint;
         }
         windows.push_back(std::move(written));
      }
      json["warpWindows"] = std::move(windows);
   }
   if (!settings.curves.empty()) {
      Json curves = Json::array();
      for (const KeyedCurve& curve : settings.curves) {
         Json keys = Json::array();
         for (const CurveKey& key : curve.keys) {
            keys.push_back({{"time", key.time}, {"value", key.value}});
         }
         curves.push_back({{"name", curve.name}, {"keys", std::move(keys)}});
      }
      json["curves"] = std::move(curves);
   }
   return json;
}


ClipImportSettings
ReadClipSettings(const std::string_view clip, const Json& json) {
   if (!json.is_object()) {
      throw std::runtime_error(std::format("the settings of clip '{}' must be an object", clip));
   }
   ClipImportSettings settings;
   if (const auto rootMotion = json.find("rootMotion"); rootMotion != json.end()) {
      settings.rootMotion = ReadRootMotion(*rootMotion);
   }
   if (const auto additive = json.find("additive"); additive != json.end()) {
      settings.additive = ReadAdditive(clip, *additive);
   }
   if (const auto events = json.find("events"); events != json.end()) {
      if (!events->is_array()) {
         throw std::runtime_error(std::format("the events of clip '{}' must be an array", clip));
      }
      for (const Json& event : *events) {
         if (!event.is_object()) {
            throw std::runtime_error(std::format("an event of clip '{}' is not an object", clip));
         }
         ClipEvent& added = settings.events.emplace_back(ClipEvent{.name = GetOr<std::string>(event, "name", ""), .time = GetOr<float>(event, "time", 0.0f)});
         if (added.name.empty()) {
            throw std::runtime_error(std::format("an event of clip '{}' has no name", clip));
         }
         if (!std::isfinite(added.time)) {
            throw std::runtime_error(std::format("event '{}' of clip '{}' has no time", added.name, clip));
         }
      }
   }
   if (const auto windows = json.find("warpWindows"); windows != json.end()) {
      if (!windows->is_array()) {
         throw std::runtime_error(std::format("the warp windows of clip '{}' must be an array", clip));
      }
      for (const Json& window : *windows) {
         if (!window.is_object()) {
            throw std::runtime_error(std::format("a warp window of clip '{}' is not an object", clip));
         }
         ClipWarpWindow& added = settings.warpWindows.emplace_back(ClipWarpWindow{
            .name = GetOr<std::string>(window, "name", ""),
            .startTime = GetOr<float>(window, "start", 0.0f),
            .endTime = GetOr<float>(window, "end", 0.0f),
            .isTranslationWarped = GetOr<bool>(window, "translation", true),
            .isRotationWarped = GetOr<bool>(window, "rotation", true),
            .contactJoint = GetOr<std::string>(window, "contact", ""),
         });
         if (added.name.empty()) {
            throw std::runtime_error(std::format("a warp window of clip '{}' has no name", clip));
         }
         if (!std::isfinite(added.startTime) || !std::isfinite(added.endTime)) {
            throw std::runtime_error(std::format("warp window '{}' of clip '{}' has no start or end", added.name, clip));
         }
      }
   }
   if (const auto curves = json.find("curves"); curves != json.end()) {
      if (!curves->is_array()) {
         throw std::runtime_error(std::format("the curves of clip '{}' must be an array", clip));
      }
      for (const Json& curve : *curves) {
         if (!curve.is_object()) {
            throw std::runtime_error(std::format("a curve of clip '{}' is not an object", clip));
         }
         KeyedCurve& added = settings.curves.emplace_back(KeyedCurve{.name = GetOr<std::string>(curve, "name", "")});
         if (added.name.empty()) {
            throw std::runtime_error(std::format("a curve of clip '{}' has no name", clip));
         }
         const auto keys = curve.find("keys");
         if (keys == curve.end() || !keys->is_array()) {
            throw std::runtime_error(std::format("curve '{}' of clip '{}' must have an array of keys", added.name, clip));
         }
         for (const Json& key : *keys) {
            if (!key.is_object()) {
               throw std::runtime_error(std::format("a key of curve '{}' of clip '{}' is not an object", added.name, clip));
            }
            const CurveKey& read = added.keys.emplace_back(CurveKey{.time = GetOr<float>(key, "time", 0.0f), .value = GetOr<float>(key, "value", 0.0f)});
            if (!std::isfinite(read.time) || !std::isfinite(read.value)) {
               throw std::runtime_error(std::format("a key of curve '{}' of clip '{}' is not a number", added.name, clip));
            }
         }
      }
   }
   return settings;
}


struct MetaFile {
   AssetId id;
   AssetImporter importer = AssetImporter::Gltf;
   ModelImportSettings settings;
   TextureImportSettings textureSettings;
};


ColorSpace
ReadColorSpace(const std::string& name) {
   const auto found = std::ranges::find(s_ColorSpaceNames, name);
   if (found == s_ColorSpaceNames.end()) {
      throw std::runtime_error(std::format("'colorSpace' must be \"srgb\" or \"linear\", not \"{}\"", name));
   }
   return static_cast<ColorSpace>(found - s_ColorSpaceNames.begin());
}


TextureCompression
ReadTextureCompression(const std::string& name) {
   const auto found = std::ranges::find(s_TextureCompressionNames, name);
   if (found == s_TextureCompressionNames.end()) {
      throw std::runtime_error(std::format("'compression' must be \"automatic\", \"none\", \"standard\" or \"normalMap\", not \"{}\"", name));
   }
   return static_cast<TextureCompression>(found - s_TextureCompressionNames.begin());
}


std::string
WriteMeta(const MetaFile& meta) {
   Json json = {
      {"format", s_MetaFormat},
      {"version", s_MetaVersion},
      {"id", std::format("{}", meta.id)},
      {"importer", GetImporterName(meta.importer)},
   };
   if (IsModelImporter(meta.importer)) {
      json["settings"] = {
         {"scale", meta.settings.scale},
         {"importLights", meta.settings.isLightImportEnabled},
         {"cookCollision", meta.settings.isCollisionCookingEnabled},
         {"clipSampleRate", meta.settings.clipSampleRate},
         {"footPlantCurves", meta.settings.areFootPlantCurvesMade},
      };
      // Root motion and clips are written only when there is something to say, so that the
      // .meta of a model without animation stays short.
      Json& settings = json["settings"];
      if (meta.settings.rootMotion != RootMotionSettings{}) {
         settings["rootMotion"] = WriteRootMotion(meta.settings.rootMotion);
      }
      if (!meta.settings.clips.empty()) {
         Json clips = Json::object();
         for (const auto& [name, clip] : meta.settings.clips) {
            clips[name] = WriteClipSettings(clip);
         }
         settings["clips"] = std::move(clips);
      }
   } else if (meta.importer == AssetImporter::Texture) {
      json["settings"] = {
         {"colorSpace", s_ColorSpaceNames[static_cast<std::size_t>(meta.textureSettings.colorSpace)]},
         {"mipmaps", meta.textureSettings.isMipmapped},
         {"compression", s_TextureCompressionNames[static_cast<std::size_t>(meta.textureSettings.compression)]},
      };
   }
   WarnReplacedNumbers(".meta file", ReplaceNonFinite(json));
   return WriteJsonText(json);
}


// Throws std::runtime_error if text is not a valid .meta file for the importer expected
// (the one the source's extension calls for).
MetaFile
ReadMeta(const std::string_view text, const AssetImporter expectedImporter) {
   const Json json = Json::parse(text, nullptr, false);
   if (json.is_discarded() || !json.is_object()) {
      throw std::runtime_error("not valid JSON");
   }
   if (GetOr<std::string>(json, "format", "") != s_MetaFormat) {
      throw std::runtime_error(std::format("'format' must be \"{}\"", s_MetaFormat));
   }
   if (const int64_t version = GetOr<int64_t>(json, "version", 0); version < 1 || version > s_MetaVersion) {
      throw std::runtime_error(std::format("version {} is not supported (this engine reads up to version {})", version, s_MetaVersion));
   }
   const std::optional<AssetId> id = ParseGuid(GetOr<std::string>(json, "id", ""));
   if (!id) {
      throw std::runtime_error("'id' must be 32 hexadecimal digits");
   }
   if (const std::string importer = GetOr<std::string>(json, "importer", ""); importer != GetImporterName(expectedImporter)) {
      throw std::runtime_error(std::format("the importer is \"{}\", but this kind of file needs \"{}\"", importer, GetImporterName(expectedImporter)));
   }

   // Missing settings take their defaults, so a hand-written .meta can give just the id,
   // and settings added in later versions need no change to existing files.
   MetaFile meta{.id = *id, .importer = expectedImporter};
   const auto settings = json.find("settings");
   if (expectedImporter == AssetImporter::Texture) {
      if (settings != json.end() && settings->is_object()) {
         if (const auto colorSpace = settings->find("colorSpace"); colorSpace != settings->end()) {
            meta.textureSettings.colorSpace = ReadColorSpace(colorSpace->get<std::string>());
         }
         meta.textureSettings.isMipmapped = GetOr<bool>(*settings, "mipmaps", meta.textureSettings.isMipmapped);
         if (const auto compression = settings->find("compression"); compression != settings->end()) {
            meta.textureSettings.compression = ReadTextureCompression(compression->get<std::string>());
         }
      }
      return meta;
   }
   if (settings != json.end() && settings->is_object()) {
      meta.settings.scale = GetOr<float>(*settings, "scale", meta.settings.scale);
      meta.settings.isLightImportEnabled = GetOr<bool>(*settings, "importLights", meta.settings.isLightImportEnabled);
      meta.settings.isCollisionCookingEnabled = GetOr<bool>(*settings, "cookCollision", meta.settings.isCollisionCookingEnabled);
      meta.settings.clipSampleRate = GetOr<float>(*settings, "clipSampleRate", meta.settings.clipSampleRate);
      meta.settings.areFootPlantCurvesMade = GetOr<bool>(*settings, "footPlantCurves", meta.settings.areFootPlantCurvesMade);
      if (const auto rootMotion = settings->find("rootMotion"); rootMotion != settings->end()) {
         meta.settings.rootMotion = ReadRootMotion(*rootMotion);
      }
      if (const auto clips = settings->find("clips"); clips != settings->end()) {
         if (!clips->is_object()) {
            throw std::runtime_error("'clips' must be an object, of settings by clip name");
         }
         for (const auto& [name, clip] : clips->items()) {
            meta.settings.clips.emplace(name, ReadClipSettings(name, clip));
         }
      }
   }
   if (!(meta.settings.scale > 0.0f)) {
      throw std::runtime_error(std::format("'scale' must be greater than zero, not {}", meta.settings.scale));
   }
   if (!(meta.settings.clipSampleRate >= 1.0f && meta.settings.clipSampleRate <= 1000.0f)) {
      throw std::runtime_error(std::format("'clipSampleRate' must be from 1 to 1000 frames a second, not {}", meta.settings.clipSampleRate));
   }
   return meta;
}


// Loads and compiles an animation graph file, with the skeleton it is authored against. Throws
// std::runtime_error, listing every error, if it cannot be read or has errors; warnings (nodes
// that do nothing, say) are logged.
AnimationGraphAsset
CompileGraphFile(const std::filesystem::path& path, const NodeRegistry& registry, const std::string_view name) {
   std::vector<Diagnostic> diagnostics;
   const Graph graph = LoadGraph(path, registry, diagnostics);
   std::optional<CompiledAnimationGraph> compiled = CompileAnimationGraph(graph, registry, diagnostics);
   std::string errors;
   for (const Diagnostic& diagnostic : diagnostics) {
      if (diagnostic.severity == DiagnosticSeverity::Error) {
         errors += errors.empty() ? "" : "; ";
         errors += FormatDiagnostic(diagnostic, graph, registry);
      } else {
         PKZL_CORE_LOG_WARN("'{}': {}", name, FormatDiagnostic(diagnostic, graph, registry));
      }
   }
   if (!compiled) {
      throw std::runtime_error(errors.empty() ? std::string("it is not a valid animation graph") : errors);
   }
   AnimationGraphAsset asset{.name = Filesystem::ToUtf8(path.stem()), .graph = std::move(*compiled)};
   if (const auto* properties = std::any_cast<AnimationGraphProperties>(&graph.GetProperties())) {
      asset.skeleton = properties->Skeleton;
   }
   return asset;
}


// --- Import records ---

// A file's size and last modification time, which change whenever its contents do.
struct FileStamp {
   std::filesystem::path path; // relative to the Assets folder
   uint64_t size = 0;
   int64_t time = 0;

   bool operator==(const FileStamp&) const = default;
};


// The stamp of the file at path, or nothing if it does not exist.
std::optional<FileStamp>
StampFile(const std::filesystem::path& assetsDirectory, const std::filesystem::path& path) {
   std::error_code error;
   const uint64_t size = std::filesystem::file_size(path, error);
   if (error) {
      return std::nullopt;
   }
   const auto time = std::filesystem::last_write_time(path, error);
   if (error) {
      return std::nullopt;
   }
   return FileStamp{.path = path.lexically_relative(assetsDirectory), .size = size, .time = time.time_since_epoch().count()};
}


struct ImportRecord {
   uint32_t importerVersion = 0;
   uint32_t assetFileVersion = 0;
   std::string metaHash;
   std::vector<FileStamp> files;
   std::vector<AssetInfo> assets;
   // See AssetSource::dependencies.
   std::vector<AssetId> dependencies;
   // Empty if the import succeeded.
   std::string error;
};


std::string
WriteRecord(const ImportRecord& record) {
   Json files = Json::array();
   for (const FileStamp& file : record.files) {
      files.push_back({{"path", Filesystem::ToUtf8(file.path.generic_u8string())}, {"size", file.size}, {"time", file.time}});
   }
   Json assets = Json::array();
   for (const AssetInfo& asset : record.assets) {
      assets.push_back({{"id", std::format("{}", asset.id)}, {"type", GetAssetTypeName(asset.type)}, {"name", asset.name}});
   }
   Json json = {
      {"format", s_RecordFormat},
      {"version", s_RecordVersion},
      {"importerVersion", record.importerVersion},
      {"assetFileVersion", record.assetFileVersion},
      {"metaHash", record.metaHash},
      {"files", std::move(files)},
      {"assets", std::move(assets)},
   };
   // Left out when there are none, as for every source but a scene.
   if (!record.dependencies.empty()) {
      Json dependencies = Json::array();
      for (const AssetId dependency : record.dependencies) {
         dependencies.push_back(std::format("{}", dependency));
      }
      json["dependencies"] = std::move(dependencies);
   }
   if (!record.error.empty()) {
      json["error"] = record.error;
   }
   return WriteJsonText(json);
}


std::optional<AssetType>
ParseAssetType(const std::string_view name) {
   for (const AssetType type : {AssetType::Texture, AssetType::Material, AssetType::Mesh, AssetType::Model, AssetType::Environment, AssetType::Skeleton, AssetType::Clip, AssetType::AnimationGraph, AssetType::BoneMask, AssetType::Ragdoll, AssetType::Scene, AssetType::Prefab, AssetType::AudioClip, AssetType::Font, AssetType::CollisionMesh}) {
      if (GetAssetTypeName(type) == name) {
         return type;
      }
   }
   return std::nullopt;
}


// Records are written only by the database, so anything unexpected means the record is
// damaged or from another version: it is treated as missing, and the source recompiled.
std::optional<ImportRecord>
ReadRecord(const std::filesystem::path& path, const AssetId sourceId) {
   std::error_code error;
   if (!std::filesystem::exists(path, error)) {
      return std::nullopt;
   }
   try {
      const Json json = Json::parse(ReadTextFile(path));
      if (json.at("format").get<std::string>() != s_RecordFormat || json.at("version").get<int64_t>() != s_RecordVersion) {
         return std::nullopt;
      }
      ImportRecord record{
         .importerVersion = json.at("importerVersion").get<uint32_t>(),
         .assetFileVersion = json.at("assetFileVersion").get<uint32_t>(),
         .metaHash = json.at("metaHash").get<std::string>(),
         .error = GetOr<std::string>(json, "error", ""),
      };
      for (const Json& file : json.at("files")) {
         record.files.push_back({.path = Filesystem::FromUtf8(file.at("path").get<std::string>()), .size = file.at("size").get<uint64_t>(), .time = file.at("time").get<int64_t>()});
      }
      for (const Json& asset : json.at("assets")) {
         const std::optional<AssetId> id = ParseGuid(asset.at("id").get<std::string>());
         const std::optional<AssetType> type = ParseAssetType(asset.at("type").get<std::string>());
         if (!id || !type) {
            return std::nullopt;
         }
         record.assets.push_back({.id = *id, .type = *type, .name = asset.at("name").get<std::string>(), .sourceId = sourceId});
      }
      if (const auto dependencies = json.find("dependencies"); dependencies != json.end()) {
         for (const Json& dependency : *dependencies) {
            const std::optional<AssetId> id = ParseGuid(dependency.get<std::string>());
            if (!id) {
               return std::nullopt;
            }
            record.dependencies.push_back(*id);
         }
      }
      return record;
   } catch (const std::exception&) {
      return std::nullopt;
   }
}


void
RemoveCompiledAssets(const std::filesystem::path& compiledDirectory, const std::vector<AssetInfo>& assets) {
   for (const AssetInfo& asset : assets) {
      std::error_code ignored;
      std::filesystem::remove(GetCompiledAssetPath(compiledDirectory, asset.id), ignored);
   }
}


// The texture an image file that a model uses is compiled into, if the model can share it (see
// FindImageFileTexture). It can if the file is a texture source, in the Assets folder with a
// .meta file, whose texture is what the model would have made of the file itself: in the color
// space the model needs it in, with mip levels. Otherwise the model compiles its own copy,
// which is never wrong for it.
//
// Whether the model shares the texture depends on the image file's .meta, so the .meta is added
// to the model's inputs, shared or not: changing the image's settings recompiles the model,
// which then shares the texture or stops sharing it. Its texture's contents do not depend on
// the model, nor the model on them, so either source can be compiled first, or alone.
std::optional<AssetId>
FindTextureSource(const std::filesystem::path& assetsDirectory, const std::filesystem::path& file, const ColorSpace colorSpace, std::vector<std::filesystem::path>& inputs) {
   if (FindImporter(file) != AssetImporter::Texture) {
      return std::nullopt;
   }
   // weakly_canonical gives the names their real case, as a model file may spell its images'
   // paths with another case than the files have, which Windows does not mind.
   std::error_code assetsError;
   std::error_code fileError;
   const std::filesystem::path assets = std::filesystem::weakly_canonical(assetsDirectory, assetsError);
   const std::filesystem::path canonicalFile = std::filesystem::weakly_canonical(file, fileError);
   if (assetsError || fileError) {
      return std::nullopt;
   }
   const std::filesystem::path relative = canonicalFile.lexically_relative(assets);
   if (relative.empty() || *relative.begin() == "..") {
      return std::nullopt;
   }
   const std::filesystem::path metaPath = GetMetaPath(assetsDirectory / relative);
   if (std::error_code error; !std::filesystem::exists(metaPath, error)) {
      return std::nullopt;
   }
   inputs.push_back(metaPath);

   MetaFile meta;
   try {
      meta = ReadMeta(ReadTextFile(metaPath), AssetImporter::Texture);
   } catch (const std::exception&) {
      // The image file's own compile reports what is wrong with its .meta.
      return std::nullopt;
   }
   const std::string name = Filesystem::ToUtf8(relative.generic_u8string());
   const auto colorSpaceName = [](const ColorSpace space) {
      return space == ColorSpace::Srgb ? "sRGB" : "linear";
   };
   if (meta.textureSettings.colorSpace != colorSpace) {
      PKZL_CORE_LOG_WARN("'{}' is used as {} by the model, but its import settings make it {}, so the model compiles a copy of its own. If the settings are wrong, correct them to share one texture.", name, colorSpaceName(colorSpace), colorSpaceName(meta.textureSettings.colorSpace));
      return std::nullopt;
   }
   if (!meta.textureSettings.isMipmapped) {
      PKZL_CORE_LOG_INFO("'{}' is compiled without mip levels, so the model compiles a copy of its own, with them", name);
      return std::nullopt;
   }
   return meta.id;
}


// Whether a file's name holds one of words, which are in lower case.
//
// The name is split into words, at anything that is not a letter or digit and where a lower
// case letter is followed by an upper case one, so that "Brick_Normal", "brick-normal" and
// "BrickNormal" all hold the word "normal". Whole words are matched, not parts of them, so that
// "Enormous.png" is not taken for a normal map.
bool
HasWord(const std::filesystem::path& path, const std::span<const std::string_view> words) {
   const std::string name = Filesystem::ToUtf8(path.stem());
   std::string word;
   const auto isWanted = [&] {
      return std::ranges::contains(words, ToLower(word));
   };
   for (std::size_t i = 0; i < name.size(); ++i) {
      const auto c = static_cast<unsigned char>(name[i]);
      const bool isWordBreak = !std::isalnum(c) || (i > 0 && std::isupper(c) && std::islower(static_cast<unsigned char>(name[i - 1])));
      if (isWordBreak) {
         if (isWanted()) {
            return true;
         }
         word.clear();
      }
      if (std::isalnum(c)) {
         word.push_back(static_cast<char>(c));
      }
   }
   return isWanted();
}


// Compresses a texture, unless it is to be left as it is, or has to be. isNormalMapExpected is
// whether the texture is meant to be a normal map, by its name or its use, for Automatic. Its
// contents must agree before it is compressed as one, as that drops its blue and alpha: some
// tools pack other data there.
void
CompressTexture(TextureAsset& texture, TextureCompression compression, const bool isNormalMapExpected, const std::string_view name) {
   PKZL_PROFILE_FUNCTION();
   if (compression == TextureCompression::None || IsBlockCompressed(texture.format)) {
      return;
   }
   if (!CanCompress(texture)) {
      PKZL_CORE_LOG_INFO("'{}' is {}x{}, which is not a multiple of 4 each way, so it is left uncompressed", name, texture.width, texture.height);
      return;
   }
   if (compression == TextureCompression::Automatic) {
      compression = isNormalMapExpected && IsNormalMap(texture) ? TextureCompression::NormalMap : TextureCompression::Standard;
   }
   CompressImage(texture, compression);
}


// Puts a model's meshes and its own textures in the form that suits the GPU.
void
OptimizeModel(ImportedModel& imported) {
   PKZL_PROFILE_FUNCTION();
   std::vector<AssetId> blendedMaterials;
   std::unordered_set<AssetId> normalMaps;
   for (const ImportedAsset<MaterialAsset>& material : imported.materials) {
      if (material.asset.alphaMode == AlphaMode::Blend) {
         blendedMaterials.push_back(material.id);
      }
      for (const std::optional<AssetId>& texture : {material.asset.normalTexture, material.asset.coatNormalTexture}) {
         if (texture) {
            normalMaps.insert(*texture);
         }
      }
   }
   for (ImportedAsset<MeshAsset>& mesh : imported.meshes) {
      OptimizeMesh(mesh.asset, blendedMaterials);
      AddLevelsOfDetail(mesh.asset, blendedMaterials);
   }
   for (ImportedAsset<TextureAsset>& texture : imported.textures) {
      CompressTexture(texture.asset, TextureCompression::Automatic, normalMaps.contains(texture.id), texture.key);
   }
}


// The number of entities with no parent in the text of a scene file, which has been read as a
// scene already, so is known to be well formed.
std::size_t
CountRootEntities(const std::string_view sceneText) {
   const Json document = Json::parse(sceneText);
   return std::ranges::count_if(document.at("entities"), [](const Json& entity) {
      return !entity.contains("parent");
   });
}


// Gives the source file at sourcePath a .meta file, with a new id and default settings (for an
// image, its color space guessed from its name), and returns what it holds.
MetaFile
CreateMeta(const std::filesystem::path& sourcePath, const AssetImporter importer, const std::string_view name) {
   MetaFile meta{.id = GenerateGuid(), .importer = importer};
   meta.textureSettings.colorSpace = GuessTextureColorSpace(sourcePath);
   WriteTextFile(GetMetaPath(sourcePath), WriteMeta(meta));
   PKZL_CORE_LOG_INFO("Created '{}{}'", name, s_MetaExtension);
   return meta;
}


template<typename T>
AssetInfo
Describe(const ImportedAsset<T>& imported, const AssetId sourceId) {
   return {.id = imported.id, .type = AssetTraits<T>::Type, .name = imported.asset.name.empty() ? imported.key : imported.asset.name, .sourceId = sourceId};
}

}


ColorSpace
GuessTextureColorSpace(const std::filesystem::path& path) {
   return HasWord(path, s_NormalMapWords) || HasWord(path, s_DataImageWords) ? ColorSpace::Linear : ColorSpace::Srgb;
}


// What importing a source produced, for CommitSource to apply.
struct AssetDatabase::ImportOutcome {
   // Whether the import succeeded. If not, record.error says why.
   bool isImported = false;
   // The record to write, but for its assets if the import failed: those are the previous
   // compile's, which only the database knows.
   ImportRecord record;
   // The settings read from the source's .meta file, if it could be read.
   std::optional<ModelImportSettings> settings;
   std::optional<TextureImportSettings> textureSettings;
   // What the import logged, held back so that imports running in parallel are logged in the
   // database's order.
   std::vector<Log::CapturedMessage> messages;
};


// A compile started in the background: which sources it imports, and what each import produced.
// Held on the heap, so that its jobs can refer to it wherever the database's members are.
struct AssetDatabase::PendingCompile {
   explicit PendingCompile(JobPool& jobs)
   : group(jobs) {}

   // Indices into m_Sources, which nothing changes while the compile runs (Refresh is not
   // allowed), in the order the imports are committed.
   std::vector<std::size_t> sourceIndices;
   // One for each source, written only by that source's import.
   std::vector<ImportOutcome> outcomes;
   std::atomic<uint32_t> importedCount = 0;
   std::stop_source stop;
   // Last, so that its destructor waits for the imports before what they write goes.
   JobGroup group;
};


AssetDatabase::AssetDatabase(const std::filesystem::path& projectDirectory, SceneDependencyReader readSceneDependencies)
: m_ProjectDirectory(std::filesystem::absolute(projectDirectory).lexically_normal())
, m_AssetsDirectory(m_ProjectDirectory / "Assets")
, m_CompiledDirectory(m_ProjectDirectory / "Library" / "Assets")
, m_ImportsDirectory(m_ProjectDirectory / "Library" / "Imports")
, m_ReadSceneDependencies(std::move(readSceneDependencies)) {
   RegisterAnimationNodes(m_GraphNodes);
   if (!std::filesystem::is_directory(m_AssetsDirectory)) {
      throw std::runtime_error(std::format("'{}' is not a project: it has no Assets folder", Filesystem::ToUtf8(m_ProjectDirectory)));
   }

   // The Library folder is generated, and should never be committed. A .gitignore inside
   // it that ignores everything, itself included, keeps it out of Git without anyone
   // having to add it to the project's own .gitignore.
   const std::filesystem::path gitIgnore = m_ProjectDirectory / "Library" / ".gitignore";
   if (!std::filesystem::exists(gitIgnore)) {
      WriteTextFile(gitIgnore, "# Generated by Pikzel: everything here is rebuilt from Assets.\n*\n");
   }
}


AssetDatabase::~AssetDatabase() {
   // Imports not yet started see the stop and return; m_Compile's group then waits for the
   // running ones. Nothing is committed.
   if (m_Compile) {
      m_Compile->stop.request_stop();
   }
}


const std::filesystem::path&
AssetDatabase::GetProjectDirectory() const {
   return m_ProjectDirectory;
}


const std::filesystem::path&
AssetDatabase::GetAssetsDirectory() const {
   return m_AssetsDirectory;
}


const std::filesystem::path&
AssetDatabase::GetCompiledDirectory() const {
   return m_CompiledDirectory;
}


bool
AssetDatabase::IsSourceFile(const std::filesystem::path& path) {
   return FindImporter(path).has_value();
}


bool
AssetDatabase::IsProjectDirectory(const std::filesystem::path& directory) {
   std::error_code error;
   return std::filesystem::is_directory(directory / "Assets", error);
}


void
AssetDatabase::CreateProject(const std::filesystem::path& directory) {
   std::error_code error;
   if (std::filesystem::exists(directory, error) && !(std::filesystem::is_directory(directory, error) && std::filesystem::is_empty(directory, error))) {
      throw std::runtime_error(std::format("Cannot create a project at '{}': something is already there", Filesystem::ToUtf8(directory)));
   }
   std::filesystem::create_directories(directory / "Assets", error);
   if (error) {
      throw std::runtime_error(std::format("Cannot create a project at '{}': {}", Filesystem::ToUtf8(directory), error.message()));
   }
   SaveProjectSettings(directory, {});
   WriteTextFile(directory / ProjectGuideFileName, GetProjectGuide());
}


std::optional<std::filesystem::path>
AssetDatabase::GetAssetsRelativePath(const std::filesystem::path& path) const {
   // weakly_canonical resolves what exists of each path through the file system, which gives
   // the names their real case, and leaves the rest (a file not yet saved) as written.
   std::error_code assetsError;
   std::error_code targetError;
   const std::filesystem::path assets = std::filesystem::weakly_canonical(m_AssetsDirectory, assetsError);
   const std::filesystem::path target = std::filesystem::weakly_canonical(std::filesystem::absolute(path), targetError);
   if (assetsError || targetError) {
      return std::nullopt;
   }
   const std::filesystem::path relative = target.lexically_relative(assets);
   if (relative.empty() || relative == "." || *relative.begin() == "..") {
      return std::nullopt;
   }
   return relative;
}


void
AssetDatabase::Refresh() {
   PKZL_PROFILE_FUNCTION();
   PKZL_CORE_ASSERT(!m_Compile, "Refresh rebuilds the sources a compile running in the background commits into");
   // Scanned into lists of their own, which replace the database's only once complete, so that a
   // scan that fails part way leaves the database as it was. The asset index, in particular, holds
   // positions in m_Sources, so one must never change without the other.
   std::vector<AssetSource> sources;
   std::vector<std::filesystem::path> orphanedMetaFiles;
   std::vector<SourceWithoutId> sourcesWithoutId;

   std::vector<std::filesystem::path> sourcePaths;
   std::vector<std::filesystem::path> metaPaths;
   for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(m_AssetsDirectory, std::filesystem::directory_options::skip_permission_denied)) {
      if (!entry.is_regular_file()) {
         continue;
      }
      if (entry.path().extension() == s_MetaExtension) {
         metaPaths.push_back(entry.path());
      } else if (IsSourceFile(entry.path())) {
         sourcePaths.push_back(entry.path());
      }
   }
   // In order of path, so that which of two sources with the same id keeps it (the first)
   // does not depend on the order the file system lists them in.
   std::ranges::sort(sourcePaths);

   std::unordered_map<AssetId, std::filesystem::path> idOwners;
   for (const std::filesystem::path& sourcePath : sourcePaths) {
      const std::filesystem::path metaPath = GetMetaPath(sourcePath);
      const std::string relativeName = Filesystem::ToUtf8(sourcePath.lexically_relative(m_AssetsDirectory).generic_u8string());
      const AssetImporter importer = *FindImporter(sourcePath);
      MetaFile meta{.importer = importer};
      const bool hasMeta = std::filesystem::exists(metaPath);
      if (hasMeta) {
         try {
            meta = ReadMeta(ReadTextFile(metaPath), importer);
         } catch (const std::exception& e) {
            PKZL_CORE_LOG_ERROR("'{}' is skipped: its .meta file is invalid ({}). Fix or delete the .meta file; deleting it gives the source a new id, breaking references to its assets.", relativeName, e.what());
            continue;
         }
      }
      try {
         if (!hasMeta) {
            meta = CreateMeta(sourcePath, importer, relativeName);
         } else if (const auto owner = idOwners.find(meta.id); owner != idOwners.end()) {
            meta.id = GenerateGuid();
            WriteTextFile(metaPath, WriteMeta(meta));
            PKZL_CORE_LOG_WARN("'{}' has the same id as '{}' (probably copied with its .meta file), so it is given a new one", relativeName, Filesystem::ToUtf8(owner->second.generic_u8string()));
         }
      } catch (const std::exception& e) {
         // Skipped, rather than used with an id that is only in memory: it would have another
         // next time, and anything saved meanwhile that refers to it would be broken.
         const SourceWithoutId& skipped = sourcesWithoutId.emplace_back(SourceWithoutId{.path = sourcePath.lexically_relative(m_AssetsDirectory), .error = e.what()});
         // The editor refreshes whenever its window regains the focus, so a problem that lasts is
         // logged only when it is new.
         if (!std::ranges::contains(m_SourcesWithoutId, skipped)) {
            PKZL_CORE_LOG_ERROR("'{}' is skipped: its .meta file could not be written ({})", relativeName, e.what());
         }
         continue;
      }
      idOwners.emplace(meta.id, sourcePath.lexically_relative(m_AssetsDirectory));

      AssetSource& source = sources.emplace_back(AssetSource{.id = meta.id, .path = sourcePath.lexically_relative(m_AssetsDirectory), .importer = importer, .settings = meta.settings, .textureSettings = meta.textureSettings});
      UpdateState(source);
   }

   for (const std::filesystem::path& metaPath : metaPaths) {
      std::filesystem::path sourcePath = metaPath;
      sourcePath.replace_extension();
      if (!std::filesystem::exists(sourcePath)) {
         orphanedMetaFiles.push_back(metaPath.lexically_relative(m_AssetsDirectory));
         PKZL_CORE_LOG_WARN("'{}' has no source file. If the source was moved or renamed, move its .meta file with it to keep its id.", Filesystem::ToUtf8(orphanedMetaFiles.back().generic_u8string()));
      }
   }

   m_Sources = std::move(sources);
   m_OrphanedMetaFiles = std::move(orphanedMetaFiles);
   m_SourcesWithoutId = std::move(sourcesWithoutId);
   RebuildAssetIndex();

   // Sources that have gone leave their compiled assets behind; remove them, so the
   // Library does not fill up with assets nothing can refer to. Left for a later refresh while
   // any source has no id, as what looks abandoned may be that source's: its .meta may have been
   // deleted, and be about to be restored from version control.
   std::error_code error;
   if (m_SourcesWithoutId.empty() && std::filesystem::is_directory(m_ImportsDirectory, error)) {
      std::vector<std::filesystem::path> staleRecords;
      for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(m_ImportsDirectory)) {
         const std::optional<AssetId> id = ParseGuid(Filesystem::ToUtf8(entry.path().stem()));
         if (id && !idOwners.contains(*id)) {
            if (const std::optional<ImportRecord> record = ReadRecord(entry.path(), *id)) {
               RemoveCompiledAssets(m_CompiledDirectory, record->assets);
            }
            staleRecords.push_back(entry.path());
         }
      }
      for (const std::filesystem::path& record : staleRecords) {
         std::filesystem::remove(record, error);
      }
   }
}


void
AssetDatabase::UpdateState(AssetSource& source) {
   const std::filesystem::path sourcePath = m_AssetsDirectory / source.path;
   const std::optional<ImportRecord> record = ReadRecord(m_ImportsDirectory / std::format("{}.json", source.id), source.id);
   if (!record) {
      source.state = AssetSourceState::Stale;
      source.assets.clear();
      source.dependencies.clear();
      source.error.clear();
      return;
   }

   // What the last compile produced stays visible even while the source is stale or broken:
   // the compiled files are still there, and still the best version available.
   source.assets = record->assets;
   source.dependencies = record->dependencies;
   source.error = record->error;

   const auto isUnchanged = [&] {
      if (record->importerVersion != GetImporterVersion(source.importer) || record->assetFileVersion != GetAssetFileVersion()) {
         return false;
      }
      try {
         if (record->metaHash != HashText(ReadTextFile(GetMetaPath(sourcePath)))) {
            return false;
         }
      } catch (const std::exception&) {
         return false;
      }
      for (const FileStamp& file : record->files) {
         if (StampFile(m_AssetsDirectory, (m_AssetsDirectory / file.path).lexically_normal()) != file) {
            return false;
         }
      }
      return std::ranges::all_of(record->assets, [&](const AssetInfo& asset) {
         return std::filesystem::exists(GetCompiledAssetPath(m_CompiledDirectory, asset.id));
      });
   };

   if (!isUnchanged()) {
      source.state = AssetSourceState::Stale;
   } else {
      source.state = record->error.empty() ? AssetSourceState::Compiled : AssetSourceState::Failed;
   }
}


AssetDatabase::ImportOutcome
AssetDatabase::ImportSource(const AssetSource source, const std::filesystem::path assetsDirectory, const std::filesystem::path compiledDirectory, const ImportContext context) {
   PKZL_PROFILE_SCOPE("Import source");
   const std::filesystem::path sourcePath = assetsDirectory / source.path;
   const std::string name = Filesystem::ToUtf8(source.path.generic_u8string());
   PKZL_PROFILE_ZONE_TEXT("{}", name);
   Log::Capture capture;

   ImportOutcome outcome{.record = {.importerVersion = GetImporterVersion(source.importer), .assetFileVersion = GetAssetFileVersion()}};
   ImportRecord& record = outcome.record;
   std::vector<std::filesystem::path> inputs = {sourcePath};
   try {
      const std::string metaText = ReadTextFile(GetMetaPath(sourcePath));
      record.metaHash = HashText(metaText);
      const MetaFile meta = ReadMeta(metaText, source.importer);
      outcome.settings = meta.settings;
      outcome.textureSettings = meta.textureSettings;

      // The main asset first, so that it is always assets[0].
      if (IsModelImporter(source.importer)) {
         const bool isGltf = source.importer == AssetImporter::Gltf;
         const FindImageFileTexture findTexture = [&](const std::filesystem::path& file, const ColorSpace colorSpace) {
            return FindTextureSource(assetsDirectory, file, colorSpace, inputs);
         };
         ImportedModel imported = SplitModel(isGltf ? ImportGltf(sourcePath, findTexture) : ImportFbx(sourcePath, findTexture), source.id, Filesystem::ToUtf8(source.path.stem()), *outcome.settings);
         if (outcome.settings->isCollisionCookingEnabled) {
            CookModelCollision(imported);
         }
         OptimizeModel(imported);
         for (std::filesystem::path& dependency : isGltf ? ListGltfDependencies(sourcePath) : ListFbxDependencies(sourcePath)) {
            inputs.push_back(std::move(dependency));
         }

         WriteAssetFile(compiledDirectory, imported.model.id, imported.model.asset);
         record.assets.push_back(Describe(imported.model, source.id));
         for (const auto& mesh : imported.meshes) {
            WriteAssetFile(compiledDirectory, mesh.id, mesh.asset);
            record.assets.push_back(Describe(mesh, source.id));
         }
         for (const auto& material : imported.materials) {
            WriteAssetFile(compiledDirectory, material.id, material.asset);
            record.assets.push_back(Describe(material, source.id));
         }
         for (const auto& texture : imported.textures) {
            WriteAssetFile(compiledDirectory, texture.id, texture.asset);
            record.assets.push_back(Describe(texture, source.id));
         }
         for (const auto& skeleton : imported.skeletons) {
            WriteAssetFile(compiledDirectory, skeleton.id, skeleton.asset);
            record.assets.push_back(Describe(skeleton, source.id));
         }
         for (const auto& clip : imported.clips) {
            WriteAssetFile(compiledDirectory, clip.id, clip.asset);
            record.assets.push_back(Describe(clip, source.id));
         }
         for (const auto& collisionMesh : imported.collisionMeshes) {
            WriteAssetFile(compiledDirectory, collisionMesh.id, collisionMesh.asset);
            record.assets.push_back(Describe(collisionMesh, source.id));
         }
      } else if (source.importer == AssetImporter::Graph) {
         // A graph is a single asset, whose id is the source's own.
         ImportedAsset<AnimationGraphAsset> graph{.id = source.id, .asset = CompileGraphFile(sourcePath, context.graphNodes, name)};
         WriteAssetFile(compiledDirectory, graph.id, graph.asset);
         record.assets.push_back(Describe(graph, source.id));
      } else if (source.importer == AssetImporter::Mask) {
         // A mask is a single asset, whose id is the source's own. Its file is already the
         // mask: compiling checks it, and puts it in the form the runtime loads.
         BoneMaskSource mask = LoadBoneMaskSource(sourcePath);
         ImportedAsset<BoneMaskAsset> imported{.id = source.id, .asset = {.name = Filesystem::ToUtf8(source.path.stem()), .skeleton = mask.skeleton, .mask = std::move(mask.mask)}};
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
      } else if (source.importer == AssetImporter::Ragdoll) {
         // A ragdoll is a single asset, whose id is the source's own, checked as it is read. Its
         // joints are checked against a skeleton only when it is used (see RagdollFile.h): the
         // skeleton is another source's asset, which may not be compiled yet, and a change to it
         // would not recompile this source.
         RagdollSource ragdoll = LoadRagdollSource(sourcePath);
         ImportedAsset<RagdollAsset> imported{.id = source.id, .asset = {.name = Filesystem::ToUtf8(source.path.stem()), .skeleton = ragdoll.skeleton, .ragdoll = std::move(ragdoll.ragdoll)}};
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
      } else if (source.importer == AssetImporter::Material) {
         // A material is a single asset, whose id is the source's own, named after its file.
         ImportedAsset<MaterialAsset> imported{.id = source.id, .asset = LoadMaterialSource(sourcePath)};
         imported.asset.name = Filesystem::ToUtf8(source.path.stem());
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
      } else if (source.importer == AssetImporter::Scene) {
         // A scene is a single asset, whose id is the source's own: its text, as it is, and the
         // assets it refers to, which reading it lists (and checks it in doing so).
         if (!context.readSceneDependencies) {
            throw std::runtime_error("this program cannot compile scenes: it was not given the game's components to read them with");
         }
         ImportedAsset<SceneAsset> imported{.id = source.id, .asset = {.name = Filesystem::ToUtf8(source.path.stem()), .text = ReadTextFile(sourcePath)}};
         imported.asset.dependencies = context.readSceneDependencies(imported.asset.text);
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
         record.dependencies = imported.asset.dependencies;
      } else if (source.importer == AssetImporter::Prefab) {
         // A prefab is a scene with one root (see Scene/Prefab.h), compiled as a scene is. Reading
         // it checks it as a scene; the database checks the root itself, since it needs only the
         // file's structure, not its components.
         if (!context.readSceneDependencies) {
            throw std::runtime_error("this program cannot compile prefabs: it was not given the game's components to read them with");
         }
         ImportedAsset<PrefabAsset> imported{.id = source.id, .asset = {.name = Filesystem::ToUtf8(source.path.stem()), .text = ReadTextFile(sourcePath)}};
         imported.asset.dependencies = context.readSceneDependencies(imported.asset.text);
         if (const std::size_t rootCount = CountRootEntities(imported.asset.text); rootCount != 1) {
            throw std::runtime_error(std::format("a prefab must have exactly one root entity, but this one has {}", rootCount));
         }
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
         record.dependencies = imported.asset.dependencies;
      } else if (source.importer == AssetImporter::Texture) {
         // A texture is a single asset, whose id is the source's own, named after its file.
         const TextureImportSettings& settings = meta.textureSettings;
         ImportedAsset<TextureAsset> imported{.id = source.id, .asset = DecodeImage(Filesystem::ReadBinaryFile(sourcePath), settings.colorSpace)};
         imported.asset.name = Filesystem::ToUtf8(source.path.stem());
         if (settings.isMipmapped && imported.asset.mipCount == 1) {
            if (!IsBlockCompressed(imported.asset.format)) {
               GenerateMipChain(imported.asset);
            } else if (std::max(imported.asset.width, imported.asset.height) > 4) {
               PKZL_CORE_LOG_WARN("'{}' is block-compressed with no mip levels, so it will alias when drawn small", name);
            }
         }
         CompressTexture(imported.asset, settings.compression, HasWord(source.path, s_NormalMapWords), name);
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
      } else if (source.importer == AssetImporter::Audio) {
         // A sound is a single asset, whose id is the source's own, named after its file.
         ImportedAsset<AudioClipAsset> imported{.id = source.id, .asset = {.name = Filesystem::ToUtf8(source.path.stem()), .clip = DecodeAudio(Filesystem::ReadBinaryFile(sourcePath), Mixer::SampleRate)}};
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
      } else if (source.importer == AssetImporter::Font) {
         // A font is a single asset, whose id is the source's own, named after its file.
         ImportedAsset<FontAsset> imported{.id = source.id, .asset = {.name = Filesystem::ToUtf8(source.path.stem()), .font = ImportFont(Filesystem::ReadBinaryFile(sourcePath), GetDefaultFontCodepoints())}};
         WriteAssetFile(compiledDirectory, imported.id, imported.asset);
         record.assets.push_back(Describe(imported, source.id));
      } else {
         // A panorama is a single asset, whose id is the source's own.
         ImportedAsset<EnvironmentAsset> environment{.id = source.id, .asset = {.name = Filesystem::ToUtf8(source.path.stem()), .panorama = DecodeHdrImage(Filesystem::ReadBinaryFile(sourcePath))}};
         ShrinkHdrImage(environment.asset.panorama, s_MaxPanoramaWidth);
         WriteAssetFile(compiledDirectory, environment.id, environment.asset);
         record.assets.push_back(Describe(environment, source.id));
      }

      outcome.isImported = true;
   } catch (const std::exception& e) {
      record.error = e.what();
   }

   for (const std::filesystem::path& input : inputs) {
      if (std::optional<FileStamp> stamp = StampFile(assetsDirectory, input)) {
         record.files.push_back(std::move(*stamp));
      }
   }
   outcome.messages = capture.Take();
   return outcome;
}


void
AssetDatabase::CommitSource(AssetSource& source, ImportOutcome outcome, CompileResult& result) {
   const std::string name = Filesystem::ToUtf8(source.path.generic_u8string());
   Log::Replay(outcome.messages);
   if (outcome.settings) {
      source.settings = *outcome.settings;
   }
   if (outcome.textureSettings) {
      source.textureSettings = *outcome.textureSettings;
   }

   ImportRecord& record = outcome.record;
   if (outcome.isImported) {
      // Assets the source no longer produces (a mesh deleted, or renamed, in the modelling
      // tool) are removed, so nothing goes on loading an outdated copy.
      std::vector<AssetInfo> removed;
      for (const AssetInfo& previous : source.assets) {
         if (!std::ranges::contains(record.assets, previous.id, &AssetInfo::id)) {
            removed.push_back(previous);
            result.changedAssets.push_back(previous.id);
         }
      }
      RemoveCompiledAssets(m_CompiledDirectory, removed);
      for (const AssetInfo& asset : record.assets) {
         result.changedAssets.push_back(asset.id);
      }

      source.state = AssetSourceState::Compiled;
      source.error.clear();
      source.dependencies = record.dependencies;
      ++result.compiledCount;
      PKZL_CORE_LOG_INFO("Compiled '{}': {} assets", name, record.assets.size());
   } else {
      // The previous compile's assets are kept, and still listed, so that scenes using
      // them go on working with the last good version until the source is fixed.
      record.assets = source.assets;
      record.dependencies = source.dependencies;
      source.state = AssetSourceState::Failed;
      source.error = record.error;
      ++result.failedCount;
      PKZL_CORE_LOG_ERROR("Failed to compile '{}': {}", name, record.error);
   }

   source.assets = record.assets;
   try {
      WriteTextFile(m_ImportsDirectory / std::format("{}.json", source.id), WriteRecord(record));
   } catch (const std::exception& e) {
      // Without a record the source is simply compiled again next time.
      PKZL_CORE_LOG_ERROR("Failed to write the import record of '{}': {}", name, e.what());
   }
}


void
AssetDatabase::StartCompileSources(std::vector<std::size_t> sourceIndices, JobPool& jobs) {
   PKZL_CORE_ASSERT(!m_Compile, "A compile is already running: wait for it to finish before starting another");
   m_Compile = std::make_unique<PendingCompile>(jobs);
   PendingCompile& compile = *m_Compile;
   compile.sourceIndices = std::move(sourceIndices);
   compile.outcomes.resize(compile.sourceIndices.size());

   // A job for each source, on a copy of it, taken here, on the database's thread: an import
   // takes milliseconds to seconds, so handing them out one at a time balances them best.
   for (std::size_t i = 0; i < compile.sourceIndices.size(); ++i) {
      compile.group.Run([&compile, i, source = m_Sources[compile.sourceIndices[i]], assetsDirectory = m_AssetsDirectory, compiledDirectory = m_CompiledDirectory, &graphNodes = m_GraphNodes, &readSceneDependencies = m_ReadSceneDependencies, stopToken = compile.stop.get_token()]() mutable {
         if (stopToken.stop_requested()) {
            return;
         }
         compile.outcomes[i] = ImportSource(std::move(source), std::move(assetsDirectory), std::move(compiledDirectory), {.graphNodes = graphNodes, .readSceneDependencies = readSceneDependencies});
         compile.importedCount.fetch_add(1, std::memory_order_relaxed);
      });
   }

   // A pool with no workers runs a group's jobs only when something waits for the group, so
   // they are run now, rather than never by FinishCompile, which only looks.
   if (jobs.GetThreadCount() == 0) {
      try {
         compile.group.Wait();
      } catch (...) {
         m_Compile.reset();
         throw;
      }
   }
}


CompileResult
AssetDatabase::CommitCompile() {
   PKZL_PROFILE_FUNCTION();
   // Taken out first, so that the database is no longer compiling even if an import threw.
   const std::unique_ptr<PendingCompile> compile = std::move(m_Compile);
   compile->group.Wait();

   // Committed in the database's order, whatever order the imports finished in, so that the
   // result, the records and the log are the same on any number of threads.
   CompileResult result;
   for (std::size_t i = 0; i < compile->sourceIndices.size(); ++i) {
      CommitSource(m_Sources[compile->sourceIndices[i]], std::move(compile->outcomes[i]), result);
   }
   RebuildAssetIndex();
   return result;
}


void
AssetDatabase::StartCompileStale(JobPool& jobs) {
   std::vector<std::size_t> sourceIndices;
   for (std::size_t i = 0; i < m_Sources.size(); ++i) {
      if (m_Sources[i].state == AssetSourceState::Stale) {
         sourceIndices.push_back(i);
      }
   }
   StartCompileSources(std::move(sourceIndices), jobs);
}


void
AssetDatabase::StartCompileAll(JobPool& jobs) {
   std::vector<std::size_t> sourceIndices(m_Sources.size());
   std::ranges::iota(sourceIndices, std::size_t{0});
   StartCompileSources(std::move(sourceIndices), jobs);
}


void
AssetDatabase::StartCompile(const std::span<const AssetId> sourceIds, JobPool& jobs) {
   const std::unordered_set<AssetId> wanted(sourceIds.begin(), sourceIds.end());
   std::vector<std::size_t> sourceIndices;
   for (std::size_t i = 0; i < m_Sources.size(); ++i) {
      if (wanted.contains(m_Sources[i].id)) {
         sourceIndices.push_back(i);
      }
   }
   StartCompileSources(std::move(sourceIndices), jobs);
}


bool
AssetDatabase::IsCompiling() const {
   return m_Compile != nullptr;
}


bool
AssetDatabase::IsCompiling(const AssetId sourceId) const {
   return m_Compile && std::ranges::any_of(m_Compile->sourceIndices, [&](const std::size_t index) {
             return m_Sources[index].id == sourceId;
          });
}


CompileProgress
AssetDatabase::GetCompileProgress() const {
   if (!m_Compile) {
      return {};
   }
   return {.importedCount = m_Compile->importedCount.load(std::memory_order_relaxed), .sourceCount = static_cast<uint32_t>(m_Compile->sourceIndices.size())};
}


std::optional<CompileResult>
AssetDatabase::FinishCompile() {
   if (!m_Compile || !m_Compile->group.IsDone()) {
      return std::nullopt;
   }
   return CommitCompile();
}


CompileResult
AssetDatabase::WaitForCompile() {
   if (!m_Compile) {
      return {};
   }
   return CommitCompile();
}


// The blocking compiles are background ones waited for at once, so that there is only one way
// of compiling to get right.
CompileResult
AssetDatabase::CompileStale(JobPool& jobs) {
   PKZL_PROFILE_FUNCTION();
   StartCompileStale(jobs);
   return WaitForCompile();
}


CompileResult
AssetDatabase::CompileAll(JobPool& jobs) {
   PKZL_PROFILE_FUNCTION();
   StartCompileAll(jobs);
   return WaitForCompile();
}


CompileResult
AssetDatabase::Compile(const AssetId sourceId) {
   PKZL_PROFILE_FUNCTION();
   PKZL_CORE_ASSERT(!m_Compile, "Compile is not allowed while a compile runs in the background");
   CompileResult result;
   if (AssetSource* source = FindSourceForEdit(sourceId)) {
      CommitSource(*source, ImportSource(*source, m_AssetsDirectory, m_CompiledDirectory, {.graphNodes = m_GraphNodes, .readSceneDependencies = m_ReadSceneDependencies}), result);
      RebuildAssetIndex();
   }
   return result;
}


const std::vector<AssetSource>&
AssetDatabase::GetSources() const {
   return m_Sources;
}


const AssetSource*
AssetDatabase::FindSource(const AssetId sourceId) const {
   const auto found = std::ranges::find(m_Sources, sourceId, &AssetSource::id);
   return found != m_Sources.end() ? &*found : nullptr;
}


const AssetSource*
AssetDatabase::FindSource(const std::filesystem::path& path) const {
   const std::filesystem::path normal = path.lexically_normal();
   const auto found = std::ranges::find(m_Sources, normal, &AssetSource::path);
   return found != m_Sources.end() ? &*found : nullptr;
}


std::optional<std::filesystem::path>
AssetDatabase::FindSourceFile(const AssetId sourceId) const {
   const AssetSource* source = FindSource(sourceId);
   if (source == nullptr) {
      return std::nullopt;
   }
   std::error_code error;
   if (std::filesystem::path path = m_AssetsDirectory / source->path; std::filesystem::exists(path, error)) {
      return path;
   }
   // Stepped by hand, as a range-based for would throw if a folder went as it was being read.
   for (auto it = std::filesystem::recursive_directory_iterator(m_AssetsDirectory, std::filesystem::directory_options::skip_permission_denied, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
      const std::filesystem::path& path = it->path();
      if (path.extension() != source->path.extension()) {
         continue;
      }
      try {
         if (ReadMeta(ReadTextFile(GetMetaPath(path)), source->importer).id == sourceId) {
            return path;
         }
      } catch (const std::exception&) {
         // It has no .meta that can be read, so it is not known to be this source.
         continue;
      }
   }
   return std::nullopt;
}


AssetId
AssetDatabase::ReadOrCreateSourceId(const std::filesystem::path& path) const {
   const std::optional<std::filesystem::path> relative = GetAssetsRelativePath(path.is_absolute() ? path : m_AssetsDirectory / path);
   const std::string name = Filesystem::ToUtf8((relative ? *relative : path).generic_u8string());
   const std::optional<AssetImporter> importer = FindImporter(path);
   if (!relative || !importer) {
      throw std::runtime_error(std::format("'{}' is not a source file in the project's Assets folder", name));
   }
   const std::filesystem::path sourcePath = m_AssetsDirectory / *relative;
   if (const std::filesystem::path metaPath = GetMetaPath(sourcePath); std::filesystem::exists(metaPath)) {
      try {
         return ReadMeta(ReadTextFile(metaPath), *importer).id;
      } catch (const std::exception& e) {
         throw std::runtime_error(std::format("The .meta file of '{}' is invalid: {}", name, e.what()));
      }
   }
   return CreateMeta(sourcePath, *importer, name).id;
}


std::vector<const AssetSource*>
AssetDatabase::FindDependents(const AssetId assetId) const {
   std::vector<const AssetSource*> dependents;
   for (const AssetSource& source : m_Sources) {
      if (std::ranges::binary_search(source.dependencies, assetId)) {
         dependents.push_back(&source);
      }
   }
   return dependents;
}


AssetSource*
AssetDatabase::FindSourceForEdit(const AssetId sourceId) {
   const auto found = std::ranges::find(m_Sources, sourceId, &AssetSource::id);
   return found != m_Sources.end() ? &*found : nullptr;
}


const AssetInfo*
AssetDatabase::FindAsset(const AssetId id) const {
   const auto found = m_AssetIndex.find(id);
   if (found == m_AssetIndex.end()) {
      return nullptr;
   }
   return &m_Sources[found->second.first].assets[found->second.second];
}


const std::vector<std::filesystem::path>&
AssetDatabase::GetOrphanedMetaFiles() const {
   return m_OrphanedMetaFiles;
}


const std::vector<SourceWithoutId>&
AssetDatabase::GetSourcesWithoutId() const {
   return m_SourcesWithoutId;
}


AssetSource&
AssetDatabase::FindSourceForSettings(const AssetId sourceId, const bool isModelWanted) {
   AssetSource* source = FindSourceForEdit(sourceId);
   if (source == nullptr) {
      throw std::runtime_error(std::format("There is no source with id {}", sourceId));
   }
   const bool isKindRight = isModelWanted ? IsModelImporter(source->importer) : source->importer == AssetImporter::Texture;
   if (!isKindRight) {
      throw std::runtime_error(std::format("'{}' has no {} import settings", Filesystem::ToUtf8(source->path.generic_u8string()), isModelWanted ? "model" : "texture"));
   }
   // Its import is reading the .meta, and committing it would replace these settings with
   // those it read.
   if (IsCompiling(sourceId)) {
      throw std::runtime_error(std::format("'{}' is being compiled: change its settings once the compile is done", Filesystem::ToUtf8(source->path.generic_u8string())));
   }
   return *source;
}


void
AssetDatabase::SetImportSettings(const AssetId sourceId, const ModelImportSettings& settings) {
   AssetSource& source = FindSourceForSettings(sourceId, true);
   if (!(settings.scale > 0.0f)) {
      throw std::runtime_error(std::format("The scale must be greater than zero, not {}", settings.scale));
   }
   WriteTextFile(GetMetaPath(m_AssetsDirectory / source.path), WriteMeta({.id = source.id, .importer = source.importer, .settings = settings}));
   source.settings = settings;
   UpdateState(source);
}


void
AssetDatabase::SetImportSettings(const AssetId sourceId, const TextureImportSettings& settings) {
   AssetSource& source = FindSourceForSettings(sourceId, false);
   WriteTextFile(GetMetaPath(m_AssetsDirectory / source.path), WriteMeta({.id = source.id, .importer = source.importer, .textureSettings = settings}));
   source.textureSettings = settings;
   UpdateState(source);
}


void
AssetDatabase::RebuildAssetIndex() {
   m_AssetIndex.clear();
   for (std::size_t sourceIndex = 0; sourceIndex < m_Sources.size(); ++sourceIndex) {
      const std::vector<AssetInfo>& assets = m_Sources[sourceIndex].assets;
      for (std::size_t assetIndex = 0; assetIndex < assets.size(); ++assetIndex) {
         m_AssetIndex.emplace(assets[assetIndex].id, std::pair{sourceIndex, assetIndex});
      }
   }
}

}
