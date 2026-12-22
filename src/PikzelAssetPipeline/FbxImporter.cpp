#include "PikzelAssetPipeline/FbxImporter.h"
#include "Pikzel/Asset/Tangents.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "PikzelAssetPipeline/ImageFile.h"

#include <ufbx.h>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <execution>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace Pikzel {

namespace {

// The rate, in frames per second, at which ufbx resamples animation curves that are not
// already keyed at least this densely (ufbx_bake_opts::resample_rate). Higher than the usual
// clip sample rate, so that SplitModel's own resampling to the clip rate starts from an
// accurate curve rather than resampling an already coarse one.
constexpr double s_BakeSampleRate = 60.0;


struct SceneDeleter {
   void operator()(ufbx_scene* scene) const {
      ufbx_free_scene(scene);
   }
};
using ScenePtr = std::unique_ptr<ufbx_scene, SceneDeleter>;


struct BakedAnimDeleter {
   void operator()(ufbx_baked_anim* anim) const {
      ufbx_free_baked_anim(anim);
   }
};
using BakedAnimPtr = std::unique_ptr<ufbx_baked_anim, BakedAnimDeleter>;


// One source image for a texture: either bytes embedded in the FBX file (which stay valid as
// long as the scene does) or a file on disk.
struct ImageSource {
   std::span<const std::byte> content;
   std::filesystem::path path;
};


// An image to decode once every material has been imported. Most are a single texture,
// decoded as it is. A material's separate roughness and metalness textures are instead
// packed into one image, with roughness in green and metalness in blue, the layout
// MaterialData's metalnessRoughnessImage has (and glTF's).
struct PendingImage {
   std::optional<ImageSource> source;
   bool isPacked = false;
   std::optional<ImageSource> roughness;
   std::optional<ImageSource> metalness;
   // The roughness texture holds glossiness (smoothness), the inverse of roughness.
   bool isRoughnessInverted = false;
};


// Identifies a mesh as placed by a node: the same FBX mesh with different materials becomes
// different meshes.
using MeshKey = std::pair<const ufbx_mesh*, std::vector<const ufbx_material*>>;


// State shared by the steps of one import.
struct ImportContext {
   const ufbx_scene& scene;
   std::filesystem::path directory;
   ModelData& model;
   // May be empty: then every image is decoded.
   const FindImageFileTexture& findTexture;

   // ufbx node typed_id -> ModelData::nodes index. The scene's implicit root node has none.
   std::vector<std::optional<uint32_t>> nodeIndices;
   // ufbx skin deformer typed_id -> ModelData::skins index.
   std::vector<std::optional<uint32_t>> skinIndices;
   std::map<MeshKey, uint32_t> meshIndices;

   // ModelData::images entries still to be decoded, parallel to it. Empty for a shared image.
   std::vector<PendingImage> pendingImages;
   // (first texture file index, second texture file index, packed) -> ModelData::images
   // index, so that a file used by several materials is decoded once.
   std::map<std::tuple<uint32_t, uint32_t, bool>, uint32_t> imageIndices;
   // Texture files that could not be found, each warned about once.
   std::set<uint32_t> missingTextureFiles;

   // Features present in the file that the importer skips, reported once at the end.
   std::set<std::string> ignoredFeatures;
};


std::string
ToString(const ufbx_string& text) {
   return {text.data, text.length};
}


uint32_t
ToUint32(const std::size_t value, const std::string_view what) {
   if (value > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error(std::format("Too many {} ({})", what, value));
   }
   return static_cast<uint32_t>(value);
}


std::string
DescribeError(const ufbx_error& error) {
   std::string description = ToString(error.description);
   if (error.info_length > 0) {
      description += std::format(" ({})", std::string_view(error.info, error.info_length));
   }
   return description;
}


ScenePtr
LoadScene(const std::filesystem::path& path, const bool isGeometryNeeded) {
   ufbx_load_opts options = {};

   // Convert to the engine's space: right-handed, Y up, metres. MODIFY_GEOMETRY folds the
   // conversion into the nodes' transforms and scales the vertices to match, rather than
   // leaving it as a transform on the root node, which the importer does not keep.
   options.target_axes = ufbx_axes_right_handed_y_up;
   options.target_unit_meters = 1.0f;
   options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;

   // Geometry transforms move a node's attachments but not its children, which the engine's
   // hierarchy cannot express. They are moved into the mesh's vertices, or onto a helper node
   // between the node and its mesh where a mesh is shared by several nodes.
   options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_MODIFY_GEOMETRY;

   // Some FBX nodes do not inherit their parent's scale, as Maya's joints (with "segment scale
   // compensate") do not. Where that can be compensated for in the child's own transform it
   // is, and helper nodes are added where it cannot.
   options.inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_COMPENSATE;

   options.generate_missing_normals = true;
   // Skin weights of zero, below zero or NaN are removed, so that the four largest are the
   // four that matter.
   options.clean_skin_weights = true;
   // Blender writes its principled materials as Phong materials in a fixed way, from which
   // ufbx can recover the roughness and metalness values and textures.
   options.use_blender_pbr_material = true;

   if (!isGeometryNeeded) {
      options.ignore_geometry = true;
      options.ignore_animation = true;
   }

   const std::string utf8Path = Filesystem::ToUtf8(path);
   ufbx_error error = {};
   ScenePtr scene(ufbx_load_file_len(utf8Path.data(), utf8Path.size(), &options, &error));
   if (!scene) {
      throw std::runtime_error(std::format("Failed to load '{}': {}", utf8Path, DescribeError(error)));
   }
   return scene;
}


// ufbx_matrix is for column vectors (p' = M p), stored as four columns: the x, y and z axes
// and the translation. The engine uses row vectors (p' = p M), whose matrix is the
// transpose, so each column becomes a row.
rtm::matrix3x4f
ToRowVectorMatrix(const ufbx_matrix& matrix) {
   const auto row = [&](const std::size_t column, const float w) {
      const ufbx_vec3& c = matrix.cols[column];
      return rtm::vector_set(static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z), w);
   };
   return rtm::matrix3x4f{row(0, 0.0f), row(1, 0.0f), row(2, 0.0f), row(3, 1.0f)};
}


rtm::vqvf
ToVqv(const ufbx_transform& transform) {
   const ufbx_quat& r = transform.rotation;
   const ufbx_vec3& t = transform.translation;
   const ufbx_vec3& s = transform.scale;
   const auto rotation = rtm::quat_normalize(rtm::quat_set(static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.z), static_cast<float>(r.w)));
   return rtm::vqv_set(rotation, rtm::vector_set(static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.z)), rtm::vector_set(static_cast<float>(s.x), static_cast<float>(s.y), static_cast<float>(s.z)));
}


