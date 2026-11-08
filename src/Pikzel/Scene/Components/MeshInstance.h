#pragma once

#include <cstdint>

namespace Pikzel {

// A mesh drawn at the entity's world transform.
//
// The mesh is identified by its index into ModelData::meshes of the model the entity was
// created from (see InstantiateModel). This is a stand-in until the engine has a resource
// manager with typed mesh handles: until then, whoever draws the scene must know which
// model the indices refer to.
struct MeshInstance {
   uint32_t MeshIndex = 0;
};

}
