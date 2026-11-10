#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Scene.h"

#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

Transform ToTransform(const rtm::vqvf& transform) {
   return {.Translation = transform.translation, .Rotation = transform.rotation, .Scale = transform.scale};
}


// A node waiting to be visited.
struct PendingNode {
   uint32_t index = 0;
   // The entity the node's entity, if it gets one, is created under.
   Entity parentEntity;
   // Takes the node's parent's space to parentEntity's: the identity, unless joints (which
   // get no entities) lie between them.
   Transform parentToEntity;
   // The nearest joint above the node, if any, for the node's own joint or one it hangs
   // from.
   std::optional<uint32_t> joint;
};

}


Entity InstantiateModel(Scene& scene, const ModelAsset& model, const Entity parent) {
   const Entity modelRoot = scene.CreateEntity(model.name.empty() ? std::string("Model") : model.name, parent);

   // Which skeleton each node is a joint of, if any.
   std::vector<std::optional<uint32_t>> skeletonOfNode(model.nodes.size());
   for (std::size_t skeleton = 0; skeleton < model.skeletons.size(); ++skeleton) {
      for (const uint32_t node : model.skeletons[skeleton].jointNodes) {
         skeletonOfNode[node] = static_cast<uint32_t>(skeleton);
      }
   }
   // The entity holding each skeleton's Animator, once its root joint is reached.
   std::vector<Entity> animatorEntities(model.skeletons.size());
   // The entities with skinned meshes, and the skeleton each is bound to.
   std::vector<std::pair<Entity, uint32_t>> skinnedEntities;
   std::size_t attachedCount = 0;

   // Depth-first, like ComputeWorldTransforms, so that a node's parent entity exists before
   // the node's own. Scene appends each new entity after its existing siblings, so children
   // must be created in their original order: they are pushed in reverse, to come off the
   // stack first-to-last. glTF forbids cycles and nodes with two parents; isVisited guards
   // against malformed files.
   std::vector<bool> isVisited(model.nodes.size(), false);
   std::vector<PendingNode> stack;
   for (const uint32_t root : model.rootNodes | std::views::reverse) {
      stack.push_back({.index = root, .parentEntity = modelRoot});
   }

   while (!stack.empty()) {
      const PendingNode pending = stack.back();
      stack.pop_back();
      if (isVisited[pending.index]) {
         continue;
      }
      isVisited[pending.index] = true;

      const ModelNode& node = model.nodes[pending.index];
      const std::optional<uint32_t> skeleton = skeletonOfNode[pending.index];
      Entity parentEntity = pending.parentEntity;

      // A skeleton's root joint hangs from parentEntity, whose space is the skeleton's model
      // space. The skeleton plays its first clip, if it has any, so that an animated model moves
      // as soon as it is placed.
      //
      // The first skeleton's Animator goes on the model's root entity, which is the character
      // as a whole: root motion moves it, and tools and scripts find the Animator there. Its
      // SkeletonEntity names parentEntity, unless that is the model's root itself. An entity
      // can hold one Animator, so any other skeleton's goes on the entity it hangs from, and
      // one hanging from an entity that already has an Animator gets an entity of its own, in
      // the same place.
      if (skeleton && pending.index == model.skeletons[*skeleton].jointNodes.front()) {
         const ModelSkeleton& modelSkeleton = model.skeletons[*skeleton];
         Animator animator{.Skeleton = modelSkeleton.skeleton, .Clip = modelSkeleton.clips.empty() ? AssetId{} : modelSkeleton.clips.front()};
         Entity animatorEntity = modelRoot;
         if (scene.Has<Animator>(modelRoot)) {
            if (scene.Has<Animator>(parentEntity)) {
               parentEntity = scene.CreateEntity(std::format("{} Skeleton", node.name), parentEntity);
            }
            animatorEntity = parentEntity;
         } else if (parentEntity != modelRoot) {
            animator.SkeletonEntity = scene.Get<const Id>(parentEntity);
         }
         scene.Add<Animator>(animatorEntity, std::move(animator));
         animatorEntities[*skeleton] = animatorEntity;
      }

      // The node in parentEntity's space.
      const Transform transform = CombineTransforms(ToTransform(node.localTransform), pending.parentToEntity);

      // A joint becomes part of its skeleton rather than an entity. Its children, and a mesh
      // or light on the joint itself, are placed under parentEntity where the joint's rest pose
      // puts them. They stay there when the skeleton moves: following a joint as it animates
      // is what sockets will be for.
      if (skeleton) {
         if (node.mesh || node.light) {
            const Entity attached = scene.CreateEntity(node.name.empty() ? std::format("Node {}", pending.index) : node.name, parentEntity);
            scene.Get<Transform>(attached) = transform;
            if (node.mesh) {
               scene.Add<MeshInstance>(attached, MeshInstance{.Mesh = *node.mesh});
            }
            if (node.light) {
               const LightData& source = *node.light;
               scene.Add<Light>(attached, Light{.Type = source.type, .Color = source.color, .Intensity = source.intensity, .Range = source.range, .InnerConeAngle = source.innerConeAngle, .OuterConeAngle = source.outerConeAngle});
            }
            ++attachedCount;
         }
         for (const uint32_t child : node.children | std::views::reverse) {
            stack.push_back({.index = child, .parentEntity = parentEntity, .parentToEntity = transform, .joint = pending.index});
         }
         continue;
      }

      const Entity entity = scene.CreateEntity(node.name.empty() ? std::format("Node {}", pending.index) : node.name, parentEntity);
      scene.Get<Transform>(entity) = transform;
      if (pending.joint) {
         ++attachedCount;
      }

      if (node.mesh) {
         scene.Add<MeshInstance>(entity, MeshInstance{.Mesh = *node.mesh});
         if (node.skeleton) {
            skinnedEntities.emplace_back(entity, *node.skeleton);
         }
      }
      if (node.light) {
         const LightData& source = *node.light;
         scene.Add<Light>(entity, Light{.Type = source.type, .Color = source.color, .Intensity = source.intensity, .Range = source.range, .InnerConeAngle = source.innerConeAngle, .OuterConeAngle = source.outerConeAngle});
      }

      for (const uint32_t child : node.children | std::views::reverse) {
         stack.push_back({.index = child, .parentEntity = entity});
      }
   }

   // A skinned mesh is posed by the nearest Animator at or above it (see SceneRenderer), so it
   // must be below its skeleton's. Below the model's root, it always is; glTF often places a
   // skinned mesh beside its skeleton rather than under it, so a mesh of any other skeleton
   // may not be, and is moved. Where the mesh's entity is makes no difference to
   // where it is drawn: glTF ignores a skinned mesh's own transform, and so does the engine,
   // since its joints place every vertex.
   for (const auto& [entity, skeleton] : skinnedEntities) {
      const Entity animatorEntity = animatorEntities[skeleton];
      if (animatorEntity.IsNull()) {
         PKZL_CORE_LOG_WARN("Model '{}': the skeleton of skinned mesh '{}' is not part of the model's scene, so it will not be drawn", model.name, scene.Get<Name>(entity).Value);
         continue;
      }
      if (entity != animatorEntity && !scene.IsAncestorOf(animatorEntity, entity)) {
         scene.SetParent(entity, animatorEntity);
      }
   }

   if (attachedCount > 0) {
      PKZL_CORE_LOG_INFO("Model '{}': {} part(s) attached to joints are placed where the joints' rest pose puts them, and will not follow the joints as they move", model.name, attachedCount);
   }

   return modelRoot;
}

}