// --- Textures ---

// The last component of a path, whichever separator it uses: FBX files written on Windows
// hold backslash-separated paths, which other platforms would not split.
std::string_view
GetFileName(const std::string_view path) {
   const std::size_t separator = path.find_last_of("/\\");
   return separator == std::string_view::npos ? path : path.substr(separator + 1);
}


// Where an external texture file is, or nothing if it cannot be found. FBX files hold the
// path the texture had when the file was exported, both absolute and relative to the FBX
// file. A file made on another machine often holds paths that only existed there, so when
// neither exists, the texture's file name is looked for next to the FBX file and in a
// Textures folder beside or above it, which is how downloaded models are commonly laid out.
std::optional<std::filesystem::path>
FindTextureFile(const std::filesystem::path& directory, const ufbx_texture_file& file) {
   std::vector<std::filesystem::path> candidates;
   // ufbx resolves filename against the FBX file's directory.
   for (const ufbx_string& path : {file.filename, file.absolute_filename}) {
      if (path.length > 0) {
         candidates.push_back(Filesystem::FromUtf8(ToString(path)));
      }
   }
   for (const ufbx_string& path : {file.relative_filename, file.absolute_filename}) {
      const std::string_view name = GetFileName({path.data, path.length});
      if (!name.empty()) {
         const std::filesystem::path fileName = Filesystem::FromUtf8(name);
         candidates.push_back(directory / fileName);
         candidates.push_back(directory / "Textures" / fileName);
         candidates.push_back(directory.parent_path() / "Textures" / fileName);
      }
   }

   for (const std::filesystem::path& candidate : candidates) {
      std::error_code error;
      if (std::filesystem::is_regular_file(candidate, error)) {
         return std::filesystem::absolute(candidate, error).lexically_normal();
      }
   }
   return std::nullopt;
}


// The file texture behind a material map, or nothing if the map has no texture (or has one
// that is switched off). Layered and procedural textures are reduced to their first file
// texture, which is usually the one that matters.
const ufbx_texture*
GetFileTexture(ImportContext& context, const ufbx_material_map& map) {
   if (map.texture == nullptr || !map.texture_enabled) {
      return nullptr;
   }
   const ufbx_texture* texture = map.texture;
   if (texture->type != UFBX_TEXTURE_FILE) {
      context.ignoredFeatures.insert("layered and procedural textures (the first image is used)");
      if (texture->file_textures.count == 0) {
         return nullptr;
      }
      texture = texture->file_textures.data[0];
   }
   if (!texture->has_file) {
      return nullptr;
   }
   if (texture->has_uv_transform) {
      context.ignoredFeatures.insert("texture transforms");
   }
   if (texture->wrap_u != UFBX_WRAP_REPEAT || texture->wrap_v != UFBX_WRAP_REPEAT) {
      context.ignoredFeatures.insert("texture wrap modes other than repeat");
   }
   return texture;
}


// Where a texture's image comes from, or nothing (with a warning, once per file) if it is
// neither embedded nor found on disk.
std::optional<ImageSource>
FindImageSource(ImportContext& context, const ufbx_texture& texture) {
   const ufbx_texture_file& file = context.scene.texture_files.data[texture.file_index];
   if (file.content.size > 0) {
      return ImageSource{.content = std::span(static_cast<const std::byte*>(file.content.data), file.content.size)};
   }
   if (std::optional<std::filesystem::path> path = FindTextureFile(context.directory, file)) {
      return ImageSource{.path = std::move(*path)};
   }
   if (context.missingTextureFiles.insert(file.index).second) {
      PKZL_CORE_LOG_WARN("Texture '{}' was not found, and is left out", ToString(file.relative_filename.length > 0 ? file.relative_filename : file.filename));
   }
   return std::nullopt;
}


std::string
GetImageName(const ufbx_texture& texture) {
   const std::string name = ToString(texture.name);
   return name.empty() ? std::string(GetFileName({texture.relative_filename.data, texture.relative_filename.length})) : name;
}


// Resolves a texture to an image in ModelData::images, adding the image (still to be
// decoded) the first time it is used.
std::optional<uint32_t>
ImportTexture(ImportContext& context, const ufbx_texture* texture, const ColorSpace colorSpace) {
   if (texture == nullptr) {
      return std::nullopt;
   }
   const auto key = std::tuple(texture->file_index, uint32_t{0}, false);
   if (const auto it = context.imageIndices.find(key); it != context.imageIndices.end()) {
      const ImageData& image = context.model.images[it->second].image;
      if (image.colorSpace != colorSpace) {
         PKZL_CORE_LOG_WARN("Image '{}' is used both as color (sRGB) and as data (linear). It is imported as {}.", image.name, image.colorSpace == ColorSpace::Srgb ? "sRGB" : "linear");
      }
      return it->second;
   }

   std::optional<ImageSource> source = FindImageSource(context, *texture);
   if (!source) {
      return std::nullopt;
   }
   const uint32_t index = ToUint32(context.model.images.size(), "images");
   ModelImage& image = context.model.images.emplace_back();
   image.image.name = GetImageName(*texture);
   image.image.colorSpace = colorSpace;
   if (context.findTexture && !source->path.empty()) {
      image.sharedTexture = context.findTexture(source->path, colorSpace);
   }
   context.pendingImages.push_back(image.sharedTexture ? PendingImage{} : PendingImage{.source = std::move(source)});
   context.imageIndices.emplace(key, index);
   return index;
}


// Packs a material's roughness and metalness textures (either may be missing) into one
// image, roughness in green and metalness in blue. If both are the same file, it is taken to
// be packed that way already, as glTF-style exporters write it.
std::optional<uint32_t>
ImportRoughnessMetalness(ImportContext& context, const ufbx_texture* roughness, const ufbx_texture* metalness, const bool isRoughnessInverted) {
   if (roughness == nullptr && metalness == nullptr) {
      return std::nullopt;
   }
   if (roughness != nullptr && metalness != nullptr && roughness->file_index == metalness->file_index && !isRoughnessInverted) {
      return ImportTexture(context, roughness, ColorSpace::Linear);
   }

   constexpr uint32_t none = std::numeric_limits<uint32_t>::max();
   const auto key = std::tuple(roughness ? roughness->file_index : none, metalness ? metalness->file_index : none, true);
   if (const auto it = context.imageIndices.find(key); it != context.imageIndices.end()) {
      return it->second;
   }

   PendingImage pending{.isPacked = true, .isRoughnessInverted = isRoughnessInverted};
   if (roughness != nullptr) {
      pending.roughness = FindImageSource(context, *roughness);
   }
   if (metalness != nullptr) {
      pending.metalness = FindImageSource(context, *metalness);
   }
   if (!pending.roughness && !pending.metalness) {
      return std::nullopt;
   }

   const uint32_t index = ToUint32(context.model.images.size(), "images");
   ImageData& image = context.model.images.emplace_back().image;
   image.name = std::format("{} + {}", roughness ? GetImageName(*roughness) : "(no roughness)", metalness ? GetImageName(*metalness) : "(no metalness)");
   image.colorSpace = ColorSpace::Linear;
   context.pendingImages.push_back(std::move(pending));
   context.imageIndices.emplace(key, index);
   return index;
}


