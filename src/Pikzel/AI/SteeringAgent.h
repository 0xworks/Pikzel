#pragma once

#include "Pikzel/AI/Steering.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/GameplaySystem.h"

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <array>
#include <cstdint>
#include <span>

namespace Pikzel {

class PhysicsWorld;

// Flies an entity to a goal, which may be moving, without going through walls: a drone, a bird, a
// camera. It moves the entity's Transform, and does not turn it, as which way something faces while
// it flies is the game's to say.
//
// It flies as a sphere, stopped by colliders on the scenery layers (see SceneryLayers in
// Physics/CollisionLayers.h) but its own. It needs no Collider, and goes through characters: what
// happens when it meets one is the game's to say too.
struct SteeringAgent {
   // Settings.

   // The fastest it flies, in metres per second, and the most its velocity changes, in metres per
   // second per second.
   float MaxSpeed = 11.0f;
   float MaxAcceleration = 20.0f;
   // How far from the goal it starts to ease off, in metres. A small distance arrives briskly. Zero
   // still does not overshoot, as it always leaves itself room to brake.
   float ArriveDistance = 3.0f;
   // The radius of the sphere it flies as, in metres. Not scaled with the entity.
   float Radius = 0.3f;
   // How many seconds ahead it looks for something in its way.
   float AvoidTime = 0.6f;
   // Whether it looks for a way round what is in its way. Off, it goes straight for the goal, and
   // is stopped by whatever it meets.
   bool IsAvoiding = true;

   // Orders, given by gameplay and not saved.

   // Whether it has somewhere to be. Without a goal it brakes, and hovers where it stops.
   bool HasGoal = false;
   // Where to be, and how that place is moving, in world space. Without the velocity, it would
   // always trail behind a moving goal.
   rtm::vector4f Goal = rtm::vector_zero();
   rtm::vector4f GoalVelocity = rtm::vector_zero();

   // Readings, not saved.

   // How it is moving, in world space. Gameplay may set it too, as to zero after putting the
   // entity somewhere else.
   rtm::vector4f Velocity = rtm::vector_zero();
   // Whether it ran into something this frame.
   bool IsBlocked = false;
};

// One look for a clear way ahead: how far the agent's sphere got, from where it is.
struct SteeringLook {
   rtm::vector4f from = rtm::vector_zero();
   rtm::vector4f to = rtm::vector_zero();
   bool isClear = false;
};

// What an agent wants to do next.
struct SteeringPlan {
   // The velocity it wants, which it changes towards as fast as it can.
   rtm::vector4f velocity = rtm::vector_zero();
   // Where it looked: straight ahead, and then, if that was not clear, each way round until one was.
   std::array<SteeringLook, 1 + AvoidDirectionCount> looks;
   uint32_t lookCount = 0;

   std::span<const SteeringLook> GetLooks() const {
      return {looks.data(), lookCount};
   }
};

// Plans the next move of the entity's agent, at position in world space, over deltaTime seconds
// (greater than zero). It changes nothing, so tools can call it to show where an agent is looking.
SteeringPlan PlanSteering(const PhysicsWorld& physics, Entity entity, rtm::vector4f position, const SteeringAgent& agent, float deltaTime);

// Moves every SteeringAgent, in Update. For each: plan (PlanSteering), change the velocity towards
// the plan's, and move by it, stopping at and sliding along whatever is hit. The last step does not
// depend on the others having been right, so an agent never goes through a wall.
class SteeringSystem : public GameplaySystem {
public:
   void Update(GameplayContext& context) override;
};

}
