#pragma once

#include "Pikzel/Asset/AssetTypes.h"

#include <filesystem>
#include <string>
#include <string_view>

// Material files (.pkmat): the source of a material asset authored in the editor, kept in the
// project's Assets folder like any other source:
//
//    {
//       "format": "Pikzel Material",
//       "version": 1,
//       "baseColor": [0.8, 0.8, 0.8, 1.0],
//       "baseColorTexture": "3fa2c0ffee0123456789abcdef0123e1",
//       "metallic": 0.0,
//       "roughness": 0.5,
//       "metallicRoughnessTexture": "",
//       "normalTexture": "",
//       "normalScale": 1.0,
//       "occlusionTexture": "",
//       "occlusionStrength": 1.0,
//       "emissive": [0.0, 0.0, 0.0],
//       "emissiveTexture": "",
//       "specular": 1.0,
//       "specularTexture": "",
//       "specularColor": [1.0, 1.0, 1.0],
//       "specularColorTexture": "",
//       "alphaMode": "Opaque",
//       "alphaCutoff": 0.5,
//       "doubleSided": false
//    }
//
// The fields are those of MaterialAsset, which is the glTF metallic-roughness model (see
// MaterialData in ModelData.h for what each means), so a material made here and one imported
// from a model are drawn by the same shader in the same way. Textures are referred to by asset
// id, an empty string meaning none. A field left out takes glTF's default, so a hand-written
// file need only give what it changes; the editor writes them all, so that a file says
// everything about its material.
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
// is not a material file of a version this engine reads, or a value is out of range (a color
// or factor glTF limits to 0 to 1 outside it, a negative emissive color, an unknown alpha mode).
MaterialAsset ParseMaterialSource(std::string_view text);

// Reads and writes material files. Both throw std::runtime_error, naming the file, if it cannot
// be read (or parsed) or written.
MaterialAsset LoadMaterialSource(const std::filesystem::path& path);
void SaveMaterialSource(const std::filesystem::path& path, const MaterialAsset& material);

// The material a new material file starts as: a plain light grey dielectric, like the
// primitives' material, rather than glTF's default, which is fully metallic and looks black
// without an environment to reflect.
MaterialAsset CreateNewMaterial();

}