ImageData
DecodeSource(const ImageSource& source, const ColorSpace colorSpace) {
   if (!source.content.empty()) {
      return DecodeImage(source.content, colorSpace);
   }
   try {
      return DecodeImage(Filesystem::ReadBinaryFile(source.path), colorSpace);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("'{}': {}", Filesystem::ToUtf8(source.path), e.what()));
   }
}


// Builds a packed roughness (green) and metalness (blue) image from the red channels of the
// two source images, which are greyscale. A missing source leaves its channel at 1, so that
// the material's factor alone sets that value. The sources must be the same size; if they
// are not, the metalness image is left out, as resizing one to match is not worth the code
// for a case that well-made assets do not have.
ImageData
PackRoughnessMetalness(const PendingImage& pending) {
   std::optional<ImageData> roughness;
   std::optional<ImageData> metalness;
   if (pending.roughness) {
      roughness = DecodeSource(*pending.roughness, ColorSpace::Linear);
   }
   if (pending.metalness) {
      metalness = DecodeSource(*pending.metalness, ColorSpace::Linear);
   }
   // Repacking block-compressed channels would mean decompressing and recompressing them.
   if ((roughness && IsBlockCompressed(roughness->format)) || (metalness && IsBlockCompressed(metalness->format))) {
      throw std::runtime_error("Separate roughness and metalness images cannot be combined when they are block-compressed (DDS)");
   }
   if ((roughness && roughness->mipCount > 1) || (metalness && metalness->mipCount > 1)) {
      throw std::runtime_error("Separate roughness and metalness images cannot be combined when they have mip levels of their own (DDS)");
   }
   if (roughness && metalness && (roughness->width != metalness->width || roughness->height != metalness->height)) {
      PKZL_CORE_LOG_WARN("Roughness image is {}x{} but metalness image is {}x{}; the metalness image is left out", roughness->width, roughness->height, metalness->width, metalness->height);
      metalness.reset();
   }

   const ImageData& shape = roughness ? *roughness : *metalness;
   ImageData packed;
   packed.width = shape.width;
   packed.height = shape.height;
   packed.mipCount = 1;
   packed.colorSpace = ColorSpace::Linear;
   packed.texels.assign(static_cast<std::size_t>(packed.width) * packed.height * 4, std::byte{255});
   for (std::size_t i = 0; i < packed.texels.size(); i += 4) {
      packed.texels[i] = std::byte{0};
      if (roughness) {
         const std::byte value = roughness->texels[i];
         packed.texels[i + 1] = pending.isRoughnessInverted ? std::byte{255} ^ value : value;
      }
      if (metalness) {
         packed.texels[i + 2] = metalness->texels[i];
      }
   }
   return packed;
}


// Decodes every imported image the model does not share and builds its mip chain, in
// parallel, as GltfImporter does (see DecodeImages there for why it is arranged this way).
void
DecodeImages(ImportContext& context) {
   std::vector<std::exception_ptr> errors(context.model.images.size());
   // Logged after the loop, in the images' order, from the importing thread: messages logged
   // on the parallel algorithm's threads would come out in a different order each time, and
   // escape the asset database's Log::Capture.
   std::vector<std::string> warnings(context.model.images.size());
   const auto indices = std::views::iota(std::size_t{0}, context.model.images.size());
   std::for_each(std::execution::par, indices.begin(), indices.end(), [&](const std::size_t i) {
      if (context.model.images[i].sharedTexture) {
         return;
      }
      ImageData& image = context.model.images[i].image;
      try {
         const PendingImage& pending = context.pendingImages[i];
         std::string name = std::move(image.name);
         image = pending.isPacked ? PackRoughnessMetalness(pending) : DecodeSource(*pending.source, image.colorSpace);
         image.name = std::move(name);
         // DDS images bring their own mip levels, and block-compressed ones cannot be
         // filtered on the CPU.
         if (image.mipCount == 1 && !IsBlockCompressed(image.format)) {
            GenerateMipChain(image);
         } else if (image.mipCount == 1 && std::max(image.width, image.height) > 4) {
            warnings[i] = std::format("Image '{}' is block-compressed with no mip levels, so it will alias when drawn small", image.name);
         }
      } catch (const std::exception& e) {
         errors[i] = std::make_exception_ptr(std::runtime_error(std::format("Image '{}': {}", image.name, e.what())));
      }
   });
   for (const std::string& warning : warnings) {
      if (!warning.empty()) {
         PKZL_CORE_LOG_WARN("{}", warning);
      }
   }
   for (const std::exception_ptr& error : errors) {
      if (error) {
         std::rethrow_exception(error);
      }
   }
}


// --- Materials ---

// A value from a map, clamped to [0, 1]. Where a texture is connected the value is 1, as the
// texture replaces it (see ImportMaterial).
float
GetUnitValue(const ufbx_material_map& map, const bool hasTexture) {
   return hasTexture ? 1.0f : std::clamp(static_cast<float>(map.value_real), 0.0f, 1.0f);
}


