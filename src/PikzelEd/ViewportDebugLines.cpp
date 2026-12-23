#include "PikzelEd/ViewportDebugLines.h"
#include "Pikzel/AI/Sight.h"
#include "Pikzel/AI/SteeringAgent.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelEd/PhysicsDebugLines.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>

namespace Pikzel {

namespace {

// The colors the viewport draws IK with (see AddIKLines), linear.
constexpr std::array<float, 4> s_IKReachedColor = {0.2f, 0.9f, 0.3f, 1.0f};
constexpr std::array<float, 4> s_IKMissedColor = {1.0f, 0.25f, 0.2f, 1.0f};
constexpr std::array<float, 4> s_IKTargetColor = {0.1f, 0.85f, 1.0f, 1.0f};
constexpr std::array<float, 4> s_IKPoleColor = {1.0f, 0.3f, 0.9f, 1.0f};
// Foot placement rays: grey where they found nothing, and the ground's normal where they hit.
constexpr std::array<float, 4> s_FootRayColor = {0.6f, 0.6f, 0.6f, 1.0f};
constexpr std::array<float, 4> s_FootNormalColor = {1.0f, 0.85f, 0.2f, 1.0f};
// Jiggle chains, and the colliders they are kept out of.
constexpr std::array<float, 4> s_JiggleChainColor = {1.0f, 0.55f, 0.1f, 1.0f};
constexpr std::array<float, 4> s_JiggleColliderColor = {0.5f, 0.5f, 1.0f, 1.0f};
// What a Sight can see, its lines of sight, and where it last saw its target.
constexpr std::array<float, 4> s_SightConeColor = {0.9f, 0.7f, 0.25f, 1.0f};
constexpr std::array<float, 4> s_SightVisibleColor = {0.2f, 0.9f, 0.3f, 1.0f};
constexpr std::array<float, 4> s_SightBlockedColor = {1.0f, 0.25f, 0.2f, 1.0f};
constexpr std::array<float, 4> s_LastSeenColor = {0.1f, 0.85f, 1.0f, 1.0f};
// Where a SteeringAgent is going, how it is moving, and where it looked for a way.
constexpr std::array<float, 4> s_SteeringGoalColor = {1.0f, 0.3f, 0.9f, 1.0f};
constexpr std::array<float, 4> s_SteeringVelocityColor = {0.35f, 0.5f, 1.0f, 1.0f};
constexpr std::array<float, 4> s_SteeringClearColor = {0.2f, 0.9f, 0.3f, 1.0f};
constexpr std::array<float, 4> s_SteeringBlockedColor = {1.0f, 0.25f, 0.2f, 1.0f};


// Adds a cross of three lines, along the world axes, centred on the point.
void
AddCross(std::vector<DebugLine>& lines, const rtm::vector4f& centre, const float size, const std::array<float, 4>& color) {
   for (const rtm::vector4f axis : {rtm::vector_set(size, 0.0f, 0.0f), rtm::vector_set(0.0f, size, 0.0f), rtm::vector_set(0.0f, 0.0f, size)}) {
      lines.push_back({.from = rtm::vector_sub(centre, axis), .to = rtm::vector_add(centre, axis), .color = color});
   }
}


// Adds lines showing what each IK node of every playing graph solved: each chain as posed, joint
// to joint, in a color saying whether it reached; a cross on its target; and a cross on its pole,
// with a line to it from the chain's middle joint, the one the pole bends. Crosses are sized
// by the chain, so they read the same on a character of any size.
void
AddIKLines(const Scene& scene, const AnimationSystem& animation, std::vector<DebugLine>& lines) {
   scene.Each<const Animator>([&](const Entity entity, const Animator&) {
      for (const IKDebugChain& chain : animation.InspectIK(scene, entity)) {
         float length = 0.0f;
         for (std::size_t i = 1; i < chain.joints.size(); ++i) {
            const std::array<float, 4>& color = chain.isReached ? s_IKReachedColor : s_IKMissedColor;
            lines.push_back({.from = chain.joints[i - 1], .to = chain.joints[i], .color = color});
            length += rtm::vector_distance3(chain.joints[i - 1], chain.joints[i]);
         }
         // A single joint (an Aim IK of one) has no length to go by: use the distance to its target.
         if (chain.joints.size() == 1) {
            length = rtm::vector_distance3(chain.joints[0], chain.target);
         }
         const float crossSize = std::max(0.05f * length, 0.005f);
         AddCross(lines, chain.target, crossSize, s_IKTargetColor);
         if (chain.pole && !chain.joints.empty()) {
            AddCross(lines, *chain.pole, crossSize, s_IKPoleColor);
            lines.push_back({.from = chain.joints[chain.joints.size() / 2], .to = *chain.pole, .color = s_IKPoleColor});
         }
      }
   });
}


// Adds lines showing what each FootPlacement's rays found: each ray, from above the ankle down to
// where it hit the ground (or as far as it looked), a cross where it hit, and the ground's normal
// there. In metres, as rays are cast in world space.
void
AddFootPlacementLines(const Scene& scene, const FootPlacementSystem& footPlacement, std::vector<DebugLine>& lines) {
   scene.Each<const FootPlacement>([&](const Entity entity, const FootPlacement&) {
      for (const FootPlacementRay& ray : footPlacement.Inspect(scene, entity)) {
         lines.push_back({.from = ray.origin, .to = ray.hit.value_or(ray.end), .color = s_FootRayColor});
         if (ray.hit) {
            AddCross(lines, *ray.hit, 0.03f, s_IKTargetColor);
            lines.push_back({.from = *ray.hit, .to = rtm::vector_add(*ray.hit, rtm::vector_mul(ray.normal, 0.25f)), .color = s_FootNormalColor});
         }
      }
   });
}


// Adds a wireframe sphere: a circle in each plane of the world axes.
void
AddWireSphere(std::vector<DebugLine>& lines, const rtm::vector4f& centre, const float radius, const std::array<float, 4>& color) {
   constexpr int segmentCount = 16;
   for (int plane = 0; plane < 3; ++plane) {
      rtm::vector4f previous = centre;
      for (int segment = 0; segment <= segmentCount; ++segment) {
         const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(segment) / static_cast<float>(segmentCount);
         const float a = radius * std::cos(angle);
         const float b = radius * std::sin(angle);
         const rtm::vector4f offset = plane == 0 ? rtm::vector_set(a, b, 0.0f) : plane == 1 ? rtm::vector_set(0.0f, a, b)
                                                                                            : rtm::vector_set(a, 0.0f, b);
         const rtm::vector4f point = rtm::vector_add(centre, offset);
         if (segment > 0) {
            lines.push_back({.from = previous, .to = point, .color = color});
         }
         previous = point;
      }
   }
}


// Adds lines showing each JiggleBones character's chains as simulated, joint to joint out to the
// tip, a cross on each joint, and its colliders: a sphere at each end of a capsule, and the line
// between them.
void
AddJiggleLines(const Scene& scene, const JiggleSystem& jiggle, std::vector<DebugLine>& lines) {
   scene.Each<const JiggleBones>([&](const Entity entity, const JiggleBones&) {
      const JiggleDebug debug = jiggle.Inspect(scene, entity);
      for (const std::vector<rtm::vector4f>& chain : debug.chains) {
         for (std::size_t i = 1; i < chain.size(); ++i) {
            lines.push_back({.from = chain[i - 1], .to = chain[i], .color = s_JiggleChainColor});
            AddCross(lines, chain[i], std::max(0.1f * rtm::vector_distance3(chain[i - 1], chain[i]), 0.003f), s_JiggleChainColor);
         }
      }
      for (const JiggleCollider& collider : debug.colliders) {
         AddWireSphere(lines, collider.start, collider.radius, s_JiggleColliderColor);
         if (rtm::vector_distance3(collider.start, collider.end) > 1e-4f) {
            AddWireSphere(lines, collider.end, collider.radius, s_JiggleColliderColor);
            lines.push_back({.from = collider.start, .to = collider.end, .color = s_JiggleColliderColor});
         }
      }
   });
}


// Adds a wireframe of the part of a sphere a Sight sees: its edge, lines out to that from the eye,
// and two arcs across the far side. Every point is range from the eye, at an angle from forward
// and turned about it, so any cone can be drawn, one wider than half a turn too.
void
AddSightCone(std::vector<DebugLine>& lines, const Transform& eye, const Sight& sight) {
   constexpr float pi = std::numbers::pi_v<float>;
   constexpr int segmentCount = 32;
   constexpr int spokeInterval = 4;
   const float halfAngle = std::clamp(0.5f * sight.ConeAngle, 0.0f, pi);
   const auto getPoint = [&](const float angle, const float turn) {
      const rtm::vector4f local = rtm::vector_set(std::sin(angle) * std::cos(turn), std::sin(angle) * std::sin(turn), -std::cos(angle));
      return rtm::vector_add(eye.Translation, rtm::quat_mul_vector3(rtm::vector_mul(local, sight.Range), eye.Rotation));
   };

   for (int segment = 0; segment < segmentCount; ++segment) {
      const float start = static_cast<float>(segment) / static_cast<float>(segmentCount);
      const float end = static_cast<float>(segment + 1) / static_cast<float>(segmentCount);
      const rtm::vector4f edge = getPoint(halfAngle, 2.0f * pi * start);
      lines.push_back({.from = edge, .to = getPoint(halfAngle, 2.0f * pi * end), .color = s_SightConeColor});
      if (segment % spokeInterval == 0) {
         lines.push_back({.from = eye.Translation, .to = edge, .color = s_SightConeColor});
      }
      for (const float turn : {0.0f, 0.5f * pi}) {
         lines.push_back({.from = getPoint(halfAngle * (2.0f * start - 1.0f), turn), .to = getPoint(halfAngle * (2.0f * end - 1.0f), turn), .color = s_SightConeColor});
      }
   }
}


// Adds lines showing each Sight's cone and, while the scene plays, its lines of sight, looked along
// again from where everything has ended up this frame, and a cross where it last saw its target.
// While the scene is edited there are no bodies to block the view, so only the cone is drawn.
void
AddSightLines(const World& world, std::vector<DebugLine>& lines) {
   const Scene& scene = world.GetScene();
   scene.Each<const Sight>([&](const Entity entity, const Sight& sight) {
      AddSightCone(lines, scene.ComputeWorldTransform(entity), sight);
      if (!world.IsSimulating()) {
         return;
      }
      for (const SightLine& line : LookForTarget(scene, world.GetPhysics(), entity, sight).Get()) {
         if (line.result == SightResult::Visible || line.result == SightResult::Blocked) {
            lines.push_back({.from = line.from, .to = line.to, .color = line.result == SightResult::Visible ? s_SightVisibleColor : s_SightBlockedColor});
         }
      }
      if (sight.TimeSinceSeen >= 0.0f) {
         AddCross(lines, sight.LastSeenPosition, 0.25f, s_LastSeenColor);
      }
   });
}


// Adds lines showing the sphere each SteeringAgent flies as and, while the scene plays, its goal,
// its velocity (as far as it goes in a second) and, if something is in its way, where it looks for a
// way round, planned again from where it has ended up this frame.
void
AddSteeringLines(const World& world, std::vector<DebugLine>& lines) {
   const Scene& scene = world.GetScene();
   scene.Each<const SteeringAgent>([&](const Entity entity, const SteeringAgent& agent) {
      const rtm::vector4f position = scene.ComputeWorldTransform(entity).Translation;
      AddWireSphere(lines, position, agent.Radius, s_SteeringVelocityColor);
      if (!world.IsSimulating()) {
         return;
      }
      lines.push_back({.from = position, .to = rtm::vector_add(position, agent.Velocity), .color = s_SteeringVelocityColor});
      if (!agent.HasGoal) {
         return;
      }
      AddCross(lines, agent.Goal, 0.25f, s_SteeringGoalColor);
      lines.push_back({.from = position, .to = agent.Goal, .color = s_SteeringGoalColor});
      const SteeringPlan plan = PlanSteering(world.GetPhysics(), entity, position, agent, PhysicsWorld::FixedDeltaTime);
      if (plan.lookCount > 1) {
         for (const SteeringLook& look : plan.GetLooks()) {
            lines.push_back({.from = look.from, .to = look.to, .color = look.isClear ? s_SteeringClearColor : s_SteeringBlockedColor});
         }
      }
   });
}

}


void
AddViewportDebugLines(const ViewportPanel& viewport, World& world, const ScriptSystem* scripts, std::vector<DebugLine>& lines) {
   if (viewport.IsIKViewEnabled()) {
      AddIKLines(world.GetScene(), world.GetAnimation(), lines);
      AddFootPlacementLines(world.GetScene(), world.GetFootPlacement(), lines);
      AddJiggleLines(world.GetScene(), world.GetJiggle(), lines);
   }
   if (viewport.IsPhysicsViewEnabled()) {
      AddPhysicsLines(world.GetScene(), world.GetPhysics(), world.GetCollisionMeshes(), lines);
      AddRagdollLines(world.GetScene(), world.GetRagdolls(), lines);
   }
   if (viewport.IsAiViewEnabled()) {
      AddSightLines(world, lines);
      AddSteeringLines(world, lines);
   }
   if (viewport.IsScriptViewEnabled() && scripts != nullptr) {
      const std::span<const DebugLine> scriptLines = scripts->GetDebugLines();
      lines.insert(lines.end(), scriptLines.begin(), scriptLines.end());
   }
}

}
