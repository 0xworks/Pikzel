#pragma once

#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/GameplaySystem.h"

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <array>
#include <cstdint>
#include <numbers>
#include <span>

namespace Pikzel {

class PhysicsWorld;
class Scene;

// Lets an entity see: whether it can see one target, and where the target was when it last did.
// It looks along the entity's -Z, from its origin, so eyes set apart from a body are a child
// entity of their own (see "Sight" in docs/AI.md).
struct Sight {
   // The entity to look for.
   Id Target;
   // How far it sees, in metres. Not scaled with the entity.
   float Range = 18.0f;
   // How wide it sees, in radians, from one side of the cone to the other. A full turn sees all
   // round.
   float ConeAngle = 100.0f * std::numbers::pi_v<float> / 180.0f;

   // Readings, worked out each frame by the SightSystem and not saved.

   // Whether any of the target can be seen now.
   bool IsTargetVisible = false;
   // The share of the target's test points that can be seen now (see LookForTarget), from 0 to 1.
   float VisibleShare = 0.0f;
   // Where the target's origin was, and how it was moving, in world space, when last seen. Kept
   // while it cannot be seen, and after it is destroyed. A character's velocity is over the ground
   // it stands on (CharacterController::GroundVelocity), another target's is its body's, and one
   // with neither has none.
   rtm::vector4f LastSeenPosition = rtm::vector_zero();
   rtm::vector4f LastSeenVelocity = rtm::vector_zero();
   // Seconds since the target was last seen: zero while it can be. Negative if it never has been.
   float TimeSinceSeen = -1.0f;
};

enum class SightResult {
   Visible,
   OutOfRange,
   OutsideCone,
   // Something solid is in the way.
   Blocked
};

// One line of sight, from the eye towards a point on the target.
struct SightLine {
   rtm::vector4f from = rtm::vector_zero();
   // The point on the target, or if the line is Blocked, where it was.
   rtm::vector4f to = rtm::vector_zero();
   SightResult result = SightResult::OutOfRange;
};

// Every line of sight to a target: none if there is no target.
struct SightLines {
   static constexpr uint32_t MaxCount = 3;

   std::array<SightLine, MaxCount> lines;
   uint32_t count = 0;

   std::span<const SightLine> Get() const {
      return {lines.data(), count};
   }
};

// Looks from the entity towards its sight's target, as things are now. A target with a
// CharacterController is looked for at three points up its capsule: the centres of its two
// hemispheres, and halfway between them. Any other is looked for at its origin.
//
// Only colliders on the Default and Static layers block the view, and never the target's own or the
// looking entity's. So characters, ragdolls and debris hide nothing.
//
// Changes nothing, so tools can call it to show what an entity sees. Before the physics world's
// first Update there are no colliders, and nothing blocks the view.
SightLines LookForTarget(const Scene& scene, const PhysicsWorld& physics, Entity entity, const Sight& sight);

// Works out every Sight's readings, in Update.
class SightSystem : public GameplaySystem {
public:
   void Update(GameplayContext& context) override;
   void LateUpdate(GameplayContext& context) override;
   void Reset() override;

private:
   // Whether physics has run since play started. Until it has, no collider is there to block the
   // view, and everything would be seen through walls for a frame: enough to set off an alarm.
   bool m_HasPhysicsRun = false;
};

}
