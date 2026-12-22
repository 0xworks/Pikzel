#include "PikzelAssetPipeline/CollisionCooking.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Physics/CollisionMesh.h"
#include "PikzelAssetPipeline/ModelSplitter.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// Triangles to cook: three indices each into positions.
struct Triangles {
   std::vector<std::array<float, 3>> positions;
   std::vector<uint32_t> indices;
};


// Adds mesh's triangles, placed by transform.
void
AddMesh(Triangles& triangles, const MeshAsset& mesh, const rtm::vqvf& transform) {
   const auto firstVertex = static_cast<uint32_t>(triangles.positions.size());
   for (const MeshVertex& vertex : mesh.vertices) {
      std::array<float, 3>& position = triangles.positions.emplace_back();
      rtm::vector_store3(rtm::vqv_mul_point3(rtm::vector_load3(vertex.position.data()), transform), position.data());
   }
   // A transform that mirrors turns triangles inside out, so they are wound the other way to keep
   // facing outwards.
   const rtm::vector4f scale = transform.scale;
   const bool isMirrored = rtm::vector_get_x(scale) * rtm::vector_get_y(scale) * rtm::vector_get_z(scale) < 0.0f;
   for (const MeshSubmesh& submesh : mesh.submeshes) {
      for (uint32_t i = 0; i + 2 < submesh.indexCount; i += 3) {
         std::array<uint32_t, 3> corners = {};
         for (uint32_t corner = 0; corner < 3; ++corner) {
            corners[corner] = firstVertex + submesh.baseVertex + mesh.indices[submesh.firstIndex + i + corner];
         }
         if (isMirrored) {
            std::swap(corners[1], corners[2]);
         }
         triangles.indices.insert(triangles.indices.end(), corners.begin(), corners.end());
      }
   }
}


// Every mesh the model places, in the model's space.
Triangles
GatherModel(const ImportedModel& model) {
   const ModelAsset& asset = model.model.asset;
   std::unordered_map<AssetId, const MeshAsset*> meshes;
   for (const ImportedAsset<MeshAsset>& mesh : model.meshes) {
      meshes.emplace(mesh.id, &mesh.asset);
   }

   // Joints are marked visited from the start, so neither they nor anything below them is placed.
   std::vector<bool> isVisited(asset.nodes.size(), false);
   for (const ModelSkeleton& skeleton : asset.skeletons) {
      for (const uint32_t joint : skeleton.jointNodes) {
         isVisited[joint] = true;
      }
   }

   Triangles triangles;
   std::vector<std::pair<uint32_t, rtm::vqvf>> pending;
   for (const uint32_t root : asset.rootNodes) {
      pending.emplace_back(root, rtm::vqv_identity());
   }
   while (!pending.empty()) {
      const auto [index, parent] = pending.back();
      pending.pop_back();
      if (isVisited[index]) {
         continue;
      }
      isVisited[index] = true;

      // As the scene combines an entity's transform with its parent's (see CombineTransforms), so
      // that the collision is where the model's entities draw it.
      const ModelNode& node = asset.nodes[index];
      const rtm::vqvf transform = rtm::vqv_mul(node.localTransform, parent);
      if (node.mesh) {
         if (const auto mesh = meshes.find(*node.mesh); mesh != meshes.end() && !mesh->second->skin) {
            AddMesh(triangles, *mesh->second, transform);
         }
      }
      for (const uint32_t child : node.children) {
         pending.emplace_back(child, transform);
      }
   }
   return triangles;
}


void
AddCollisionMesh(ImportedModel& model, const AssetId source, std::string key, std::string name, const Triangles& triangles) {
   CollisionMesh mesh = CookCollisionMesh(triangles.positions, triangles.indices);
   if (mesh.hull.empty() && mesh.triangles.empty()) {
      return;
   }
   model.collisionMeshes.push_back({.id = GetCollisionMeshId(source), .key = std::move(key), .asset = {.name = std::move(name), .mesh = std::move(mesh)}});
}

}


AssetId
GetCollisionMeshId(const AssetId meshOrModel) {
   return DeriveGuid(meshOrModel, "Collision");
}


void
CookModelCollision(ImportedModel& model) {
   PKZL_PROFILE_FUNCTION();
   // The whole model's is told apart from a mesh of the same name, as a model of one mesh often has.
   AddCollisionMesh(model, model.model.id, "Collision", std::format("{} (whole model)", model.model.asset.name), GatherModel(model));
   for (const ImportedAsset<MeshAsset>& mesh : model.meshes) {
      if (mesh.asset.skin) {
         continue;
      }
      Triangles triangles;
      AddMesh(triangles, mesh.asset, rtm::vqv_identity());
      AddCollisionMesh(model, mesh.id, std::format("Collision/{}", mesh.key), mesh.asset.name, triangles);
   }
}

}
