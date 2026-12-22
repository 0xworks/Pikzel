#pragma once

#include "Pikzel/Asset/ModelData.h"

#include <filesystem>
#include <vector>

namespace Pikzel {

// Imports an FBX model (binary or ASCII, FBX 6 and later) into the engine's model
// representation, as GltfImporter does for glTF. Needs no GPU. Parsing is done by ufbx (see
// cmake/Dependencies.cmake for why); this file converts ufbx's scene into ModelData.
//
// FBX differs from glTF in ways the importer evens out, so that the rest of the engine never
// needs to know which format a model came from:
//  - space: every file is converted to the engine's (and glTF's) right-handed, Y-up space in
//    metres. FBX files declare their own up axis and unit, commonly Z-up (3ds Max) and
//    centimetres (Maya, Mixamo). The conversion is folded into the nodes' transforms and the
//    vertices, so the model's root needs no extra transform;
//  - transforms: FBX nodes have pivots, pre and post rotations, geometry transforms (which
//    move a node's mesh but not its children) and scale inheritance modes. ufbx folds all of
//    these into a plain translation, rotation and scale per node, adding helper nodes where
//    that is not possible, and moving geometry transforms into the vertices;
//  - meshes: polygons are triangulated, and FBX's per-corner attributes (a vertex can have a
//    different normal or texture coordinate on each face it touches) are turned into
//    indexed vertices. Texture coordinates are flipped vertically, as FBX puts (0, 0) at
//    the bottom-left of an image and the engine at the top-left. Normals are generated
//    where the file has none. Tangents in the file are ignored and MikkTSpace tangents
//    generated for normal-mapped meshes, as exporters do not agree on what FBX tangents
//    mean, while normal map bakers agree on MikkTSpace. One FBX mesh can be placed by
//    several nodes, each with its own materials; each different set of materials becomes
//    a mesh of its own;
//  - materials: FBX has many shading models (Lambert, Phong, 3ds Max Physical, Stingray PBS,
//    Autodesk Standard Surface, Blender's), and ufbx maps each to one set of metallic-roughness
//    values, which are converted to OpenPBR as glTF's are, with the coat, sheen (as fuzz) and
//    thin film of physically based models. Separate roughness and metalness textures are
//    packed into one image, as MaterialData expects. Where a texture is connected, it
//    replaces the matching color or value rather than being tinted by it, as in the tools
//    that export these files;
//  - textures: embedded images are decoded from the file. External ones are looked for where
//    the file says, then by file name next to the FBX file and in a Textures folder beside
//    or above it, as files exported on another machine often hold paths that only existed
//    there. A texture that cannot be found is left out with a warning, rather than failing
//    the import. PNG, JPEG and TGA are decoded, except an external file that findTexture (if
//    given) says is compiled already, whose texture the model shares instead (see
//    FindImageFileTexture);
//  - skins: each skin deformer becomes a skin, with each cluster's bone a joint and its
//    geometry-to-bone matrix the inverse bind matrix. Vertices keep their four largest
//    weights, scaled to sum to 1;
//  - animation: each animation stack (a "take") becomes an animation. FBX animates Euler
//    angles, with cubic curves, per property; ufbx evaluates the curves and bakes them into
//    linearly interpolated translation, rotation and scale keys per node, resampling curves
//    that are not already densely keyed. SplitModel then resamples those into clips, as for
//    glTF.
//
// Skipped, and listed in a single warning: lights (FBX light intensities have no physical
// unit to convert from), cameras, blend shapes, vertex colors, texture coordinate sets other
// than the first, texture transforms and wrap modes, and material features beyond what
// MaterialData holds (such as transmission).
//
// Throws std::runtime_error if the file cannot be read or is not a valid FBX file.
ModelData ImportFbx(const std::filesystem::path& path, const FindImageFileTexture& findTexture = {});

// The external texture files that the FBX file at path uses, as absolute paths, found as
// ImportFbx finds them. Embedded textures and files that cannot be found are not listed. The
// asset database watches these as well as the file itself, so that changing a texture
// reimports the model that uses it.
//
// Throws std::runtime_error if the file cannot be read or parsed.
std::vector<std::filesystem::path> ListFbxDependencies(const std::filesystem::path& path);

}
