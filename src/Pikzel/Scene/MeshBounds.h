#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Scene/Entity.h"

#include <optional>

namespace Pikzel {

class AssetManager;
class Scene;

// The box around the meshes of root and the entities below it, in root's local space: before
// root's world transform, so that a shape placed there with root's transform fits around them
// however root is turned or scaled. For fitting a collider or character to a model.
//
// Skinned meshes are measured in their bind pose (the pose they were modelled in, usually a T or
// A pose), not as they are animated now, so the result does not depend on which frame of which
// clip happens to be showing. Each mesh asset keeps the box around its vertices, in the bind pose
// for a skinned mesh, so nothing is skinned and no vertex is looked at: each box is carried into
// root's space by its corners. That is exact for a mesh lined up with root, as a model's usually
// are, and a little loose for one turned relative to it.
//
// The renderer has bounds of its own (SceneRenderer::ComputeBounds), for culling, which follow
// the animation and are deliberately loose: a box per joint, around every vertex the joint moves
// even slightly, carried with the joint. That never misses a vertex, but a box turned with a foot
// sticks out well below its sole, so it would fit a character 10 cm into the ground.
//
// Each mesh asset is loaded, and waited for, as the renderer keeps only the GPU copy: this is for
// occasional use, not every frame. Meshes that fail to load, and skinned meshes with no skeleton
// above them, are left out. Nothing if no mesh is left, or root's scale is zero. Uses
// WorldTransforms as they are.
std::optional<BoundingBox> ComputeMeshBounds(const Scene& scene, Entity root, AssetManager& assets);

}
