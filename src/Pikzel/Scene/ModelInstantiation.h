#pragma once

#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/Entity.h"

#include <string>

namespace Pikzel {

class Scene;

// Creates entities in scene for the node hierarchy of model, and returns a new entity that
// holds them all: one entity named model.name, a child of parent (or a root if parent is
// null), whose children are the model's root nodes.
//
// Each node reachable from ModelAsset::rootNodes becomes one entity, with the node's name
// (or "Node <index>" if it has none) and local transform, under the entity of its parent
// node and in the same order among its siblings. A node with a mesh gets a MeshInstance
// referring to the mesh's asset; a node with a light gets a Light copied from it.
//
// Only the model's hierarchy is needed: its meshes need not be loaded, and are loaded by
// whoever draws the scene. The scene does not keep a reference to model.
//
// WorldTransforms are not computed; call Scene::UpdateWorldTransforms afterwards.
Entity InstantiateModel(Scene& scene, const ModelAsset& model, Entity parent = {});

}
