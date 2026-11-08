#pragma once

#include <cstdint>
#include <filesystem>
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

// Where a mesh comes from: mesh number Index of the model file at Model.
//
// This is what a saved scene records, because a MeshHandle only means something to the
// renderer that issued it, in the run that issued it. It stands in for the asset identifiers
// the resource manager will provide, and will be replaced by them.
struct MeshSource {
   std::filesystem::path Model;
   uint32_t Index = 0;

   bool operator==(const MeshSource&) const = default;
};

// A mesh drawn at the entity's world transform.
//
// Source is the persistent part, saved with the scene. Mesh is the runtime part: the
// uploaded mesh that Source was resolved to. It is null until something resolves it (an
// application that loads a scene uploads each Source's model and fills in the handles), and
// the renderer skips instances whose Mesh is null. A headless program never resolves them at
// all, yet still keeps the reference, so loading and saving a scene loses nothing.
struct MeshInstance {
   MeshSource Source;
   MeshHandle Mesh;
};

}
