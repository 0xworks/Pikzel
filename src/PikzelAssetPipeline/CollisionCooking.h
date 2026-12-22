#pragma once

#include "Pikzel/Asset/AssetId.h"

// Making collision meshes (see Physics/CollisionMesh.h) from an imported model, as part of
// compiling it.
namespace Pikzel {

struct ImportedModel;

// The id of the collision mesh cooked from a mesh, or from a whole model, given its id. Derived
// from it, so that a tool can go from what an entity draws to what it should collide as without
// looking anything up. There may be no such asset: see CookModelCollision,
// and ModelImportSettings::isCollisionCookingEnabled.
AssetId GetCollisionMeshId(AssetId meshOrModel);

// Fills in model.collisionMeshes:
//
//  - One for each mesh, in the mesh's space, for a collider on an entity that draws that mesh.
//  - One for the whole model, in the model's space, with every mesh where its nodes place it. An
//    entity moves as one body with the one Collider on it, and a model added to a scene is a root
//    entity with its meshes on entities below, so this is the one for a collider on the root: a
//    prop that falls over whole, or a level that is one piece of scenery.
//
// Skinned meshes, and anything attached to a skeleton's joints, are left out: they change shape or
// move as the skeleton is animated, which a fixed shape cannot follow. A character is a capsule, or
// a ragdoll. A mesh with nothing to collide with (every triangle too small) gets none.
void CookModelCollision(ImportedModel& model);

}
