#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace Pikzel {

// One of a MeshInstance's material slots: a material to draw a submesh with in place of the
// mesh's own. A struct, rather than a bare AssetId, because component reflection describes
// lists as lists of structs (see FieldType::List).
struct MaterialOverride {
   // Null for none: the submesh is drawn with the mesh's own material.
   AssetId Material;

   bool operator==(const MaterialOverride&) const = default;
};

// A mesh drawn at the entity's world transform.
//
// The mesh is referred to by its asset id (see Asset/AssetId.h), which is all a saved scene
// needs to record and all an editor needs to change. The component holds no runtime state:
// whoever draws the scene finds the mesh by its id, and loads it if it is not loaded yet
// (see SceneRenderer). That keeps the component plain data, so the scene stays independent
// of the renderer and of whether any asset is loaded: a Scene can be built, saved, copied
// for undo and simulated with no GPU at all, and an instance added in any way (loading,
// pasting, undoing a deletion) needs no extra step before it can be drawn.
//
// Each submesh is drawn with the material the mesh names for it, unless the instance overrides
// it. Overrides belong to the instance, not the mesh, so that one entity can be repainted
// without changing every other use of the same mesh. Materials holds them by submesh index; a
// submesh past its end, or with a null override, keeps the mesh's material. The list is kept no
// longer than its last override, so that an instance with none saves none.
struct MeshInstance {
   AssetId Mesh;
   std::vector<MaterialOverride> Materials;
};

// The material that instance overrides submesh's with, or nothing if it keeps the mesh's own.
inline std::optional<AssetId>
FindMaterialOverride(const MeshInstance& instance, const std::size_t submesh) {
   if (submesh < instance.Materials.size() && !instance.Materials[submesh].Material.IsNull()) {
      return instance.Materials[submesh].Material;
   }
   return std::nullopt;
}


// Draws submesh with material on this instance, or, if material is null, with the mesh's own again.
inline void
SetMaterialOverride(MeshInstance& instance, const std::size_t submesh, const AssetId material) {
   if (submesh >= instance.Materials.size()) {
      if (material.IsNull()) {
         return;
      }
      instance.Materials.resize(submesh + 1);
   }
   instance.Materials[submesh].Material = material;
   while (!instance.Materials.empty() && instance.Materials.back().Material.IsNull()) {
      instance.Materials.pop_back();
   }
}

}
