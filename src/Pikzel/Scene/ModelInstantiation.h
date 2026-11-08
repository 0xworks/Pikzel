#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Entity.h"

#include <filesystem>
#include <span>
#include <string>

namespace Pikzel {

class Scene;

// Creates entities in scene for the node hierarchy of model, and returns a new entity that
// holds them all: one entity named name, a child of parent (or a root if parent is null),
// whose children are the model's root nodes.
//
// Each node reachable from ModelData::rootNodes becomes one entity, with the node's name
// (or "Node <index>" if it has none) and local transform, under the entity of its parent
// node and in the same order among its siblings. A node with a light gets a Light copied
// from model.lights.
//
// A node with a mesh gets a MeshInstance. Its Source is mesh *node.mesh of modelPath, the
// file model was imported from, which is what a saved scene records. Its Mesh is the
// uploaded mesh: meshes says which one each of the model's meshes became, meshes[i] being
// the handle for model.meshes[i], as returned by SceneRenderer::AddModel. Pass an empty span
// for headless use (tools, tests, servers) where nothing is drawn: the MeshInstances are
// still created, with null handles, so the scene can be saved with its mesh references.
//
// The scene does not keep a reference to model.
//
// WorldTransforms are not computed; call Scene::UpdateWorldTransforms afterwards.
Entity InstantiateModel(Scene& scene, const ModelData& model, const std::filesystem::path& modelPath, std::span<const MeshHandle> meshes, std::string name = "Model", Entity parent = {});

}
