#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/ModelData.h"

#include <string>
#include <vector>

namespace Pikzel {

// Settings that change how a model is imported, kept in its source's .meta file (see
// AssetDatabase.h) and editable in the editor.
struct ModelImportSettings {
   // Uniform scale applied to the whole model, for files authored in other units (0.01
   // for a model made in centimetres).
   float scale = 1.0f;
   // Whether the model's lights become part of it. Lights placed in a modelling tool are
   // often only for previewing the model there.
   bool isLightImportEnabled = true;
   // How many frames a second animations are resampled at to make clips (see SplitModel).
   // Keys between frames are smoothed over: a sharp movement authored at 60 Hz loses detail
   // at 30.
   float clipSampleRate = 30.0f;

   bool operator==(const ModelImportSettings&) const = default;
};

// One asset produced by importing a source file.
template<typename T>
struct ImportedAsset {
   AssetId id;
   // The sub-asset's key, which its id is derived from (DeriveAssetId), such as
   // "Mesh/Body". Empty for the main asset, whose id is the source's own.
   std::string key;
   T asset;
};

// Everything one model source file becomes.
struct ImportedModel {
   ImportedAsset<ModelAsset> model;
   std::vector<ImportedAsset<MeshAsset>> meshes;
   std::vector<ImportedAsset<MaterialAsset>> materials;
   std::vector<ImportedAsset<TextureAsset>> textures;
   std::vector<ImportedAsset<SkeletonAsset>> skeletons;
   std::vector<ImportedAsset<ClipAsset>> clips;
};

// Splits an imported model into stand-alone assets: a ModelAsset, whose id is sourceId,
// for its node hierarchy, and a MeshAsset, MaterialAsset and TextureAsset for each of its
// meshes, materials and images, with references by index replaced by references by id.
//
// The nodes its skins use become SkeletonAssets. A skeleton is made of a skin's joints and
// the nodes between them and their nearest common ancestor; skins whose joints are connected
// that way (a body's skin, and a head's that uses some of the same joints) share one
// skeleton. Joints are ordered parents first, depth first from the skeleton's root. Each
// skinned mesh gets a MeshSkin binding it to its skeleton, made from the skin of the first
// node that places it; a mesh placed with two different skins is bound with the first, and
// reported. Throws std::runtime_error if a skin's joints have no common ancestor, which
// glTF forbids.
//
// Each animation becomes a ClipAsset for each skeleton it moves, resampled at
// settings.clipSampleRate frames a second (adjusted slightly so that a whole number of frames
// spans it exactly, with its first frame at its first key and its last at its last). Every
// clip of one animation covers the animation's whole time span, so that clips of skeletons
// meant to move together stay together. A joint's rotation, translation and scale are
// resampled only if a channel drives them, and a track that does not change is kept as one
// value. Channels moving nodes that are not joints (a door, a prop) are skipped, and reported:
// only skeletons are animated for now. ModelSkeleton::clips lists each skeleton's clips.
//
// Sub-asset ids are derived from sourceId and a key made of the kind and name of each
// part, "Mesh/Body", "Material/Visor", "Texture/BaseColor", "Skeleton/Hips" (a skeleton is
// named after its root joint), "Clip/Walk". Parts with no name use their
// index, "Mesh/#3", and a name used more than once gets the number of its earlier uses
// added, "Mesh/Body#1". So reimporting the source, even after it has been re-exported with
// its parts in a different order, gives each part the id it had before, and everything
// that refers to it keeps working, as long as the parts keep their names.
//
// name names the model (normally the source file's name without its extension).
ImportedModel SplitModel(ModelData model, AssetId sourceId, std::string name, const ModelImportSettings& settings);

}
