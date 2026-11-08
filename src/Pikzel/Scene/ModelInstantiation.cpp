#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Scene.h"

#include <cassert>
#include <cstdint>
#include <format>
#include <ranges>
#include <utility>
#include <vector>

namespace Pikzel {

Entity InstantiateModel(Scene& scene, const ModelData& model, const std::filesystem::path& modelPath, const std::span<const MeshHandle> meshes, std::string name, const Entity parent) {
   assert((meshes.empty() || meshes.size() == model.meshes.size()) && "meshes must be empty or have one handle per model mesh");

   const Entity modelRoot = scene.CreateEntity(std::move(name), parent);

   // Depth-first, like ComputeWorldTransforms, so that a node's parent entity exists before
   // the node's own. Scene appends each new entity after its existing siblings, so children
   // must be created in their original order: they are pushed in reverse, to come off the
   // stack first-to-last. glTF forbids cycles and nodes with two parents; isVisited guards
   // against malformed files.
   std::vector<bool> isVisited(model.nodes.size(), false);
   std::vector<std::pair<uint32_t, Entity>> stack; // node index, parent entity
   for (const uint32_t root : model.rootNodes | std::views::reverse) {
      stack.emplace_back(root, modelRoot);
   }

   while (!stack.empty()) {
      const auto [index, parentEntity] = stack.back();
      stack.pop_back();
      if (isVisited[index]) {
         continue;
      }
      isVisited[index] = true;

      const NodeData& node = model.nodes[index];
      const Entity entity = scene.CreateEntity(node.name.empty() ? std::format("Node {}", index) : node.name, parentEntity);

      Transform& transform = scene.Get<Transform>(entity);
      transform.Translation = node.localTransform.translation;
      transform.Rotation = node.localTransform.rotation;
      transform.Scale = node.localTransform.scale;

      if (node.mesh) {
         scene.Add<MeshInstance>(entity, MeshInstance{.Source = {.Model = modelPath, .Index = *node.mesh}, .Mesh = meshes.empty() ? MeshHandle{} : meshes[*node.mesh]});
      }
      if (node.light) {
         const LightData& source = model.lights[*node.light];
         Light& light = scene.Add<Light>(entity);
         light.Type = source.type;
         light.Color = source.color;
         light.Intensity = source.intensity;
         light.Range = source.range;
         light.InnerConeAngle = source.innerConeAngle;
         light.OuterConeAngle = source.outerConeAngle;
      }

      for (const uint32_t child : node.children | std::views::reverse) {
         stack.emplace_back(child, entity);
      }
   }

   return modelRoot;
}

}
