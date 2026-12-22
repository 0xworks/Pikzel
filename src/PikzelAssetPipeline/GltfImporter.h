#pragma once

#include "Pikzel/Asset/ModelData.h"

#include <filesystem>
#include <vector>

namespace Pikzel {

// Imports a glTF 2.0 model (.gltf with its external files, or a self-contained .glb) into
// the engine's model representation. Needs no GPU, so it can run in tools and tests.
//
// What is imported:
//  - the default scene's node hierarchy, with each node's transform;
//  - meshes: positions, normals, tangents and the first set of texture coordinates, with
//    every primitive converted to an indexed triangle list. Normals are generated when a
//    primitive has none (flat, one per triangle, as the glTF specification requires), and
//    tangents with MikkTSpace when a normal-mapped primitive has none;
//  - metallic-roughness materials, with KHR_materials_specular, KHR_materials_ior,
//    KHR_materials_emissive_strength, KHR_materials_clearcoat, KHR_materials_sheen,
//    KHR_materials_anisotropy and KHR_materials_iridescence, converted to OpenPBR (see
//    ImportMaterial), including alpha mode and double-sidedness;
//  - the images materials use, decoded from PNG or JPEG, each with a full mip chain built
//    in the right color space: sRGB for base color and emissive images, linear for the
//    rest. Images are decoded in parallel, as decoding dominates import time. An external
//    image file that findTexture (if given) says is compiled already is not read: the
//    model shares its texture (see FindImageFileTexture);
//  - punctual lights (KHR_lights_punctual): directional, point and spot;
//  - skins: each skinned mesh's joints and weights (up to four per vertex), and each skin's
//    joints and inverse bind matrices. Which nodes become a skeleton is decided later, by
//    SplitModel;
//  - animations: each channel's keys, as the file stores them, for SplitModel to turn into
//    clips. Morph target weight channels are skipped.
//
// Anything else in the file (morph targets, cameras, vertex colors, texture
// transforms, sampler settings, point and line primitives) is skipped,
// and listed in a single warning so that it is clear why a model may look different from
// other viewers.
//
// Throws std::runtime_error if the file cannot be read, is not valid glTF, needs a glTF
// extension the importer does not support (such as Draco mesh compression), or contains
// data that is out of range.
ModelData ImportGltf(const std::filesystem::path& path, const FindImageFileTexture& findTexture = {});

// The other files that the glTF file at path reads: external buffers (.bin) and images,
// as absolute paths. Empty for a self-contained file (most .glb files, and .gltf files
// with everything embedded as data URIs). The asset database watches these as well as the
// file itself, so that changing a texture reimports the model that uses it.
//
// Throws std::runtime_error if the file cannot be read or parsed.
std::vector<std::filesystem::path> ListGltfDependencies(const std::filesystem::path& path);

}
