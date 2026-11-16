#pragma once

#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/GameplaySystem.h"

#include <cstdint>

// Trigger volumes that make a scene playable without code, built on the physics world's sensor
// events (see Physics/PhysicsEvents.h). Each goes on an entity with a Collider that is a sensor
// (Collider::IsSensor); without one, nothing ever enters it.
//
// They are also the worked example of reacting to physics events from a gameplay system: read
// PhysicsWorld::GetEvents in LateUpdate, which sees the events of the physics step just taken,
// look at the components of the entities each event names, and check that they are still valid
// before touching them.
namespace Pikzel {

// A collectable, such as a coin. When a PlayerCharacter enters it, it is collected: the entity is
// destroyed and its Value added to the total collected since play started, which is logged.
struct Pickup {
   uint32_t Value = 1;
};

// A volume that removes what falls into it: the space below a level, a pit, a lava pool. A
// character (anything with a CharacterController) that enters is teleported to the Respawn
// entity's position, at rest; with no Respawn entity, it is destroyed like anything else. Any
// other entity that enters, such as a crate knocked off the edge, is destroyed.
struct KillZone {
   // The entity whose world position characters are put back at.
   Id Respawn;
};

// Runs every Pickup and KillZone (see above), in LateUpdate, after physics has reported what
// entered them this frame.
class TriggerSystem : public GameplaySystem {
public:
   void LateUpdate(GameplayContext& context) override;
   void Reset() override;

   // The total Value of the pickups collected since play started (or the last Reset).
   uint32_t GetCollectedValue() const {
      return m_CollectedValue;
   }

private:
   uint32_t m_CollectedValue = 0;
};

}
