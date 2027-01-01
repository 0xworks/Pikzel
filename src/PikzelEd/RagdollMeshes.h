#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Physics/RagdollDefinition.h"

#include <span>
#include <string>
#include <vector>

// Finding the meshes a ragdoll is fitted to, for the editor's two ways of fitting one: New Ragdoll
// on a skeleton in the asset browser, which fits to all of them, and Fit in the ragdoll editor,
// which lets the designer choose (a sword or a cape skinned to the hand or the spine would
// otherwise fatten the capsule it rides with).
namespace Pikzel {

class AssetDatabase;

struct SkinnedMesh {
   AssetId id;
   std::string name;
};

// The meshes skinned to skeleton, from the source it was compiled with (a model's skeleton is
// made from the model's own skins). Reads each of that source's compiled meshes to see which
// skeleton it is skinned to. Empty if the skeleton is not compiled, or nothing is skinned to it.
std::vector<SkinnedMesh> FindSkinnedMeshes(const AssetDatabase& database, AssetId skeleton);

// Fits a ragdoll (see Asset/RagdollFitting.h) to skeleton and meshes, reading them from their
// compiled files. Throws std::runtime_error if they cannot be read, or the skeleton cannot be
// fitted (it has no hips). existing are the bones of a ragdoll being fitted again, for what the fit
// keeps of them (see FitRagdoll).
RagdollDefinition FitRagdollToMeshes(const AssetDatabase& database, AssetId skeleton, std::span<const AssetId> meshes, std::span<const RagdollBone> existing = {});

}
