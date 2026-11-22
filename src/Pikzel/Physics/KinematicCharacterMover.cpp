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


bool
GatherPlanes(const b3ShapeId shapeId, const b3PlaneResult* results, const int resultCount, void* context) {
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
// changes the body's speed along n, at the contact point, by dv is
//
//    impulse = dv / k,  k = 1/m + (r x n) . I^-1 (r x n)
//
// where r runs from the body's centre of mass to the contact point, and k is the body's
// resistance to being moved along n at that point (its "effective mass" is 1/k). The first term
// is for moving it, the second for turning it.
//
// With v_b and v_c the body's and the character's speeds along n, the body must end up moving
// away at no less than v_c. The change is made in two parts, because the character is limited in
// one and not the other:
//
//  - Holding: bringing v_b up to min(v_c, 0). A body moving into the character is stopped, or
//    slowed to the speed the character backs away at. Nothing can push the character back, so
//    this part has no limit: with less, the body would pass into the capsule. It is what holds up
//    a crate dropped on the character's head, and bounces a ball thrown at it.
//  - Shoving: bringing it on from there up to v_c, when the character moves towards the body.
//    This is the effort of walking into something, and what MaxPushForce limits: the frame's
//    shoves together may use at most MaxPushForce x dt of impulse, shared out in proportion when
//    they ask for more. A body held back by more than that force (friction with the floor, a
//    motor, its own weight) does not move, and the planes stop the character against it.
//
// A body already moving away faster is left alone: the character pushes, never pulls.
//
// The limit is a force, rather than a ratio of masses, because a kinematic character has no mass,
// and what resists it is often not mass but a door's motor or a crate's friction with the floor.
// A dynamic character's strength is a force too (MaxGroundForce).
void
PushBodies(const PlaneGatherer& gatherer, const b3Vec3 characterVelocity, const float maxPushForce, const float deltaTime) {
   struct Push {
      b3BodyId body;
      b3Pos point;
      b3Vec3 normal;
      float hold = 0.0f;
      float shove = 0.0f;
   };
   std::array<Push, s_MaxPlanes> pushes;
   int pushCount = 0;
   float totalShove = 0.0f;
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
      const float bodySpeed = b3Dot(pointVelocity, normal);
      const float characterSpeed = b3Dot(characterVelocity, normal);
      const float heldSpeed = std::min(characterSpeed, 0.0f);
      const float hold = std::max(heldSpeed - bodySpeed, 0.0f) / k;
      const float shove = std::max(characterSpeed - std::max(bodySpeed, heldSpeed), 0.0f) / k;
      if (hold > 0.0f || shove > 0.0f) {
         pushes[pushCount++] = {.body = body, .point = point, .normal = normal, .hold = hold, .shove = shove};
         totalShove += shove;
      }
   }

   const float shoveBudget = maxPushForce * deltaTime;
   const float shoveScale = totalShove > shoveBudget ? shoveBudget / totalShove : 1.0f;
   for (int i = 0; i < pushCount; ++i) {
      const Push& push = pushes[i];
      const float impulse = push.hold + push.shove * shoveScale;
      if (impulse > 0.0f) {
         b3Body_ApplyLinearImpulse(push.body, b3MulSV(impulse, push.normal), push.point, true);
      }
   }
}


// Step 3: collides, solves and casts the capsule from position towards target until it barely
// moves or runs out of tries, and returns where it got to. gatherer is left with the planes of
// the last collide.
b3Pos
CollideAndSlide(const b3WorldId world, const b3Capsule& capsule, const b3QueryFilter filter, b3Pos position, const b3Pos target, PlaneGatherer& gatherer) {
   for (int iteration = 0; iteration < s_MaxIterations; ++iteration) {
      gatherer.origin = position;
      gatherer.count = 0;
      b3World_CollideMover(world, position, &capsule, filter, GatherPlanes, &gatherer);

      const b3PlaneSolverResult solved = b3SolvePlanes(b3SubPos(target, position), gatherer.planes.data(), gatherer.count);
      const float fraction = b3World_CastMover(world, position, &capsule, solved.delta, filter, nullptr, nullptr);
      const b3Vec3 delta = b3MulSV(fraction, solved.delta);
      position = b3OffsetPos(position, delta);
      if (b3LengthSquared(delta) < s_MoveTolerance * s_MoveTolerance) {
         break;
      }
   }
   return position;
}


