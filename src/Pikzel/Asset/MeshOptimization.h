#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"

#include <span>

namespace Pikzel {

// Reorders a mesh's vertices and triangles so that a GPU draws it with less work. The surface is
// unchanged: the same triangles, with the same vertices and winding, in another order. An
// exporter writes them in whatever order its own data has, which is often close to the worst.
//
// Each submesh goes through four steps, using meshoptimizer:
//  1. Vertices that are identical in every byte (skinning included) are merged, and vertices no
//     triangle uses are dropped.
//  2. Triangles are ordered for the vertex cache. A GPU keeps the last few transformed vertices,
//     and a triangle sharing them does not transform them again. A regular grid needs about 0.5
//     vertices transformed per triangle at best, and 3 at worst.
//  3. Clusters of triangles are ordered to reduce overdraw: those facing outwards, likely to
//     hide the others, are drawn first, whatever the direction the mesh is seen from. This gives up a
//     little of step 2 (at most 5%).
//  4. Vertices are stored in the order the triangles first use them, so that fetching them reads
//     memory mostly in sequence.
//
// blendedMaterials are the materials that are alpha blended. Blended triangles are drawn over one
// another in the order they are stored, which the mesh's author may have chosen (hair cards,
// from the inside out), so submeshes using them skip steps 2 and 3.
void OptimizeMesh(MeshAsset& mesh, std::span<const AssetId> blendedMaterials);

}