// The physically based shading models ufbx maps (3ds Max Physical, Autodesk Standard Surface,
// Blender's Principled BSDF) define their coat, sheen and thin film much as OpenPBR does, which
// was derived from Standard Surface, so their values carry over as glTF's do. The coat is not
// darkened, as for glTF imports (see ImportClearcoat in GltfImporter.cpp): the tools that write
// these files show coats without OpenPBR's darkening (Standard Surface's coat_affect_color is a
// different, artistic control). Scalar textures are single-channel images, which the renderer
// reads from whichever channel the glTF packing uses (red, green or alpha): red and green
// read a grey image's value, but alpha does not, so a sheen roughness texture is left out.
void
ImportCoat(ImportContext& context, const ufbx_material& fbxMaterial, MaterialData& material) {
   const ufbx_material_pbr_maps& pbr = fbxMaterial.pbr;
   if (!fbxMaterial.features.coat.enabled || !(pbr.coat_factor.value_real > 0.0)) {
      return;
   }
   material.coatWeightImage = ImportTexture(context, GetFileTexture(context, pbr.coat_factor), ColorSpace::Linear);
   material.coatWeight = GetUnitValue(pbr.coat_factor, material.coatWeightImage.has_value());
   material.coatRoughnessImage = ImportTexture(context, GetFileTexture(context, pbr.coat_roughness), ColorSpace::Linear);
   material.coatRoughness = GetUnitValue(pbr.coat_roughness, material.coatRoughnessImage.has_value());
   const ufbx_vec3& color = pbr.coat_color.value_vec3;
   material.coatColor = {std::clamp(static_cast<float>(color.x), 0.0f, 1.0f), std::clamp(static_cast<float>(color.y), 0.0f, 1.0f), std::clamp(static_cast<float>(color.z), 0.0f, 1.0f)};
   if (pbr.coat_ior.has_value && pbr.coat_ior.value_real > 0.0) {
      material.coatIor = static_cast<float>(pbr.coat_ior.value_real);
   }
   material.coatDarkening = 0.0f;
   material.coatNormalImage = ImportTexture(context, GetFileTexture(context, pbr.coat_normal), ColorSpace::Linear);
}


// Sheen becomes fuzz, as glTF's does (see ImportSheen in GltfImporter.cpp), but these models give
// sheen a weight of its own, so the weight and color carry over directly.
void
ImportSheen(ImportContext& context, const ufbx_material& fbxMaterial, MaterialData& material) {
   const ufbx_material_pbr_maps& pbr = fbxMaterial.pbr;
   if (!fbxMaterial.features.sheen.enabled || !(pbr.sheen_factor.value_real > 0.0)) {
      return;
   }
   material.fuzzWeight = std::clamp(static_cast<float>(pbr.sheen_factor.value_real), 0.0f, 1.0f);
   material.fuzzColorImage = ImportTexture(context, GetFileTexture(context, pbr.sheen_color), ColorSpace::Srgb);
   if (!material.fuzzColorImage) {
      const ufbx_vec3& color = pbr.sheen_color.value_vec3;
      material.fuzzColor = {std::clamp(static_cast<float>(color.x), 0.0f, 1.0f), std::clamp(static_cast<float>(color.y), 0.0f, 1.0f), std::clamp(static_cast<float>(color.z), 0.0f, 1.0f)};
   }
   material.fuzzRoughness = std::clamp(static_cast<float>(pbr.sheen_roughness.value_real), 0.0f, 1.0f);
}


// Transmission, as these models define it (Standard Surface's, from which OpenPBR's comes): a
// weight (with a texture), a color, and a depth that turns the color into absorption. The depth
// is in the file's units, which are converted to metres. FBX has no thickness, so a transmissive
// solid imports with none, which refracts and absorbs nothing until one is given in the editor;
// a surface marked thin-walled needs none.
void
ImportTransmission(ImportContext& context, const ufbx_material& fbxMaterial, MaterialData& material) {
   const ufbx_material_pbr_maps& pbr = fbxMaterial.pbr;
   if (!fbxMaterial.features.transmission.enabled || !(pbr.transmission_factor.value_real > 0.0)) {
      return;
   }
   material.transmissionWeightImage = ImportTexture(context, GetFileTexture(context, pbr.transmission_factor), ColorSpace::Linear);
   material.transmissionWeight = GetUnitValue(pbr.transmission_factor, material.transmissionWeightImage.has_value());
   const ufbx_vec3& color = pbr.transmission_color.value_vec3;
   material.transmissionColor = {std::clamp(static_cast<float>(color.x), 0.0f, 1.0f), std::clamp(static_cast<float>(color.y), 0.0f, 1.0f), std::clamp(static_cast<float>(color.z), 0.0f, 1.0f)};
   // FBX's default unit, where the file gives none, is the centimetre.
   const double unitMeters = context.scene.settings.original_unit_meters > 0.0 ? context.scene.settings.original_unit_meters : 0.01;
   const double depth = pbr.transmission_depth.value_real * unitMeters;
   material.transmissionDepth = depth > 0.0 ? static_cast<float>(depth) : 0.0f;
   material.isThinWalled = fbxMaterial.features.thin_walled.enabled;
}


// A thin film's thickness is in nanometres in these models, as in glTF, and in micrometres in
// OpenPBR.
void
ImportThinFilm(const ufbx_material& fbxMaterial, MaterialData& material) {
   const ufbx_material_pbr_maps& pbr = fbxMaterial.pbr;
   if (!(pbr.thin_film_thickness.value_real > 0.0)) {
      return;
   }
   material.thinFilmWeight = pbr.thin_film_factor.has_value ? std::clamp(static_cast<float>(pbr.thin_film_factor.value_real), 0.0f, 1.0f) : 1.0f;
   material.thinFilmThickness = static_cast<float>(pbr.thin_film_thickness.value_real) * 1e-3f;
   if (pbr.thin_film_ior.has_value && pbr.thin_film_ior.value_real > 0.0) {
      material.thinFilmIor = static_cast<float>(pbr.thin_film_ior.value_real);
   }
}


