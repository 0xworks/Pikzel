#include "Pikzel/Physics/KinematicCharacterMover.h"

#include <box3d/box3d.h>
#include <box3d/collision.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>

namespace Pikzel {

namespace {

// The most collision planes kept from one collide. A capsule touches a handful of surfaces at
// once; a mesh can give a plane per triangle touched, so there is room to spare. Planes beyond
// this are dropped, which at worst lets the capsule press a little into a crowded corner.
constexpr int s_MaxPlanes = 32;
// How many times a frame the capsule collides, solves and casts (step 3 in KinematicCharacterMover.h).
// Each pass resolves what the last ran into; moves that need more than a few are rare, and
// running out only shortens the move this frame.
constexpr int s_MaxIterations = 5;
// A pass that moves the capsule less than this, in metres, ends the iterations.
constexpr float s_MoveTolerance = 0.001f;
// The ground spring's ray reaches at least this far below the capsule's rest height, so that a
// character with a StepHeight of zero still finds the ground it stands on.
constexpr float s_MinGroundReach = 0.05f;

// The planes the capsule touches, gathered by b3World_CollideMover's callback, with what is
// needed to push the bodies they belong to.
struct PlaneGatherer {
   b3Pos origin;
   std::array<b3CollisionPlane, s_MaxPlanes> planes;
   // The point each plane was found at, in world space, and the shape it belongs to.
   std::array<b3Pos, s_MaxPlanes> points;
   std::array<b3ShapeId, s_MaxPlanes> shapes;
   int count = 0;
};


bool GatherPlanes(const b3ShapeId shapeId, const b3PlaneResult* results, const int resultCount, void* context) {
   PlaneGatherer& gatherer = *static_cast<PlaneGatherer*>(context);
   for (int i = 0; i < resultCount && gatherer.count < s_MaxPlanes; ++i) {
      // A pushLimit of FLT_MAX makes the plane rigid: the solver may push the capsule as far as
      // it needs to get it out. clipVelocity lets step 5 clip against it.
      gatherer.planes[gatherer.count] = {.plane = results[i].plane, .pushLimit = FLT_MAX, .push = 0.0f, .clipVelocity = true};
      // The point is relative to the origin the collide was made from.
      gatherer.points[gatherer.count] = b3OffsetPos(gatherer.origin, results[i].point);
      gatherer.shapes[gatherer.count] = shapeId;
      ++gatherer.count;
   }
   // Carry on looking for more.
   return true;
}


// Step 4: push every dynamic body the capsule touches out of its way.
//
// This is the solver's contact constraint along each plane's normal, between the character
// (infinitely heavy: its inverse mass is zero) and the body. The impulse along the normal n that
// makes the body's velocity at the contact point match the character's along n is
//
//    impulse = -(v_rel . n) / k,  k = 1/m + (r x n) . I^-1 (r x n)
//
// where v_rel is the body's point velocity minus the character's, r runs from the body's centre
// of mass to the contact point, and k is the body's resistance to being moved along n at that
// point (its "effective mass" is 1/k). The first term is for moving it, the second for turning
// it. A body moving away already (impulse below zero) is left alone: the character pushes, never
// pulls.
void PushBodies(const PlaneGatherer& gatherer, const b3Vec3 characterVelocity) {
   for (int i = 0; i < gatherer.count; ++i) {
      const b3BodyId body = b3Shape_GetBody(gatherer.shapes[i]);
      if (b3Body_GetType(body) != b3_dynamicBody) {
         continue;
      }
      const b3Pos point = gatherer.points[i];
      // The planes face the character; the push goes the other way.
      const b3Vec3 normal = b3Neg(gatherer.planes[i].plane.normal);

      const b3Vec3 r = b3SubPos(point, b3Body_GetWorldCenter(body));
      const b3Vec3 rn = b3Cross(r, normal);
      const float k = b3Body_GetInverseMass(body) + b3Dot(rn, b3MulMV(b3Body_GetWorldInverseRotationalInertia(body), rn));
      if (k <= 0.0f) {
         continue;
      }
      const b3Vec3 pointVelocity = b3Add(b3Body_GetLinearVelocity(body), b3Cross(b3Body_GetAngularVelocity(body), r));
      const float normalSpeed = b3Dot(b3Sub(pointVelocity, characterVelocity), normal);
      const float impulse = std::max(-normalSpeed / k, 0.0f);
      if (impulse > 0.0f) {
         b3Body_ApplyLinearImpulse(body, b3MulSV(impulse, normal), point, true);
      }
   }
}

}


b3Capsule MakeCharacterCapsule(const CharacterController& controller) {
   const CharacterCapsule capsule = GetCharacterCapsule(controller);
   return {.center1 = {0.0f, capsule.lowerCenter, 0.0f}, .center2 = {0.0f, capsule.upperCenter, 0.0f}, .radius = capsule.radius};
}


void MoveKinematicCharacter(const b3WorldId world, CharacterController& controller, KinematicCharacterMoverState& state, const b3Vec3 move, const b3QueryFilter filter, const float gravity, const float deltaTime) {
   const b3Capsule capsule = MakeCharacterCapsule(controller);
   const b3Pos start = state.position;

   // 1. The ground spring. Its rest length is the distance from the lower hemisphere's centre down
   // to the feet, so at rest the feet are on the ground.
   const float restLength = capsule.center1.y;
   const float reach = restLength + std::max(capsule.center1.y - capsule.radius, s_MinGroundReach);
   const b3Pos rayOrigin = b3OffsetPos(state.position, capsule.center1);
   // The skirt, if needed, faces the way the character is moving: it has no velocity of its own.
   const CharacterGround ground = FindCharacterGround(world, rayOrigin, reach, restLength, capsule.radius, move, std::cos(controller.MaxSlopeAngle), filter);
   // A character moving up (jumping) leaves the ground, rather than the spring pulling it back.
   const bool isRising = controller.VerticalSpeed > 0.0f;
   controller.IsGrounded = ground.isWalkable && !isRising;
   state.probe = GroundProbe{.origin = ground.origin, .reach = reach, .restLength = restLength, .isHit = ground.isHit, .fraction = ground.fraction, .normal = ground.normal, .isWalkable = ground.isWalkable};
   state.groundVelocity = controller.IsGrounded ? b3Body_GetWorldPointVelocity(ground.body, ground.point) : b3Vec3{0.0f, 0.0f, 0.0f};
   b3Vec3 groundMove = move;
   if (controller.IsGrounded) {
      const float offset = ground.fraction * reach - restLength;
      state.springSpeed = b3SpringDamper(controller.SpringFrequency, controller.SpringDampingRatio, offset, state.springSpeed, deltaTime);
      // Walking on a slope, the move along the ground is tilted to follow it: up or down by as
      // much as the slope rises or falls over the move's horizontal distance. Left to the spring,
      // the character would sink into a slope it walks up (and float off one it walks down) by
      // however far the spring lags behind, which at a run is several centimetres. On a plane
      // with normal n, moving (x, z) changes the height by -(n.x x + n.z z) / n.y.
      groundMove.y -= (ground.normal.x * move.x + ground.normal.z * move.z) / ground.normal.y;
   } else {
      state.springSpeed = 0.0f;
   }

   // 2. Gravity. On the ground the character has no vertical speed of its own: the ground holds it
   // up, so gravity does not build up while it stands, and the spring keeps it at the right
   // height. (Letting gravity act on the ground too would leave the spring compressed, and the
   // character standing a little way into the ground.) In the air, gravity pulls it down.
   if (controller.IsGrounded) {
      controller.VerticalSpeed = 0.0f;
   } else {
      controller.VerticalSpeed += gravity * controller.GravityScale * deltaTime;
   }

   // 3. Collide and slide, towards the target.
   const float verticalMove = (controller.VerticalSpeed + state.springSpeed) * deltaTime;
   const b3Pos target = b3OffsetPos(start, b3Add(groundMove, {0.0f, verticalMove, 0.0f}));
   PlaneGatherer gatherer;
   for (int iteration = 0; iteration < s_MaxIterations; ++iteration) {
      gatherer.origin = state.position;
      gatherer.count = 0;
      b3World_CollideMover(world, state.position, &capsule, filter, GatherPlanes, &gatherer);

      const b3PlaneSolverResult solved = b3SolvePlanes(b3SubPos(target, state.position), gatherer.planes.data(), gatherer.count);
      const float fraction = b3World_CastMover(world, state.position, &capsule, solved.delta, filter, nullptr, nullptr);
      const b3Vec3 delta = b3MulSV(fraction, solved.delta);
      state.position = b3OffsetPos(state.position, delta);
      if (b3LengthSquared(delta) < s_MoveTolerance * s_MoveTolerance) {
         break;
      }
   }

   // 4. Push, at the speed the character meant to go. Its actual speed is no use: pressed against
   // a crate, it has not moved, and would not push it.
   PushBodies(gatherer, b3MulSV(1.0f / deltaTime, b3SubPos(target, start)));

   // 5. Clip the vertical speed against what the capsule touches.
   controller.VerticalSpeed = b3ClipVector({0.0f, controller.VerticalSpeed, 0.0f}, gatherer.planes.data(), gatherer.count).y;

   state.touching.clear();
   for (int i = 0; i < gatherer.count; ++i) {
      const b3ShapeId shape = gatherer.shapes[i];
      if (std::ranges::none_of(state.touching, [&](const b3ShapeId touched) {
             return B3_ID_EQUALS(touched, shape);
          })) {
         state.touching.push_back(shape);
      }
   }
}

}
