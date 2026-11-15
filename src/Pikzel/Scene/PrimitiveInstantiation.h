#pragma once

#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Entity.h"

namespace Pikzel {

class Scene;

// The collider that fits a primitive's mesh (see PrimitiveMeshes.h), so that the shape collides
// as it looks. Each primitive has the collider shape of the same name, except the plane, which is
// a thin box (10 cm thick) with its top face where the plane is: a plane with no thickness would
// let fast objects pass through it between one step and the next.
//
// The cylinder's and cone's colliders are 16-sided hulls around the mesh's 32-sided surface, and
// the torus's is a ring of 16 capsules, so they differ from the mesh by a few millimetres.
Collider MakePrimitiveCollider(PrimitiveShape shape);

// Creates an entity named after the shape ("Box", "Sphere" and so on), as the last child of
// parent or as a root if parent is null, with a MeshInstance of the primitive's mesh and its
// collider (MakePrimitiveCollider). It has no RigidBody, so it is static scenery until one is
// added.
Entity InstantiatePrimitive(Scene& scene, PrimitiveShape shape, Entity parent = {});

}