// How far apart a and b are across the ground, ignoring height.
float
HorizontalDistance(const b3Pos a, const b3Pos b) {
   const b3Vec3 d = b3SubPos(a, b);
   return std::sqrt(d.x * d.x + d.z * d.z);
}


// Step 3b: the move from start to target made from up to lift higher: sweep the capsule up, slide
// it towards the raised target, and sweep it back down by as much as it went up, stopping on
// whatever it lands on (the edge of the step it has climbed). Returns where it ends up; gatherer
// is left with the planes it touches there.
b3Pos
StepUp(const b3WorldId world, const b3Capsule& capsule, const b3QueryFilter filter, const b3Pos start, const b3Pos target, const float lift, PlaneGatherer& gatherer) {
   const b3Vec3 up = {0.0f, lift, 0.0f};
   const float raisedFraction = b3World_CastMover(world, start, &capsule, up, filter, nullptr, nullptr);
   const b3Vec3 raise = b3MulSV(raisedFraction, up);
   b3Pos position = CollideAndSlide(world, capsule, filter, b3OffsetPos(start, raise), b3OffsetPos(target, raise), gatherer);

   const b3Vec3 down = b3Neg(raise);
   const float loweredFraction = b3World_CastMover(world, position, &capsule, down, filter, nullptr, nullptr);
   position = b3OffsetPos(position, b3MulSV(loweredFraction, down));

   // The planes for pushing, clipping and contacts are those where the capsule ends up.
   gatherer.origin = position;
   gatherer.count = 0;
   b3World_CollideMover(world, position, &capsule, filter, GatherPlanes, &gatherer);
   return position;
}

}


b3Capsule
MakeCharacterCapsule(const CharacterController& controller) {
   const CharacterCapsule capsule = GetCharacterCapsule(controller);
   return {.center1 = {0.0f, capsule.lowerCenter, 0.0f}, .center2 = {0.0f, capsule.upperCenter, 0.0f}, .radius = capsule.radius};
}


b3Capsule
MakeCharacterSensorCapsule(const CharacterController& controller) {
   const CharacterCapsule capsule = GetCharacterCapsule(controller);
   return {.center1 = {0.0f, capsule.radius, 0.0f}, .center2 = {0.0f, capsule.upperCenter, 0.0f}, .radius = capsule.radius};
}


void
MoveKinematicCharacter(const b3WorldId world, CharacterController& controller, KinematicCharacterMoverState& state, const b3Vec3 move, const b3QueryFilter filter, const float gravity, const float deltaTime) {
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
   state.position = CollideAndSlide(world, capsule, filter, start, target, gatherer);

   // 3b. Step up. On ground, if the slide lost some of the move across the ground, try it again
   // from higher up: lift the capsule to its rest height, slide, and put it back down. Keep that
   // if it got further.
   //
   // The spring alone climbs steps only if it lifts the capsule before the capsule reaches the
   // next riser. On a flight of stairs it often cannot: with treads not much deeper than the
   // capsule is wide, the front of the capsule is at the next riser almost as soon as its centre,
   // and the ray, are over the tread it is climbing onto, and the capsule is still as much as a
   // step low. The riser's face then stops it, for a frame or so, until the spring catches up:
   // the character stalls at every step. Lifting the capsule out of the spring's lag, only to its
   // rest height above the ground it stands on, clears anything no taller than StepHeight, as the
   // capsule at rest always does, and no more: the tall step that should block still does.
   if (controller.IsGrounded) {
      const float lift = restLength - ground.fraction * reach;
      const float horizontalMissed = HorizontalDistance(target, state.position);
      if (lift > s_MoveTolerance && horizontalMissed > s_MoveTolerance) {
         PlaneGatherer stepGatherer;
         const b3Pos stepped = StepUp(world, capsule, filter, start, target, lift, stepGatherer);
         if (HorizontalDistance(target, stepped) < horizontalMissed - s_MoveTolerance) {
            state.position = stepped;
            gatherer = stepGatherer;
         }
      }
   }

   // 4. Push, at the speed the character meant to go. Its actual speed is no use: pressed against
   // a crate, it has not moved, and would not push it.
   PushBodies(gatherer, b3MulSV(1.0f / deltaTime, b3SubPos(target, start)), std::max(controller.MaxPushForce, 0.0f), deltaTime);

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
