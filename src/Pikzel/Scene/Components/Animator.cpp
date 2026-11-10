#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Scene.h"

namespace Pikzel {

Entity FindSkeletonEntity(const Scene& scene, const Entity animatorEntity, const Animator& animator) {
   if (animator.SkeletonEntity.Value == 0) {
      return animatorEntity;
   }
   const Entity skeletonEntity = scene.FindEntity(animator.SkeletonEntity);
   if (skeletonEntity.IsNull() || (skeletonEntity != animatorEntity && !scene.IsAncestorOf(animatorEntity, skeletonEntity))) {
      return {};
   }
   return skeletonEntity;
}

}
