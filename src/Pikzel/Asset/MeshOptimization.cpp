#include "Pikzel/Asset/MeshOptimization.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// How much worse the vertex cache may be used for less overdraw: 1.05 is 5%.
constexpr float s_OverdrawThreshold = 1.05f;


// Applies remap, which gives each old vertex's new index, to one array of vertex data, and appends
// the result to destination.
template<typename Vertex>
void
AppendRemapped(std::vector<Vertex>& destination, const std::span<const Vertex> source, const std::vector<uint32_t>& remap, const std::size_t newCount) {
   const std::size_t offset = destination.size();
   destination.resize(offset + newCount);
   meshopt_remapVertexBuffer(destination.data() + offset, source.data(), source.size(), sizeof(Vertex), remap.data());
}

}


void
OptimizeMesh(MeshAsset& mesh, const std::span<const AssetId> blendedMaterials) {
   // Merging vertices changes how many each submesh has, so the mesh's arrays are built again.
   std::vector<MeshVertex> vertices;
   std::vector<SkinVertex> skinVertices;
   vertices.reserve(mesh.vertices.size());
   if (mesh.skin) {
      assert(mesh.skin->vertices.size() == mesh.vertices.size());
      skinVertices.reserve(mesh.skin->vertices.size());
   }

   for (MeshSubmesh& submesh : mesh.submeshes) {
      assert(submesh.indexCount % 3 == 0);
      const std::span<uint32_t> indices(mesh.indices.data() + submesh.firstIndex, submesh.indexCount);
      const std::span<const MeshVertex> source(mesh.vertices.data() + submesh.baseVertex, submesh.vertexCount);
      std::span<const SkinVertex> skinSource;
      if (mesh.skin) {
         skinSource = std::span<const SkinVertex>(mesh.skin->vertices).subspan(submesh.baseVertex, submesh.vertexCount);
      }
      submesh.baseVertex = static_cast<uint32_t>(vertices.size());
      if (indices.empty()) {
         submesh.vertexCount = 0;
         continue;
      }

      // Merge identical vertices. Only the indices are rewritten here: each index becomes that of
      // the first of the identical vertices, counting only distinct ones.
      const std::array<meshopt_Stream, 2> streams = {{
         {source.data(), sizeof(MeshVertex), sizeof(MeshVertex)},
         {skinSource.data(), sizeof(SkinVertex), sizeof(SkinVertex)},
      }};
      std::vector<uint32_t> merge(source.size());
      const std::size_t mergedCount = meshopt_generateVertexRemapMulti(merge.data(), indices.data(), indices.size(), source.size(), streams.data(), mesh.skin ? 2 : 1);
      meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), merge.data());
      std::vector<MeshVertex> merged;
      AppendRemapped(merged, source, merge, mergedCount);

      if (!submesh.material || !std::ranges::contains(blendedMaterials, *submesh.material)) {
         meshopt_optimizeVertexCache(indices.data(), indices.data(), indices.size(), mergedCount);
         meshopt_optimizeOverdraw(indices.data(), indices.data(), indices.size(), merged.front().position.data(), mergedCount, sizeof(MeshVertex), s_OverdrawThreshold);
      }

      // Store the vertices in the order they are first used.
      std::vector<uint32_t> fetch(mergedCount);
      const std::size_t finalCount = meshopt_optimizeVertexFetchRemap(fetch.data(), indices.data(), indices.size(), mergedCount);
      meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), fetch.data());
      AppendRemapped(vertices, std::span<const MeshVertex>(merged), fetch, finalCount);
      if (mesh.skin) {
         std::vector<SkinVertex> mergedSkin;
         AppendRemapped(mergedSkin, skinSource, merge, mergedCount);
         AppendRemapped(skinVertices, std::span<const SkinVertex>(mergedSkin), fetch, finalCount);
      }
      submesh.vertexCount = static_cast<uint32_t>(finalCount);
   }

   mesh.vertices = std::move(vertices);
   if (mesh.skin) {
      mesh.skin->vertices = std::move(skinVertices);
   }
}

}
