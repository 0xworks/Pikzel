#include "Pikzel/Gameplay/Triggers.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/PlayerCharacter.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsEvents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Scene.h"

#include <string>

namespace Pikzel {

namespace {

std::string GetLabel(const Scene& scene, const Entity entity) {
   const Name* name = scene.TryGet<Name>(entity);
   return name != nullptr && !name->Value.empty() ? name->Value : std::string("an entity");
}

}


void TriggerSystem::LateUpdate(GameplayContext& context) {
   Scene& scene = context.scene;
   for (const SensorEvent& event : context.physics.GetEvents().sensors) {
      // Either entity may be gone: destroyed by an earlier event in this list (a pickup two
      // characters reached in the same step), or by another system.
      if (event.phase != TouchPhase::Begin || !scene.IsValid(event.sensor) || !scene.IsValid(event.visitor)) {
         continue;
      }

      if (const Pickup* pickup = scene.TryGet<Pickup>(event.sensor); pickup != nullptr && scene.Has<PlayerCharacter>(event.visitor)) {
         m_CollectedValue += pickup->Value;
         PKZL_CORE_LOG_INFO("{} picked up {} ({} collected)", GetLabel(scene, event.visitor), GetLabel(scene, event.sensor), m_CollectedValue);
         scene.DestroyEntity(event.sensor);
         continue;
      }

      if (const KillZone* zone = scene.TryGet<KillZone>(event.sensor)) {
         const Entity respawn = zone->Respawn.Value == 0 ? Entity{} : scene.FindEntity(zone->Respawn);
         if (scene.Has<CharacterController>(event.visitor) && scene.IsValid(respawn)) {
            PKZL_CORE_LOG_INFO("{} entered {} and respawned", GetLabel(scene, event.visitor), GetLabel(scene, event.sensor));
            context.physics.Teleport(scene, event.visitor, scene.ComputeWorldTransform(respawn).Translation);
         } else {
            PKZL_CORE_LOG_INFO("{} entered {} and was destroyed", GetLabel(scene, event.visitor), GetLabel(scene, event.sensor));
            scene.DestroyEntity(event.visitor);
         }
      }
   }
}


void TriggerSystem::Reset() {
   m_CollectedValue = 0;
}

}
