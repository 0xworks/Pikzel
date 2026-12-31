#pragma once

#include "Pikzel/Asset/AssetTypes.h"

#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

// Material files (.pkmat): the source of a material asset authored in the editor, kept in the
// project's Assets folder like any other source:
//
//    {
//       "format": "Pikzel Material",
//       "version": 2,
//       "base_weight": 1.0,
//       "base_color": [0.8, 0.8, 0.8],
//       "base_metalness": 0.0,
//       "base_diffuse_roughness": 0.0,
//       "base_color_texture": "3fa2c0ffee0123456789abcdef0123e1",
//       "metalness_roughness_texture": "",
//       "specular_weight": 1.0,
//       "specular_color": [1.0, 1.0, 1.0],
//       "specular_roughness": 0.5,
//       "specular_ior": 1.5,
//       "specular_weight_texture": "",
//       "specular_color_texture": "",
//       "specular_roughness_anisotropy": 0.0,
//       "specular_roughness_anisotropy_texture": "",
//       "transmission_weight": 0.0,
//       "transmission_color": [1.0, 1.0, 1.0],
//       "transmission_depth": 0.0,
//       "transmission_weight_texture": "",
//       "coat_weight": 0.0,
//       "coat_color": [1.0, 1.0, 1.0],
//       "coat_roughness": 0.0,
//       "coat_ior": 1.6,
//       "coat_darkening": 1.0,
//       "coat_weight_texture": "",
//       "coat_roughness_texture": "",
//       "fuzz_weight": 0.0,
//       "fuzz_color": [1.0, 1.0, 1.0],
//       "fuzz_roughness": 0.5,
//       "fuzz_color_texture": "",
//       "fuzz_roughness_texture": "",
//       "emission_luminance": 0.0,
//       "emission_color": [1.0, 1.0, 1.0],
//       "emission_color_texture": "",
//       "geometry_opacity": 1.0,
//       "geometry_thin_walled": false,
//       "geometry_normal_texture": "",
//       "normal_scale": 1.0,
//       "geometry_coat_normal_texture": "",
//       "coat_normal_scale": 1.0,
//       "geometry_tangent_rotation": 0.0,
//       "thin_film_weight": 0.0,
//       "thin_film_thickness": 0.5,
//       "thin_film_ior": 1.4,
//       "thin_film_weight_texture": "",
//       "thin_film_thickness_texture": "",
//       "thin_film_thickness_texture_min": 0.0,
//       "occlusion_texture": "",
//       "occlusion_strength": 1.0,
//       "thickness": 0.0,
//       "thickness_texture": "",
//       "alpha_mode": "Opaque",
//       "alpha_cutoff": 0.5,
//       "double_sided": false,
//       "grid_enabled": false,
//       "grid_space": "World",
//       "grid_cell_size": 1.0,
//       "grid_line_width": 0.02,
//       "grid_line_color": [0.05, 0.05, 0.05],
//       "grid_subdivisions": 4,
//       "grid_secondary_line_width": 0.01,
//       "grid_secondary_strength": 0.5,
//       "grid_checker_strength": 0.1,
//       "grid_floor_color": [1.0, 1.0, 1.0],
//       "grid_wall_color": [0.8, 0.8, 0.8],
//       "grid_blend_sharpness": 8.0
//    }
//
// The material is an OpenPBR Surface material (see MaterialData in ModelData.h for what each
// value means), and its parameters have the names the OpenPBR specification gives them, so a
// file can be read against the specification. The rest follow the same style: textures are
// named after the parameter they hold (the base color texture also holds geometry_opacity in
// alpha, and the metalness-roughness texture holds specular_roughness in green and
// base_metalness in blue, as glTF packs them), and the engine's own settings, outside OpenPBR,
// come last, ending with the procedural grid pattern (see MaterialGrid in AssetTypes.h). Textures are referred to by asset id, an empty string meaning none. A value left
// out takes OpenPBR's default, so a hand-written file need only give what it changes; the
// editor writes them all, so that a file says everything about its material.
//
// The optional layers (transmission, coat, fuzz, thin film) and specular anisotropy are off at
// their defaults: a weight of 0. They were added to version 2 when the renderer gained them;
// files written before simply leave them out. thin_film_thickness is in micrometres, as OpenPBR
// gives it, and geometry_tangent_rotation in radians.
//
// Other lengths are in metres, like every length in the engine: transmission_depth, and the
// engine's thickness (the thickness of a transmissive solid, in the mesh's own space, which
// OpenPBR does not have; see MaterialData). OpenPBR's specification takes lengths in centimetres
// unless an asset says otherwise, so a transmission_depth here is a hundredth of the value the
// specification's examples would give for the same material: 1 cm is 0.01.
//
// Version 1 files held glTF metallic-roughness materials. They are not read: the engine moved
// to OpenPBR while few material files existed, and converting them was not worth keeping a
// second reader. Loading one fails with an error saying so.
//
// A texture keeps the color space it was imported with (see ColorSpace in Image.h), so a base
// color texture used as a normal map is decoded as sRGB and gives wrong normals. Until textures
// can be imported on their own, with a choice of color space, a material can only use textures
// imported with models, in the slot they were imported for.
//
// JSON, like scenes, graphs and bone masks, so that a material can be read and merged in version
// control. The asset compiler checks it and copies it into a compiled MaterialAsset.
namespace Pikzel {

inline constexpr std::string_view MaterialFileExtension = ".pkmat";

// The text of a material file holding material. Its name is not written: a material is named
// after its file.
std::string WriteMaterialSource(const MaterialAsset& material);

// Reads a material file's text, into a material with no name. Throws std::runtime_error if it
// is not a material file of the version this engine reads, or a value is outside the range
// OpenPBR gives it (or an engine setting outside its own, such as an unknown alpha mode).
MaterialAsset ParseMaterialSource(std::string_view text);

// Reads and writes material files. Both throw std::runtime_error, naming the file, if it cannot
// be read (or parsed) or written.
MaterialAsset LoadMaterialSource(const std::filesystem::path& path);
void SaveMaterialSource(const std::filesystem::path& path, const MaterialAsset& material);

// The material a new material file starts as: OpenPBR's defaults, a light grey dielectric,
// with a roughness of 0.5 rather than OpenPBR's 0.3, which gives a softer highlight that shows
// the shape of the preview without looking polished.
MaterialAsset CreateNewMaterial();

enum class MaterialFieldType {
   Bool,
   Uint,
   Float,
   Color,
   Texture,
   Choice,
};

// A field of a material file, for tools that work on the files rather than on a MaterialAsset.
struct MaterialFieldDescription {
   std::string name;
   MaterialFieldType type = MaterialFieldType::Float;
   // The range of a Uint, a Float, or each channel of a Color.
   float min = -std::numeric_limits<float>::infinity();
   float max = std::numeric_limits<float>::infinity();
   // Whether the value must be above min, rather than at least it.
   bool isAboveMin = false;
   // The values a Choice can have.
   std::vector<std::string> choices;
};

// Every field ParseMaterialSource reads, in the order they are written. They come from the reading
// itself, so there is no list of them to keep up to date.
std::vector<MaterialFieldDescription> DescribeMaterialFields();

}
