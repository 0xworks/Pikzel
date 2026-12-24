#include "PikzelAssetPipeline/MeshOptimization.h"
#include "Pikzel/Core/Assert.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// How much worse the vertex cache may be used for less overdraw: 1.05 is 5%.
constexpr float s_OverdrawThreshold = 1.05f;

// The levels of detail's errors, as fractions of the submesh's largest dimension: 2.5 cm to 1 m on a
// building 25 m high.
constexpr std::array s_LodErrors = {0.001f, 0.0025f, 0.005f, 0.01f, 0.02f, 0.04f};
// Each level must have at most this fraction of the triangles of the one before to be kept.
constexpr float s_LodMaxTriangleRatio = 0.7f;
// Submeshes with fewer triangles than this cost little more than the draw itself, so have no levels.
constexpr uint32_t s_LodMinTriangleCount = 64;
// What a change of 1 in a normal's component or a texture coordinate counts for, against a move of
// the submesh's largest dimension.
constexpr std::array s_LodAttributeWeights = {0.5f, 0.5f, 0.5f, 0.1f, 0.1f};
static_assert(offsetof(MeshVertex, uv) == offsetof(MeshVertex, normal) + 3 * sizeof(float), "The weights take the normal and texture coordinates as five floats in a row");


// Applies remap, which gives each old vertex's new index, to one array of vertex data, and appends
// the result to destination.
template<typename Vertex>
void
AppendRemapped(std::vector<Vertex>& destination, const std::span<const Vertex> source, const std::vector<uint32_t>& remap, const std::size_t newCount) {
   const std::size_t offset = destination.size();
   destination.resize(offset + newCount);
   meshopt_remapVertexBuffer(destination.data() + offset, source.data(), source.size(), sizeof(Vertex), remap.data());
}


// One chain of levels of detail for a submesh. Without attributes, only its shape counts.
std::vector<MeshLod>
MakeLods(MeshAsset& mesh, const MeshSubmesh& submesh, const bool hasAttributes) {
   // A copy, as the levels are added to the array the originals are in.
   const auto first = mesh.indices.begin() + submesh.firstIndex;
   const std::vector<uint32_t> original(first, first + submesh.indexCount);
   const std::span<const MeshVertex> vertices(mesh.vertices.data() + submesh.baseVertex, submesh.vertexCount);
   const float* positions = vertices.front().position.data();
   const float size = meshopt_simplifyScale(positions, vertices.size(), sizeof(MeshVertex));

   // Prune drops separate parts smaller than the error, such as a distant window's catch, which
   // collapsing edges alone can never remove. Permissive lets edges collapse where the texture or
   // the normal is discontinuous, at the cost the weights give it. Models assembled from many small
   // pieces, as buildings often are, hardly simplify without the two.
   constexpr uint32_t options = meshopt_SimplifyPrune | meshopt_SimplifyPermissive;

   std::vector<MeshLod> lods;
   std::size_t previousCount = original.size();
   for (const float error : s_LodErrors) {
      // Each is made from the original, so that errors do not add up from level to level.
      std::vector<uint32_t> indices(original.size());
      const std::size_t count = meshopt_simplifyWithAttributes(
         indices.data(),
         original.data(),
         original.size(),
         positions,
         vertices.size(),
         sizeof(MeshVertex),
         vertices.front().normal.data(),
         sizeof(MeshVertex),
         s_LodAttributeWeights.data(),
         hasAttributes ? s_LodAttributeWeights.size() : 0,
         nullptr,
         0, // as few triangles as the error allows
         error,
         options,
         nullptr
      );
      if (count == 0) {
         break;
      }
      if (static_cast<float>(count) > s_LodMaxTriangleRatio * static_cast<float>(previousCount)) {
         continue;
      }
      previousCount = count;
      indices.resize(count);
      if (!hasAttributes) {
         // Vertices that differ only in their attributes become one, so fewer are transformed.
         meshopt_generateShadowIndexBuffer(indices.data(), indices.data(), count, positions, vertices.size(), sizeof(MeshVertex::position), sizeof(MeshVertex));
      }
      meshopt_optimizeVertexCache(indices.data(), indices.data(), count, vertices.size());
      lods.push_back({.firstIndex = static_cast<uint32_t>(mesh.indices.size()), .indexCount = static_cast<uint32_t>(count), .error = error * size});
      mesh.indices.insert(mesh.indices.end(), indices.begin(), indices.end());
   }
   return lods;
}

}


void
OptimizeMesh(MeshAsset& mesh, const std::span<const AssetId> blendedMaterials) {
   // Merging vertices changes how many each submesh has, so the mesh's arrays are built again.
   std::vector<MeshVertex> vertices;
   std::vector<SkinVertex> skinVertices;
   vertices.reserve(mesh.vertices.size());
   if (mesh.skin) {
      PKZL_CORE_ASSERT(mesh.skin->vertices.size() == mesh.vertices.size());
      skinVertices.reserve(mesh.skin->vertices.size());
   }

   for (MeshSubmesh& submesh : mesh.submeshes) {
      PKZL_CORE_ASSERT(submesh.indexCount % 3 == 0);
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


void
AddLevelsOfDetail(MeshAsset& mesh, const std::span<const AssetId> blendedMaterials) {
   if (mesh.skin) {
      return;
   }
   for (MeshSubmesh& submesh : mesh.submeshes) {
      const bool isBlended = submesh.material && std::ranges::contains(blendedMaterials, *submesh.material);
      if (isBlended || submesh.indexCount / 3 < s_LodMinTriangleCount) {
         continue;
      }
      submesh.lods = MakeLods(mesh, submesh, true);
      submesh.shadowLods = MakeLods(mesh, submesh, false);
   }
}

}
