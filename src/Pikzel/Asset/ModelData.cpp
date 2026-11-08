#include "Pikzel/Asset/ModelData.h"

#include <rtm/matrix3x4f.h>
#include <rtm/vqvf.h>

#include <utility>

namespace Pikzel {

std::vector<rtm::matrix3x4f> ComputeWorldTransforms(const ModelData& model) {
   std::vector<rtm::matrix3x4f> world(model.nodes.size(), rtm::matrix_identity());
   std::vector<bool> isVisited(model.nodes.size(), false);

   // Depth-first, with an explicit stack rather than recursion, so that a deep hierarchy
   // cannot overflow the call stack. A node is always visited after its parent, so its
   // parent's world transform is ready when it is needed. glTF forbids cycles and nodes
   // with two parents; isVisited guards against malformed files.
   std::vector<std::pair<uint32_t, rtm::vqvf>> stack;
   for (const uint32_t root : model.rootNodes) {
      stack.emplace_back(root, rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)));
   }
   while (!stack.empty()) {
      const auto [index, parentWorld] = stack.back();
      stack.pop_back();
      if (isVisited[index]) {
         continue;
      }
      isVisited[index] = true;

      // Combined part by part, as the scene combines entities' transforms (see
      // CombineTransforms in Scene/Components/Transform.h), so a model looks the same here as
      // once instantiated. Local first, then parent.
      const NodeData& node = model.nodes[index];
      const rtm::vqvf nodeWorld = rtm::vqv_mul(node.localTransform, parentWorld);
      world[index] = rtm::matrix_from_vqv(nodeWorld);
      for (const uint32_t child : node.children) {
         stack.emplace_back(child, nodeWorld);
      }
   }
   return world;
}

}
