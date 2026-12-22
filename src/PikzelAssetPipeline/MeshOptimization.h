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

// Makes each submesh's levels of detail (MeshSubmesh::lods and shadowLods), adding their triangles
// to the end of the mesh's indices. Call it after OptimizeMesh, which would not keep them.
//
// A distant building covers few pixels, but costs the GPU as many vertices as a near one, and its
// triangles, smaller than a pixel, are the slowest kind to draw. A level of detail is the same
// surface with fewer triangles, made by meshoptimizer, which repeatedly collapses the edge whose
// loss moves the surface least (quadric error metrics, Garland and Heckbert 1997). Its vertices
// are some of the original ones, so a level costs only its indices.
//
// Each level is made to an error, a distance the surface may move, rather than to a number of
// triangles: the renderer can then work out how large the error would be on screen, or in a shadow
// map, and choose the simplest level that does not show (see Renderer/LevelOfDetail.h). A level that
// saves too little over the one before is left out, so a submesh may have few levels or none.
//
// The two chains differ in what else counts as error. lods weigh changes in normals and texture
// coordinates too. A shadow map records only depth, so shadowLods weigh the shape alone.
//
// Skinned meshes have none, as an error in the bind pose says little about one in another pose. Nor
// do submeshes using blendedMaterials, whose order of triangles matters (see OptimizeMesh).
void AddLevelsOfDetail(MeshAsset& mesh, std::span<const AssetId> blendedMaterials);

}
