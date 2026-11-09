#include "Pikzel/Asset/ModelSplitter.h"

#include <rtm/vector4f.h>

#include <format>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

// Hands out the keys sub-assets' ids are derived from, making each one unique (see
// SplitModel).
class KeyMaker {
public:
   std::string MakeKey(const std::string_view kind, const std::string& name, const std::size_t index) {
      if (name.empty()) {
         return std::format("{}/#{}", kind, index);
      }
      std::string key = std::format("{}/{}", kind, name);
      const uint32_t earlierUses = m_UseCounts[key]++;
      if (earlierUses > 0) {
         key += std::format("#{}", earlierUses);
      }
      return key;
   }

private:
   std::map<std::string, uint32_t, std::less<>> m_UseCounts;
};


template<typename T>
ImportedAsset<T> MakeSubAsset(const AssetId sourceId, std::string key, T asset) {
   const AssetId id = DeriveAssetId(sourceId, key);
   return {.id = id, .key = std::move(key), .asset = std::move(asset)};
}


std::optional<AssetId> MapIndex(const std::optional<uint32_t> index, const std::vector<AssetId>& ids) {
   if (!index) {
      return std::nullopt;
   }
   return ids[*index];
}


// Copies a mesh's submeshes out of the model's shared vertex and index arrays into arrays
// of its own. Indices count from their submesh's first vertex, so they are copied as they
// are; only each submesh's offsets change.
MeshAsset ExtractMesh(const ModelData& model, const MeshData& mesh, const std::vector<AssetId>& materialIds) {
   MeshAsset result{.name = mesh.name, .bounds = mesh.bounds};
   for (const SubmeshData& submesh : mesh.submeshes) {
      MeshSubmesh& extracted = result.submeshes.emplace_back(MeshSubmesh{
         .firstIndex = static_cast<uint32_t>(result.indices.size()),
         .indexCount = submesh.indexCount,
         .baseVertex = static_cast<uint32_t>(result.vertices.size()),
         .vertexCount = submesh.vertexCount,
         .material = MapIndex(submesh.material, materialIds),
         .bounds = submesh.bounds,
      });
      const auto firstVertex = model.vertices.begin() + submesh.baseVertex;
      result.vertices.insert(result.vertices.end(), firstVertex, firstVertex + extracted.vertexCount);
      const auto firstIndex = model.indices.begin() + submesh.firstIndex;
      result.indices.insert(result.indices.end(), firstIndex, firstIndex + extracted.indexCount);
   }
   return result;
}

}


ImportedModel SplitModel(ModelData model, const AssetId sourceId, std::string name, const ModelImportSettings& settings) {
   ImportedModel result;
   KeyMaker keys;

   // Textures first, then materials, then meshes: each refers to the ones before.
   std::vector<AssetId> textureIds;
   for (std::size_t i = 0; i < model.images.size(); ++i) {
      ImageData& image = model.images[i];
      std::string key = keys.MakeKey("Texture", image.name, i);
      ImportedAsset<TextureAsset>& texture = result.textures.emplace_back(MakeSubAsset(sourceId, std::move(key), std::move(image)));
      textureIds.push_back(texture.id);
   }

   std::vector<AssetId> materialIds;
   for (std::size_t i = 0; i < model.materials.size(); ++i) {
      const MaterialData& source = model.materials[i];
      MaterialAsset material{
         .name = source.name,
         .baseColorFactor = source.baseColorFactor,
         .baseColorTexture = MapIndex(source.baseColorImage, textureIds),
         .metallicFactor = source.metallicFactor,
         .roughnessFactor = source.roughnessFactor,
         .metallicRoughnessTexture = MapIndex(source.metallicRoughnessImage, textureIds),
         .normalTexture = MapIndex(source.normalImage, textureIds),
         .normalScale = source.normalScale,
         .occlusionTexture = MapIndex(source.occlusionImage, textureIds),
         .occlusionStrength = source.occlusionStrength,
         .emissiveFactor = source.emissiveFactor,
         .emissiveTexture = MapIndex(source.emissiveImage, textureIds),
         .alphaMode = source.alphaMode,
         .alphaCutoff = source.alphaCutoff,
         .isDoubleSided = source.isDoubleSided,
      };
      ImportedAsset<MaterialAsset>& imported = result.materials.emplace_back(MakeSubAsset(sourceId, keys.MakeKey("Material", source.name, i), std::move(material)));
      materialIds.push_back(imported.id);
   }

   std::vector<AssetId> meshIds;
   for (std::size_t i = 0; i < model.meshes.size(); ++i) {
      const MeshData& mesh = model.meshes[i];
      ImportedAsset<MeshAsset>& imported = result.meshes.emplace_back(MakeSubAsset(sourceId, keys.MakeKey("Mesh", mesh.name, i), ExtractMesh(model, mesh, materialIds)));
      meshIds.push_back(imported.id);
   }

   ModelAsset& modelAsset = result.model.asset;
   result.model.id = sourceId;
   modelAsset.name = std::move(name);
   modelAsset.rootNodes = model.rootNodes;
   modelAsset.nodes.reserve(model.nodes.size());
   for (NodeData& node : model.nodes) {
      ModelNode& modelNode = modelAsset.nodes.emplace_back(ModelNode{
         .name = std::move(node.name),
         .localTransform = node.localTransform,
         .mesh = MapIndex(node.mesh, meshIds),
         .parent = node.parent,
         .children = std::move(node.children),
      });
      if (node.light && settings.isLightImportEnabled) {
         modelNode.light = model.lights[*node.light];
      }
   }

   // Scaling the whole model is scaling its root nodes: everything else is relative to
   // them. With a uniform scale s above a node, the node's translation is scaled by s and
   // its scale multiplied by s, and its rotation is unchanged.
   if (settings.scale != 1.0f) {
      const rtm::vector4f scale = rtm::vector_set(settings.scale);
      for (const uint32_t root : modelAsset.rootNodes) {
         rtm::vqvf& transform = modelAsset.nodes[root].localTransform;
         transform.translation = rtm::vector_mul(transform.translation, scale);
         transform.scale = rtm::vector_mul(transform.scale, scale);
      }
   }

   return result;
}

}
