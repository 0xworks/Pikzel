#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Scene/Entity.h"

#include <string>

namespace Pikzel {

class Scene;

// Creates entities in scene for the node hierarchy of model, and returns a new entity that
// holds them all: one entity named name, a child of parent (or a root if parent is null),
// whose children are the model's root nodes.
//
// Each node reachable from ModelData::rootNodes becomes one entity, with the node's name
// (or "Node <index>" if it has none) and local transform, under the entity of its parent
// node and in the same order among its siblings. A node with a mesh gets a MeshInstance
// holding the mesh's index into model.meshes, and a node with a light gets a Light copied
// from model.lights.
//
// The scene does not keep a reference to model. MeshInstance indices only mean something
// together with it, until the engine has a resource manager (see MeshInstance).
//
// WorldTransforms are not computed; call Scene::UpdateWorldTransforms afterwards.
Entity InstantiateModel(Scene& scene, const ModelData& model, std::string name = "Model", Entity parent = {});

}
