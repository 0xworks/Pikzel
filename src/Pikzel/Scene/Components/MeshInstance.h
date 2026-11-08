#pragma once

#include <cstdint>
#include <limits>

namespace Pikzel {

// Refers to a mesh that has been uploaded to the GPU (see SceneRenderer::AddModel).
//
// A handle is plain data, like Entity, so that components holding one stay simple and the
// scene stays independent of the renderer: a Scene can be built, saved and simulated with
// no GPU at all, and only whoever draws it needs to know what the handles refer to.
//
// For now a handle is just an index into the renderer's mesh table. Meshes are never
// unloaded, so an index cannot outlive its mesh. When the resource manager arrives and
// meshes can be unloaded, the handle will gain a version, as Entity has, so that a stale
// handle is detected rather than silently referring to a different mesh.
struct MeshHandle {
   static constexpr uint32_t s_NullIndex = std::numeric_limits<uint32_t>::max();

   uint32_t Index = s_NullIndex;

   bool IsNull() const {
      return Index == s_NullIndex;
   }

   bool operator==(const MeshHandle&) const = default;
};

// A mesh drawn at the entity's world transform.
struct MeshInstance {
   MeshHandle Mesh;
};

}
