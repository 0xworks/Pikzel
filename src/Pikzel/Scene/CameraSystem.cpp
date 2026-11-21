#include "Pikzel/Scene/CameraSystem.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Scene.h"

#include <algorithm>
#include <ranges>

namespace Pikzel {

void
CameraSystem::Push(const Entity camera) {
   Remove(camera);
   m_Stack.push_back(camera);
}


void
CameraSystem::Remove(const Entity camera) {
   std::erase(m_Stack, camera);
}


void
CameraSystem::Clear() {
   m_Stack.clear();
}


Entity
CameraSystem::GetActiveCamera(const Scene& scene) const {
   // Entries for destroyed entities are passed over rather than dropped, since this is const.
   // Their handles carry the version of the slot they had (see Entity), so they do not come to
   // mean a new entity in the same slot, short of the slot being reused thousands of times while
   // the camera stays pushed. Whoever pushes a camera should remove it before destroying it.
   for (const Entity camera : m_Stack | std::views::reverse) {
      if (scene.IsValid(camera) && scene.Has<Camera>(camera)) {
         return camera;
      }
   }
   return FindPrimaryCamera(scene);
}


const std::vector<Entity>&
CameraSystem::GetStack() const {
   return m_Stack;
}

}
