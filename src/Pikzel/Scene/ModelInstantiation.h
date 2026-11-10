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
// Skeletons are the exception (see docs/Animation.md). A joint becomes no entity: it is part
// of its skeleton, whose SkeletonPose goes on the entity of the node the skeleton hangs from,
// and which an Animator plays the skeleton's first clip on, if it has one. The first
// skeleton's Animator is on the returned entity, so that root motion moves the model as one;
// any other skeleton's is on its SkeletonPose's entity. Anything below a joint that is not a
// joint, and a mesh or light on a joint itself, is placed under the entity the skeleton hangs
// from, where the joints' rest pose puts it, and does not follow the joints as they move
// (sockets will do that). A skinned mesh's entity is moved below its skeleton's SkeletonPose
// if it is not already, since that is where the renderer looks for it; its own transform
// plays no part in where it is drawn.
//
// Only the model's hierarchy is needed: its meshes need not be loaded, and are loaded by
// whoever draws the scene. The scene does not keep a reference to model.
//
// WorldTransforms are not computed; call Scene::UpdateWorldTransforms afterwards.
Entity InstantiateModel(Scene& scene, const ModelAsset& model, Entity parent = {});

}
