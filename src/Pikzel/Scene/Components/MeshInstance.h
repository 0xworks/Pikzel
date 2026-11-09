#pragma once

#include "Pikzel/Asset/AssetId.h"

namespace Pikzel {

// A mesh drawn at the entity's world transform.
//
// The mesh is referred to by its asset id (see Asset/AssetId.h), which is all a saved scene
// needs to record and all an editor needs to change. The component holds no runtime state:
// whoever draws the scene finds the mesh by its id, and loads it if it is not loaded yet
// (see SceneRenderer). That keeps the component plain data, so the scene stays independent
// of the renderer and of whether any asset is loaded: a Scene can be built, saved, copied
// for undo and simulated with no GPU at all, and an instance added in any way (loading,
// pasting, undoing a deletion) needs no extra step before it can be drawn.
struct MeshInstance {
   AssetId Mesh;
};

}
