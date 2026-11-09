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
};

// Splits an imported model into stand-alone assets: a ModelAsset, whose id is sourceId,
// for its node hierarchy, and a MeshAsset, MaterialAsset and TextureAsset for each of its
// meshes, materials and images, with references by index replaced by references by id.
//
// Sub-asset ids are derived from sourceId and a key made of the kind and name of each
// part, "Mesh/Body", "Material/Visor", "Texture/BaseColor". Parts with no name use their
// index, "Mesh/#3", and a name used more than once gets the number of its earlier uses
// added, "Mesh/Body#1". So reimporting the source, even after it has been re-exported with
// its parts in a different order, gives each part the id it had before, and everything
// that refers to it keeps working, as long as the parts keep their names.
//
// name names the model (normally the source file's name without its extension).
ImportedModel SplitModel(ModelData model, AssetId sourceId, std::string name, const ModelImportSettings& settings);

}