// Converts an FBX material into an OpenPBR one. ufbx presents every shading model through the
// same physically based maps, which carry over as glTF's do (see ImportMaterial in
// GltfImporter.cpp): base color, metalness and roughness as they are, and emission converted
// from its unitless value with SetGltfEmission.
MaterialData
ImportMaterial(ImportContext& context, const ufbx_material& fbxMaterial) {
   MaterialData material;
   material.name = ToString(fbxMaterial.name);
   const ufbx_material_pbr_maps& pbr = fbxMaterial.pbr;

   // A connected texture replaces the color or value it is connected to, as it does in the
   // tools that write FBX files, so the factor is 1 (white) wherever there is a texture.
   // Otherwise the value stands alone. ufbx gives every map a value, with sensible defaults
   // for those the file does not set.
   const ufbx_texture* baseColorTexture = GetFileTexture(context, pbr.base_color);
   material.baseColorImage = ImportTexture(context, baseColorTexture, ColorSpace::Srgb);
   if (material.baseColorImage) {
      material.baseColor = {1.0f, 1.0f, 1.0f};
   } else {
      const ufbx_vec4& color = pbr.base_color.value_vec4;
      const auto factor = static_cast<float>(pbr.base_factor.has_value ? pbr.base_factor.value_real : 1.0);
      material.baseColor = {std::clamp(static_cast<float>(color.x) * factor, 0.0f, 1.0f), std::clamp(static_cast<float>(color.y) * factor, 0.0f, 1.0f), std::clamp(static_cast<float>(color.z) * factor, 0.0f, 1.0f)};
   }

   // Some shading models (3ds Max Physical, V-Ray) can give glossiness rather than roughness.
   // ufbx then moves the texture to the glossiness map, and inverts the value itself.
   //
   // FBX's own Lambert and Phong models have no roughness at all, only a specular exponent
   // (shininess). ufbx turns a shininess value into a roughness, but a texture connected to
   // the exponent comes through unchanged as the roughness texture. Such textures are gloss
   // maps (Mixamo's "_Gloss" images, for example): bright where the surface is shiny. Read
   // as roughness, they would make matte skin and cloth glossy and glossy surfaces matte, so
   // they are inverted. Blender writes its roughness texture to the same property, but ufbx
   // gives its materials a shading model of their own, which this leaves alone.
   const bool isLegacyShadingModel = fbxMaterial.shader_type == UFBX_SHADER_FBX_LAMBERT || fbxMaterial.shader_type == UFBX_SHADER_FBX_PHONG;
   const bool isGlossMap = isLegacyShadingModel && pbr.roughness.texture != nullptr && pbr.roughness.texture == fbxMaterial.fbx.specular_exponent.texture;
   const bool isGlossiness = fbxMaterial.features.roughness_as_glossiness.enabled || isGlossMap;
   const ufbx_texture* roughnessTexture = GetFileTexture(context, fbxMaterial.features.roughness_as_glossiness.enabled ? pbr.glossiness : pbr.roughness);
   const ufbx_texture* metalnessTexture = GetFileTexture(context, pbr.metalness);
   material.metalnessRoughnessImage = ImportRoughnessMetalness(context, roughnessTexture, metalnessTexture, isGlossiness);
   material.specularRoughness = roughnessTexture && material.metalnessRoughnessImage ? 1.0f : std::clamp(static_cast<float>(pbr.roughness.value_real), 0.0f, 1.0f);
   material.baseMetalness = metalnessTexture && material.metalnessRoughnessImage ? 1.0f : std::clamp(static_cast<float>(pbr.metalness.value_real), 0.0f, 1.0f);

   // A Phong material's specular color scales its highlight, which is the role
   // KHR_materials_specular's color has. Only a connected texture is taken over, as a
   // specular color map. The plain color is left out: tools write their own defaults there
   // (white, or Maya's 50% grey), which say nothing about the surface, and taking them as
   // tints of the 4% reflectance every dielectric already has would dim highlights for no
   // reason. Physically based shading models are left alone too: their specular weights
   // and colors mean different things in each.
   if (isLegacyShadingModel) {
      material.specularColorImage = ImportTexture(context, GetFileTexture(context, pbr.specular_color), ColorSpace::Srgb);
   }

   material.normalImage = ImportTexture(context, GetFileTexture(context, pbr.normal_map), ColorSpace::Linear);
   material.occlusionImage = ImportTexture(context, GetFileTexture(context, pbr.ambient_occlusion), ColorSpace::Linear);

   // FBX emission is unitless, like glTF's, so it is converted to nits the same way.
   const auto emissionFactor = static_cast<float>(pbr.emission_factor.has_value ? pbr.emission_factor.value_real : 1.0);
   material.emissionColorImage = ImportTexture(context, GetFileTexture(context, pbr.emission_color), ColorSpace::Srgb);
   if (material.emissionColorImage) {
      SetGltfEmission(material, {emissionFactor, emissionFactor, emissionFactor});
   } else {
      const ufbx_vec3& color = pbr.emission_color.value_vec3;
      SetGltfEmission(material, {static_cast<float>(color.x) * emissionFactor, static_cast<float>(color.y) * emissionFactor, static_cast<float>(color.z) * emissionFactor});
   }

   // Opacity: a value below 1 blends the whole surface. An opacity texture can only be used if
   // it is the base color texture, whose alpha the renderer reads, and is then taken as a
   // cut-out, which is what such textures (foliage, hair cards, fences) almost always are.
   const ufbx_texture* opacityTexture = GetFileTexture(context, pbr.opacity);
   const auto opacity = static_cast<float>(pbr.opacity.has_value ? pbr.opacity.value_real : 1.0);
   if (opacityTexture != nullptr) {
      if (baseColorTexture != nullptr && opacityTexture->file_index == baseColorTexture->file_index) {
         material.alphaMode = AlphaMode::Mask;
      } else {
         context.ignoredFeatures.insert("opacity textures other than the base color texture");
      }
   } else if (opacity < 1.0f) {
      material.alphaMode = AlphaMode::Blend;
      material.geometryOpacity = std::clamp(opacity, 0.0f, 1.0f);
   }

   material.isDoubleSided = fbxMaterial.features.double_sided.enabled;

   // Only physically based shading models have these. ufbx also maps a Phong material's
   // transparency to transmission, but that is covered by opacity above.
   if (fbxMaterial.features.pbr.enabled) {
      ImportTransmission(context, fbxMaterial, material);
      ImportCoat(context, fbxMaterial, material);
      ImportSheen(context, fbxMaterial, material);
      ImportThinFilm(fbxMaterial, material);
   }
   return material;
}


// --- Meshes ---

// One corner of a triangle: a vertex and its skinning data (all zero for an unskinned mesh),
// kept together so that identical corners can be merged into one vertex by comparing bytes.
struct Corner {
   MeshVertex vertex;
   SkinVertex skin;
};

static_assert(sizeof(Corner) == sizeof(MeshVertex) + sizeof(SkinVertex), "Corner must have no padding, as ufbx_generate_indices compares bytes");


// A vertex's skinning data: its four largest weights (ufbx sorts them, largest first),
// scaled to sum to 1. A vertex with no weight at all is bound wholly to the first joint.
SkinVertex
GetSkinVertex(const ufbx_skin_deformer& skin, const uint32_t vertex) {
   SkinVertex result;
   if (vertex >= skin.vertices.count) {
      result.weights = {1.0f, 0.0f, 0.0f, 0.0f};
      return result;
   }
   const ufbx_skin_vertex& skinVertex = skin.vertices.data[vertex];
   const uint32_t count = std::min(skinVertex.num_weights, 4u);
   float sum = 0.0f;
   for (uint32_t k = 0; k < count; ++k) {
      const ufbx_skin_weight& weight = skin.weights.data[skinVertex.weight_begin + k];
      result.joints[k] = static_cast<uint16_t>(weight.cluster_index);
      result.weights[k] = static_cast<float>(weight.weight);
      sum += result.weights[k];
   }
   if (sum > 0.0f) {
      for (float& weight : result.weights) {
         weight /= sum;
      }
   } else {
      result = {.weights = {1.0f, 0.0f, 0.0f, 0.0f}};
   }
   return result;
}


