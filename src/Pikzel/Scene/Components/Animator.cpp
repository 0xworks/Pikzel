#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Scene.h"

namespace Pikzel {

namespace {

// The first entity with a SkeletonPose among parent's descendants, depth-first, not looking
// below entities that have an Animator of their own.
Entity FindSkeletonBelow(const Scene& scene, const Entity parent) {
   Entity found;
   scene.ForEachChild(parent, [&](const Entity child) {
      if (!found.IsNull() || scene.Has<Animator>(child)) {
         return;
      }
      found = scene.Has<SkeletonPose>(child) ? child : FindSkeletonBelow(scene, child);
   });
   return found;
}

}


Entity FindAnimatedSkeleton(const Scene& scene, const Entity animatorEntity) {
   return scene.Has<SkeletonPose>(animatorEntity) ? animatorEntity : FindSkeletonBelow(scene, animatorEntity);
}

}
