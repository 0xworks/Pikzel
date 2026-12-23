#include "Pikzel/AI/SteeringAgent.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <algorithm>
#include <optional>

namespace Pikzel {

namespace {

// The gap an agent keeps from surfaces, in metres.
constexpr float s_SkinWidth = 0.01f;
// The most that is put back in one slide of a gap that has become too narrow, in metres. Little
// enough to go unseen; more if the agent is already touching, to be sure of getting it clear.
constexpr float s_MaxGapRepair = 0.001f;
constexpr float s_MaxOverlapRepair = 0.01f;
// Meeting a surface at a slant, stopping short of it by the gap is further back along the way than
// the gap's own width: by one over the cosine of the angle to the surface's normal. This is the
// smallest cosine allowed for. At shallower angles, the gap is kept by repairing it.
constexpr float s_MinApproach = 0.1f;
// How many surfaces a move slides along in one frame: enough for a corner where three meet.
constexpr int s_MaxSlides = 4;


// Sweeps the agent's sphere, and returns what it hits.
//
// Something the sphere already touches at the start is reported by Box3D as hit at no distance, and
// with no normal. If the sphere's centre is outside it, the normal is worked out here, as the way
// to the centre from where they touch, so that the agent can be held off it. If the centre is
// inside, as when the agent was placed in a wall, there is no saying which way is out: it does not
// count as hit, and the agent can fly out.
std::optional<PhysicsHit>
Sweep(const PhysicsWorld& physics, const Entity entity, const SteeringAgent& agent, const rtm::vector4f from, const rtm::vector4f direction, const float distance) {
   const float radius = std::max(agent.Radius, 0.01f);
   std::optional<PhysicsHit> hit = physics.CastSphere(from, radius, direction, distance, entity, SceneryLayers);
   if (hit && rtm::vector_length_squared3(hit->normal) < 0.5f) {
      // The point Box3D gives is half way between the two surfaces, so it is more than half the
      // radius from the centre while the centre is outside.
      const rtm::vector4f outwards = rtm::vector_sub(from, hit->point);
      const float length = rtm::vector_length3(outwards);
      if (length <= 0.501f * radius) {
         return std::nullopt;
      }
      hit->normal = rtm::vector_mul(outwards, 1.0f / length);
      hit->distance = 0.0f;
   }
   return hit;
}


// Whether obstacle is what the goal is in, or too close to for the agent's sphere to fit.
bool
IsGoalAgainst(const PhysicsWorld& physics, const SteeringAgent& agent, const Entity obstacle) {
   return std::ranges::contains(physics.OverlapSphere(agent.Goal, std::max(agent.Radius, 0.01f), SceneryLayers), obstacle);
}


// Moves from position by displacement, stopping at what is hit and sliding along it with what is
// left. velocity loses its part into each surface.
rtm::vector4f
Move(const PhysicsWorld& physics, const Entity entity, const SteeringAgent& agent, rtm::vector4f position, rtm::vector4f displacement, rtm::vector4f& velocity, bool& isBlocked) {
   for (int slide = 0; slide < s_MaxSlides; ++slide) {
      const float distance = rtm::vector_length3(displacement);
      if (distance < 1e-6f) {
         break;
      }
      const rtm::vector4f direction = rtm::vector_mul(displacement, 1.0f / distance);
      // Looks further than it goes, to keep the gap from a surface just beyond, even at a slant.
      const std::optional<PhysicsHit> hit = Sweep(physics, entity, agent, position, direction, distance + s_SkinWidth / s_MinApproach);
      if (!hit) {
         return rtm::vector_add(position, displacement);
      }
      const float approach = std::max<float>(-rtm::vector_dot3(direction, hit->normal), 0.0f);
      const float travelled = std::clamp(hit->distance - s_SkinWidth / std::max(approach, s_MinApproach), 0.0f, distance);
      position = rtm::vector_add(position, rtm::vector_mul(direction, travelled));
      const float gap = (hit->distance - travelled) * approach;
      if (gap < s_SkinWidth) {
         position = rtm::vector_add(position, rtm::vector_mul(hit->normal, std::min(s_SkinWidth - gap, hit->distance > 0.0f ? s_MaxGapRepair : s_MaxOverlapRepair)));
      }
      if (travelled >= distance) {
         return position;
      }
      displacement = SlideAlong(rtm::vector_mul(direction, distance - travelled), hit->normal);
      velocity = SlideAlong(velocity, hit->normal);
      isBlocked = true;
   }
   return position;
}

}


SteeringPlan
PlanSteering(const PhysicsWorld& physics, const Entity entity, const rtm::vector4f position, const SteeringAgent& agent, const float deltaTime) {
   SteeringPlan plan;
   if (!agent.HasGoal) {
      return plan;
   }

   const rtm::vector4f toGoal = rtm::vector_sub(agent.Goal, position);
   plan.velocity = ComputeArrivalVelocity(toGoal, agent.GoalVelocity, agent.MaxSpeed, agent.MaxAcceleration, agent.ArriveDistance, deltaTime);
   const float speed = rtm::vector_length3(plan.velocity);
   // Looks no further than where the goal will be, so that a wall behind it is not in the way.
   const float lookDistance = std::min(speed * agent.AvoidTime, rtm::vector_length3(toGoal) + rtm::vector_length3(agent.GoalVelocity) * agent.AvoidTime);
   if (!agent.IsAvoiding || lookDistance < 1e-3f) {
      return plan;
   }

   // The first clear way, or if none is, the one that is clear for furthest.
   const rtm::vector4f ahead = rtm::vector_div(plan.velocity, rtm::vector_set(speed));
   rtm::vector4f best = ahead;
   float bestDistance = -1.0f;
   const auto look = [&](const rtm::vector4f direction) {
      std::optional<PhysicsHit> hit = Sweep(physics, entity, agent, position, direction, lookDistance);
      // Something it already touches is not in the way of leaving it, or going along it.
      if (hit && rtm::vector_dot3(direction, hit->normal) > -1e-3f) {
         hit.reset();
      }
      const float distance = hit ? hit->distance : lookDistance;
      plan.looks[plan.lookCount++] = {.from = position, .to = rtm::vector_add(position, rtm::vector_mul(direction, distance)), .isClear = !hit};
      if (distance > bestDistance) {
         bestDistance = distance;
         best = direction;
      }
      return hit;
   };
   // There is no way round something to a goal that is in it, or up against it. Looking for one, the
   // agent would turn away as it got close, come back, and never settle. It goes straight on
   // instead, and comes to rest against it, as near as it can get.
   if (const std::optional<PhysicsHit> obstacle = look(ahead); obstacle && !IsGoalAgainst(physics, agent, obstacle->entity)) {
      for (const rtm::vector4f& direction : ComputeAvoidDirections(ahead)) {
         if (!look(direction)) {
            break;
         }
      }
      plan.velocity = rtm::vector_mul(best, speed);
   }
   return plan;
}


void
SteeringSystem::Update(GameplayContext& context) {
   // Until physics has run, there are no walls to be stopped by.
   if (!context.physics.IsRunning() || context.deltaTime <= 0.0f) {
      return;
   }
   Scene& scene = context.scene;
   scene.Each<SteeringAgent, Transform>([&](const Entity entity, SteeringAgent& agent, Transform& transform) {
      Transform world = scene.ComputeWorldTransform(entity);
      const SteeringPlan plan = PlanSteering(context.physics, entity, world.Translation, agent, context.deltaTime);
      const rtm::vector4f previousVelocity = agent.Velocity;
      agent.Velocity = Accelerate(previousVelocity, plan.velocity, agent.MaxAcceleration, context.deltaTime);
      // The velocity changes steadily over the frame, so the way moved is by its average. Moving by
      // the last velocity instead would go further on long frames than on short ones.
      const rtm::vector4f displacement = rtm::vector_mul(rtm::vector_add(previousVelocity, agent.Velocity), 0.5f * context.deltaTime);
      agent.IsBlocked = false;
      world.Translation = Move(context.physics, entity, agent, world.Translation, displacement, agent.Velocity, agent.IsBlocked);
      transform = RelativeTransform(world, scene.ComputeParentWorldTransform(entity), transform);
   });
}

}