Corner
GetCorner(const ufbx_mesh& mesh, const ufbx_skin_deformer* skin, const uint32_t index) {
   Corner corner = {};
   const ufbx_vec3 position = mesh.vertex_position.values.data[mesh.vertex_position.indices.data[index]];
   corner.vertex.position = {static_cast<float>(position.x), static_cast<float>(position.y), static_cast<float>(position.z)};
   if (mesh.vertex_normal.exists) {
      const ufbx_vec3 normal = mesh.vertex_normal.values.data[mesh.vertex_normal.indices.data[index]];
      corner.vertex.normal = {static_cast<float>(normal.x), static_cast<float>(normal.y), static_cast<float>(normal.z)};
   }
   if (mesh.vertex_uv.exists) {
      // FBX puts (0, 0) at the bottom-left of an image; the engine at the top-left.
      const ufbx_vec2 uv = mesh.vertex_uv.values.data[mesh.vertex_uv.indices.data[index]];
      corner.vertex.uv = {static_cast<float>(uv.x), 1.0f - static_cast<float>(uv.y)};
   }
   if (skin != nullptr) {
      corner.skin = GetSkinVertex(*skin, mesh.vertex_indices.data[index]);
   }
   return corner;
}


// The materials a node gives its mesh's material parts. A node can override the mesh's own
// materials, so instances of one mesh can look different.
std::vector<const ufbx_material*>
GetInstanceMaterials(const ufbx_node& node, const ufbx_mesh& mesh) {
   std::vector<const ufbx_material*> materials;
   for (std::size_t i = 0; i < mesh.material_parts.count; ++i) {
      if (i < node.materials.count) {
         materials.push_back(node.materials.data[i]);
      } else if (i < mesh.materials.count) {
         materials.push_back(mesh.materials.data[i]);
      } else {
         materials.push_back(nullptr);
      }
   }
   return materials;
}


// Appends one material part of a mesh, triangulated, as a submesh.
void
ImportMeshPart(ImportContext& context, const ufbx_mesh& fbxMesh, const ufbx_mesh_part& part, const std::optional<uint32_t> material, MeshData& mesh) {
   ModelData& model = context.model;
   const ufbx_skin_deformer* skin = fbxMesh.skin_deformers.count > 0 ? fbxMesh.skin_deformers.data[0] : nullptr;

   // Triangulate each polygon, and give each triangle corner its own vertex for now.
   std::vector<Corner> corners;
   corners.reserve(part.num_triangles * 3);
   std::vector<uint32_t> triangleIndices(fbxMesh.max_face_triangles * 3);
   for (std::size_t i = 0; i < part.face_indices.count; ++i) {
      const uint32_t faceIndex = part.face_indices.data[i];
      if (fbxMesh.face_hole.count > faceIndex && fbxMesh.face_hole.data[faceIndex]) {
         context.ignoredFeatures.insert("polygons marked as holes (left out)");
         continue;
      }
      const uint32_t triangleCount = ufbx_triangulate_face(triangleIndices.data(), triangleIndices.size(), &fbxMesh, fbxMesh.faces.data[faceIndex]);
      for (uint32_t k = 0; k < triangleCount * 3; ++k) {
         corners.push_back(GetCorner(fbxMesh, skin, triangleIndices[k]));
      }
   }
   if (corners.empty()) {
      return;
   }

   // Merge identical corners into shared vertices. ufbx_generate_indices moves the unique
   // corners to the front of the array, in order, and writes an index per corner.
   std::vector<uint32_t> indices(corners.size());
   const ufbx_vertex_stream stream = {.data = corners.data(), .vertex_count = corners.size(), .vertex_size = sizeof(Corner)};
   ufbx_error error = {};
   const std::size_t vertexCount = ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, &error);
   if (error.type != UFBX_ERROR_NONE) {
      throw std::runtime_error(std::format("Mesh '{}': {}", mesh.name, DescribeError(error)));
   }
   corners.resize(vertexCount);

   std::vector<MeshVertex> vertices;
   std::vector<SkinVertex> skinVertices;
   vertices.reserve(corners.size());
   for (const Corner& corner : corners) {
      vertices.push_back(corner.vertex);
      if (skin != nullptr) {
         skinVertices.push_back(corner.skin);
      }
   }

   // Tangents are generated for every mesh with texture coordinates, not only those whose
   // imported material has a normal map: a material with one can be assigned later, and the
   // vertex has room for a tangent either way.
   if (fbxMesh.vertex_uv.exists) {
      GenerateTangents(vertices, skinVertices, indices);
   } else if (material && NeedsTangents(model.materials[*material])) {
      context.ignoredFeatures.insert("normal maps on meshes without texture coordinates");
   }

   SubmeshData submesh;
   submesh.firstIndex = ToUint32(model.indices.size(), "indices");
   submesh.indexCount = ToUint32(indices.size(), "indices");
   submesh.baseVertex = ToUint32(model.vertices.size(), "vertices");
   submesh.vertexCount = ToUint32(vertices.size(), "vertices");
   submesh.material = material;

   auto boundsMin = rtm::vector_set(std::numeric_limits<float>::max());
   auto boundsMax = rtm::vector_set(std::numeric_limits<float>::lowest());
   for (const MeshVertex& vertex : vertices) {
      const auto position = rtm::vector_load3(vertex.position.data());
      boundsMin = rtm::vector_min(boundsMin, position);
      boundsMax = rtm::vector_max(boundsMax, position);
   }
   submesh.bounds = {boundsMin, boundsMax};

   // ModelData::skinVertices is either empty or parallel to vertices (see GltfImporter's
   // ImportPrimitive, which keeps it the same way).
   if (!skinVertices.empty() || !model.skinVertices.empty()) {
      model.skinVertices.resize(model.vertices.size());
      if (skinVertices.empty()) {
         skinVertices.resize(vertices.size());
      }
      model.skinVertices.insert(model.skinVertices.end(), skinVertices.begin(), skinVertices.end());
   }
   model.vertices.insert(model.vertices.end(), vertices.begin(), vertices.end());
   model.indices.insert(model.indices.end(), indices.begin(), indices.end());
   mesh.submeshes.push_back(submesh);
}


// The ModelData::meshes index of a mesh as a node places it, importing it the first time
// that mesh is placed with those materials.
uint32_t
ImportMeshInstance(ImportContext& context, const ufbx_node& node, const std::vector<std::optional<uint32_t>>& materialIndices) {
   const ufbx_mesh& fbxMesh = *node.mesh;
   MeshKey key{&fbxMesh, GetInstanceMaterials(node, fbxMesh)};
   if (const auto it = context.meshIndices.find(key); it != context.meshIndices.end()) {
      return it->second;
   }

   MeshData mesh;
   mesh.name = ToString(fbxMesh.name);
   if (mesh.name.empty()) {
      mesh.name = ToString(node.name);
   }
   mesh.isSkinned = fbxMesh.skin_deformers.count > 0;
   if (fbxMesh.skin_deformers.count > 1) {
      context.ignoredFeatures.insert("meshes with more than one skin (the first is used)");
   }
   if (fbxMesh.blend_deformers.count > 0) {
      context.ignoredFeatures.insert("blend shapes");
   }
   if (fbxMesh.vertex_color.exists) {
      context.ignoredFeatures.insert("vertex colors");
   }
   if (fbxMesh.uv_sets.count > 1) {
      context.ignoredFeatures.insert("texture coordinate sets other than the first");
   }

   for (std::size_t i = 0; i < fbxMesh.material_parts.count; ++i) {
      const ufbx_material* fbxMaterial = key.second[i];
      const std::optional<uint32_t> material = fbxMaterial != nullptr ? materialIndices[fbxMaterial->typed_id] : std::nullopt;
      ImportMeshPart(context, fbxMesh, fbxMesh.material_parts.data[i], material, mesh);
   }

   if (mesh.submeshes.empty()) {
      mesh.bounds = {rtm::vector_zero(), rtm::vector_zero()};
   } else {
      mesh.bounds = mesh.submeshes.front().bounds;
      for (const SubmeshData& submesh : mesh.submeshes) {
         mesh.bounds.min = rtm::vector_min(mesh.bounds.min, submesh.bounds.min);
         mesh.bounds.max = rtm::vector_max(mesh.bounds.max, submesh.bounds.max);
      }
   }

   const uint32_t index = ToUint32(context.model.meshes.size(), "meshes");
   context.model.meshes.push_back(std::move(mesh));
   context.meshIndices.emplace(std::move(key), index);
   return index;
}


// --- Nodes and skins ---

// Creates a ModelData node for every node of the scene but its implicit root, whose children
// become the model's root nodes. Nodes are visited depth first, so that each comes after its
// parent, with an explicit stack so that a deep hierarchy cannot overflow the call stack.
void
ImportNodes(ImportContext& context) {
   const ufbx_scene& scene = context.scene;
   ModelData& model = context.model;
   context.nodeIndices.assign(scene.nodes.count, std::nullopt);

   std::vector<std::pair<const ufbx_node*, std::optional<uint32_t>>> stack;
   for (std::size_t i = scene.root_node->children.count; i-- > 0;) {
      stack.emplace_back(scene.root_node->children.data[i], std::nullopt);
   }
   while (!stack.empty()) {
      const auto [fbxNode, parent] = stack.back();
      stack.pop_back();

      const uint32_t index = ToUint32(model.nodes.size(), "nodes");
      context.nodeIndices[fbxNode->typed_id] = index;
      NodeData& node = model.nodes.emplace_back();
      node.name = ToString(fbxNode->name);
      node.localTransform = ToVqv(fbxNode->local_transform);
      node.parent = parent;
      if (parent) {
         model.nodes[*parent].children.push_back(index);
      } else {
         model.rootNodes.push_back(index);
      }

      if (fbxNode->light != nullptr) {
         context.ignoredFeatures.insert("lights");
      }
      if (fbxNode->camera != nullptr) {
         context.ignoredFeatures.insert("cameras");
      }

      // Pushed in reverse, so that children are visited (and numbered) in the file's order.
      for (std::size_t i = fbxNode->children.count; i-- > 0;) {
         stack.emplace_back(fbxNode->children.data[i], index);
      }
   }
}


SkinData
ImportSkin(const ImportContext& context, const ufbx_skin_deformer& deformer) {
   SkinData skin;
   skin.name = ToString(deformer.name);
   if (deformer.clusters.count > std::numeric_limits<uint16_t>::max() + 1u) {
      throw std::runtime_error(std::format("Skin '{}' has {} bones, more than a vertex can name", skin.name, deformer.clusters.count));
   }
   for (std::size_t i = 0; i < deformer.clusters.count; ++i) {
      const ufbx_skin_cluster& cluster = *deformer.clusters.data[i];
      const std::optional<uint32_t> joint = cluster.bone_node != nullptr ? context.nodeIndices[cluster.bone_node->typed_id] : std::nullopt;
      if (!joint) {
         throw std::runtime_error(std::format("Skin '{}' has a bone that is not in the scene", skin.name));
      }
      skin.joints.push_back(*joint);
      // geometry_to_bone takes a vertex from the mesh's space, in the pose the mesh was bound
      // in, into the bone's space: what the engine calls the inverse bind matrix.
      skin.inverseBindMatrices.push_back(ToRowVectorMatrix(cluster.geometry_to_bone));
   }
   return skin;
}


// Gives each node its mesh (and, for a skinned mesh, its skin).
void
ImportNodeMeshes(ImportContext& context, const std::vector<std::optional<uint32_t>>& materialIndices) {
   const ufbx_scene& scene = context.scene;
   for (std::size_t i = 0; i < scene.nodes.count; ++i) {
      const ufbx_node& fbxNode = *scene.nodes.data[i];
      const std::optional<uint32_t> index = context.nodeIndices[fbxNode.typed_id];
      if (!index || fbxNode.mesh == nullptr) {
         continue;
      }
      const uint32_t mesh = ImportMeshInstance(context, fbxNode, materialIndices);
      context.model.nodes[*index].mesh = mesh;
      if (fbxNode.mesh->skin_deformers.count > 0) {
         context.model.nodes[*index].skin = context.skinIndices[fbxNode.mesh->skin_deformers.data[0]->typed_id];
      }
   }
}


// --- Animation ---

template<typename Key, typename ToValue>
void
AddChannel(AnimationData& animation, const uint32_t node, const AnimationPath path, const Key* keys, const std::size_t count, ToValue toValue) {
   if (count == 0) {
      return;
   }
   AnimationChannelData channel;
   channel.node = node;
   channel.path = path;
   channel.interpolation = AnimationInterpolation::Linear;
   channel.times.reserve(count);
   channel.values.reserve(count);
   for (std::size_t i = 0; i < count; ++i) {
      const auto time = static_cast<float>(keys[i].time);
      // Baked keys are in increasing order, but two very close double-precision times can be
      // equal as floats. A key that does not move time forward is dropped.
      if (!channel.times.empty() && time <= channel.times.back()) {
         continue;
      }
      channel.times.push_back(time);
      channel.values.push_back(toValue(keys[i].value));
   }
   animation.channels.push_back(std::move(channel));
}


// Bakes an animation stack into linearly interpolated keys per node (see ufbx_bake_anim): FBX
// curves are cubic, per Euler angle and per property, in several rotation orders, so they are
// evaluated by ufbx rather than kept as they are.
AnimationData
ImportAnimation(ImportContext& context, const ufbx_anim_stack& stack) {
   ufbx_bake_opts options = {};
   options.trim_start_time = true;
   options.resample_rate = s_BakeSampleRate;
   ufbx_error error = {};
   const BakedAnimPtr baked(ufbx_bake_anim(&context.scene, stack.anim, &options, &error));
   if (!baked) {
      throw std::runtime_error(std::format("Failed to bake animation '{}': {}", ToString(stack.name), DescribeError(error)));
   }

   AnimationData animation;
   animation.name = ToString(stack.name);
   const auto toVector = [](const ufbx_vec3& v) {
      return rtm::vector_set(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z), 0.0f);
   };
   const auto toQuaternion = [](const ufbx_quat& q) {
      return rtm::vector_set(static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z), static_cast<float>(q.w));
   };
   for (std::size_t i = 0; i < baked->nodes.count; ++i) {
      const ufbx_baked_node& bakedNode = baked->nodes.data[i];
      const std::optional<uint32_t> node = context.nodeIndices[bakedNode.typed_id];
      if (!node) {
         continue;
      }
      AddChannel(animation, *node, AnimationPath::Translation, bakedNode.translation_keys.data, bakedNode.translation_keys.count, toVector);
      AddChannel(animation, *node, AnimationPath::Rotation, bakedNode.rotation_keys.data, bakedNode.rotation_keys.count, toQuaternion);
      AddChannel(animation, *node, AnimationPath::Scale, bakedNode.scale_keys.data, bakedNode.scale_keys.count, toVector);
   }
   return animation;
}


// Logs the problems ufbx worked around while loading (broken indices, bad strings and the
// like), one line per kind of problem. ufbx reports some per element, which for a damaged
// file can be many of the same.
void
ReportUfbxWarnings(const std::filesystem::path& path, const ufbx_scene& scene) {
   std::map<std::string, std::size_t> counts;
   for (std::size_t i = 0; i < scene.metadata.warnings.count; ++i) {
      const ufbx_warning& warning = scene.metadata.warnings.data[i];
      counts[ToString(warning.description)] += std::max<std::size_t>(warning.count, 1);
   }
   for (const auto& [description, count] : counts) {
      PKZL_CORE_LOG_WARN("'{}': {}{}", Filesystem::ToUtf8(path.filename()), description, count > 1 ? std::format(" ({} times)", count) : "");
   }
}

}


ModelData
ImportFbx(const std::filesystem::path& path, const FindImageFileTexture& findTexture) {
   const auto startTime = std::chrono::steady_clock::now();
   const ScenePtr scene = LoadScene(path, true);
   ReportUfbxWarnings(path, *scene);

   ModelData model;
   ImportContext context{.scene = *scene, .directory = path.parent_path(), .model = model, .findTexture = findTexture};

   // Materials first, so that the images they use are known before decoding starts. Every
   // material in the file is imported, used or not, as GltfImporter does.
   std::vector<std::optional<uint32_t>> materialIndices(scene->materials.count);
   model.materials.reserve(scene->materials.count);
   for (std::size_t i = 0; i < scene->materials.count; ++i) {
      materialIndices[scene->materials.data[i]->typed_id] = ToUint32(model.materials.size(), "materials");
      model.materials.push_back(ImportMaterial(context, *scene->materials.data[i]));
   }

   // Nodes before skins, which name nodes as their joints, and skins before meshes, which
   // nodes are bound with.
   ImportNodes(context);
   context.skinIndices.assign(scene->skin_deformers.count, std::nullopt);
   for (std::size_t i = 0; i < scene->skin_deformers.count; ++i) {
      const ufbx_skin_deformer& deformer = *scene->skin_deformers.data[i];
      context.skinIndices[deformer.typed_id] = ToUint32(model.skins.size(), "skins");
      model.skins.push_back(ImportSkin(context, deformer));
   }
   ImportNodeMeshes(context, materialIndices);

   for (std::size_t i = 0; i < scene->anim_stacks.count; ++i) {
      AnimationData animation = ImportAnimation(context, *scene->anim_stacks.data[i]);
      // Files without animation often still hold an empty default take.
      if (!animation.channels.empty()) {
         model.animations.push_back(std::move(animation));
      }
   }

   DecodeImages(context);

   if (!context.ignoredFeatures.empty()) {
      std::string list;
      for (const std::string& feature : context.ignoredFeatures) {
         list += list.empty() ? feature : ", " + feature;
      }
      PKZL_CORE_LOG_WARN("'{}' uses features the importer does not support, which were skipped: {}", Filesystem::ToUtf8(path.filename()), list);
   }

   std::size_t submeshCount = 0;
   for (const MeshData& mesh : model.meshes) {
      submeshCount += mesh.submeshes.size();
   }
   const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
   PKZL_CORE_LOG_INFO("Imported '{}' (FBX {}.{}, from {}) in {} ms: {} nodes, {} meshes ({} submeshes), {} vertices, {} triangles, {} materials, {} images, {} skins, {} animations", Filesystem::ToUtf8(path.filename()), scene->metadata.version / 1000, scene->metadata.version % 1000 / 100, ToString(scene->metadata.creator), milliseconds, model.nodes.size(), model.meshes.size(), submeshCount, model.vertices.size(), model.indices.size() / 3, model.materials.size(), model.images.size(), model.skins.size(), model.animations.size());

   return model;
}


std::vector<std::filesystem::path>
ListFbxDependencies(const std::filesystem::path& path) {
   const ScenePtr scene = LoadScene(path, false);
   const std::filesystem::path directory = path.parent_path();

   std::vector<std::filesystem::path> dependencies;
   for (std::size_t i = 0; i < scene->texture_files.count; ++i) {
      const ufbx_texture_file& file = scene->texture_files.data[i];
      if (file.content.size > 0) {
         continue;
      }
      if (std::optional<std::filesystem::path> found = FindTextureFile(directory, file); found && !std::ranges::contains(dependencies, *found)) {
         dependencies.push_back(std::move(*found));
      }
   }
   return dependencies;
}

}
