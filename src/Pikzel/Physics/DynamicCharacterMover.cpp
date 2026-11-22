#include "Pikzel/Physics/DynamicCharacterMover.h"

#include "Pikzel/Physics/CollisionFilters.h"

#include <box3d/box3d.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>

namespace Pikzel {

namespace {

// The pogo ray reaches at least this far below the rest height while grounded, so that a
// character with a StepHeight of zero still finds the ground it stands on.
constexpr float s_MinGroundReach = 0.05f;
// Below this horizontal speed on the ground, in metres per second, the character stops dead.
constexpr float s_MinSpeed = 0.1f;
// Below this speed, friction takes off a fixed amount of speed rather than a fraction of it, so
// that the character comes to a stop quickly rather than creeping towards it (see Step).
constexpr float s_StopSpeed = 3.0f;
// How long on ground too steep to stand on before the mover's force has faded out entirely, in
// seconds.
constexpr float s_SlideDuration = 0.2f;
// The steps after a jump during which the pogo ray hitting the ground does not end it.
constexpr int s_JumpGraceSteps = 2;
// The pogo's force limits, as multiples of the character's weight. Compression is how hard it may
// push the character up off the ground (landing from a height needs a lot); tension is how hard
// it may pull it down onto the ground (to stay on it going over a crest).
constexpr float s_PogoCompressionScale = 100.0f;
constexpr float s_PogoTensionScale = 100.0f;
// Lifts and moves shorter than this, in metres, are not worth stepping up for (see StepUp).
constexpr float s_StepTolerance = 0.001f;
// How far above a step's edge a step up leaves the capsule, in metres. Left just touching, the
// edge's contact would still take some of the body's speed.
constexpr float s_StepClearance = 0.01f;


// Accepts every shape except those of the body in context: the character's capsule casts ignore
// the character itself.
bool
IsNotCharacter(const b3ShapeId shapeId, void* context) {
   return !B3_ID_EQUALS(b3Shape_GetBody(shapeId), *static_cast<const b3BodyId*>(context));
}


float
GetCapsuleVolume(const b3Capsule& capsule) {
   constexpr float pi = std::numbers::pi_v<float>;
   const float length = b3Length(b3Sub(capsule.center2, capsule.center1));
   const float r = capsule.radius;
   return pi * r * r * length + 4.0f / 3.0f * pi * r * r * r;
}

}


void
DynamicCharacterMover::Create(const b3WorldId world, const CharacterController& controller, const b3Pos position, b3ShapeDef shapeDef, const b3QueryFilter queryFilter) {
   *this = DynamicCharacterMover{};
   m_World = world;
   m_QueryFilter = queryFilter;
   m_Capsule = MakeCharacterCapsule(controller);

   b3BodyDef anchorDef = b3DefaultBodyDef();
   anchorDef.name = "character anchor";
   m_Anchor = b3CreateBody(world, &anchorDef);

   b3BodyDef bodyDef = b3DefaultBodyDef();
   bodyDef.type = b3_dynamicBody;
   bodyDef.position = position;
   bodyDef.gravityScale = controller.GravityScale;
   // Upright whatever hits it. The mover joint and pogo handle all of its movement.
   bodyDef.motionLocks = {.angularX = true, .angularY = true, .angularZ = true};
   // Gameplay may ask it to move at any moment; a sleeping body would not.
   bodyDef.enableSleep = false;
   bodyDef.name = "character";
   m_Body = b3CreateBody(world, &bodyDef);

   // Mass is given directly, which is easier to choose for a character than a density.
   shapeDef.density = std::max(controller.Mass, 0.1f) / GetCapsuleVolume(m_Capsule);
   // Friction against the ground would fight the mover joint, which does the character's
   // braking itself (see Step); restitution would bounce it off walls.
   shapeDef.baseMaterial.friction = 0.0f;
   shapeDef.baseMaterial.restitution = 0.0f;
   // Sensors see the sensor visitor instead (below). With both, a character in a tall sensor
   // would enter it twice.
   b3ShapeDef capsuleDef = shapeDef;
   capsuleDef.enableSensorEvents = false;
   b3CreateCapsuleShape(m_Body, &capsuleDef, &m_Capsule);

   // The sensor visitor: a capsule reaching down to the feet, which only sensors see (see
   // MakeSensorVisitorFilter). It has no mass and collides with nothing, so it changes nothing about
   // how the character moves.
   b3ShapeDef visitorDef = shapeDef;
   visitorDef.density = 0.0f;
   visitorDef.filter = MakeSensorVisitorFilter(shapeDef.filter);
   visitorDef.enableSensorEvents = true;
   visitorDef.enableContactEvents = false;
   visitorDef.enableHitEvents = false;
   const b3Capsule visitor = MakeCharacterSensorCapsule(controller);
   b3CreateCapsuleShape(m_Body, &visitorDef, &visitor);

   CreateMoverJoint(m_Anchor, controller.MaxGroundForce);
}


void
DynamicCharacterMover::Destroy() {
   // Destroying a body destroys the joints attached to it.
   if (b3Body_IsValid(m_Body)) {
      b3DestroyBody(m_Body);
   }
   if (b3Body_IsValid(m_Anchor)) {
      b3DestroyBody(m_Anchor);
   }
   *this = DynamicCharacterMover{};
}


void
DynamicCharacterMover::Teleport(const b3Pos position) {
   b3Body_SetTransform(m_Body, position, b3Quat_identity);
   b3Body_SetLinearVelocity(m_Body, {0.0f, 0.0f, 0.0f});
   DestroyPogo();
   m_Velocity = {0.0f, 0.0f, 0.0f};
   m_Ground = {};
   m_TimeSliding = 0.0f;
   m_IsOnGround = false;
   m_IsWalkable = false;
   m_IsJumping = false;
   m_Probe.reset();
}


void
DynamicCharacterMover::SetVerticalSpeed(const float speed) {
   b3Vec3 velocity = b3Body_GetLinearVelocity(m_Body);
   velocity.y = speed;
   if (speed > 0.0f) {
      // Jumping off something that moves up (a lift, the end of a seesaw) adds its speed there.
      if (m_Ground.isHit && b3Body_IsValid(m_Ground.body)) {
         velocity.y += b3Body_GetWorldPointVelocity(m_Ground.body, m_Ground.point).y;
      }
      Launch();
   }
   b3Body_SetLinearVelocity(m_Body, velocity);
}


b3Vec3
DynamicCharacterMover::GetGroundVelocity() const {
   const b3Vec3 velocity = b3Body_GetLinearVelocity(m_Body);
   if (!m_IsOnGround || !b3Body_IsValid(m_Ground.body)) {
      return velocity;
   }
   return b3Sub(velocity, b3Body_GetWorldPointVelocity(m_Ground.body, m_Ground.point));
}


void
DynamicCharacterMover::Launch() {
   m_IsOnGround = false;
   m_IsWalkable = false;
   m_IsJumping = true;
   m_JumpSteps = 0;
}


// Movement follows Quake's ground and air model (PM_Friction and PM_Accelerate in Quake's
// pmove.c): friction takes speed away on the ground, and acceleration adds speed towards the
// direction asked for, up to the speed asked for. Velocity the character is not asked for (from
// being knocked aside, or carried off a ledge) is not cancelled outright: friction wears it away
// on the ground, and in the air it is kept but for what AirControl can steer.
//
// The result is the target velocity for the mover joint, which then reaches it only as far as its
// force allows: that is where the physics comes in.
void
DynamicCharacterMover::Step(const CharacterController& controller, const b3Vec3 desiredVelocity, const float timeStep) {
   // 1. The pogo ray, and the skirt if it finds no walkable ground.
   const float restLength = m_Capsule.center1.y;
   const float stepDown = std::max(m_Capsule.center1.y - m_Capsule.radius, s_MinGroundReach);
   const float reach = m_IsOnGround ? restLength + stepDown : restLength;
   const b3Pos origin = b3OffsetPos(b3Body_GetPosition(m_Body), m_Capsule.center1);
   // The skirt, if needed, faces the way the body is moving.
   m_Ground = FindCharacterGround(m_World, origin, reach, restLength, m_Capsule.radius, b3Body_GetLinearVelocity(m_Body), std::cos(controller.MaxSlopeAngle), m_QueryFilter, m_Body);

   // 2. Ground state. A jump ends once the character is no longer moving away from the ground.
   if (m_IsJumping) {
      ++m_JumpSteps;
      if (m_JumpSteps > s_JumpGraceSteps && m_Ground.isHit && b3Dot(m_Velocity, m_Ground.normal) <= 0.0f) {
         m_IsJumping = false;
      }
   }
   if (m_Ground.isHit) {
      m_IsWalkable = m_Ground.isWalkable;
      m_IsOnGround = !m_IsJumping;
      if (m_IsOnGround) {
         m_TimeSliding = m_IsWalkable ? std::max(m_TimeSliding - timeStep, 0.0f) : std::min(m_TimeSliding + timeStep, s_SlideDuration);
      }
   } else {
      m_IsOnGround = false;
      m_IsWalkable = false;
      m_TimeSliding = std::max(m_TimeSliding - timeStep, 0.0f);
   }
   m_Probe = GroundProbe{.origin = m_Ground.origin, .reach = reach, .restLength = restLength, .isHit = m_Ground.isHit, .fraction = m_Ground.fraction, .normal = m_Ground.normal, .isWalkable = m_Ground.isWalkable};

   // 3. The anchor: a moving platform under the character, or its own static body. The mover
   // joint is recreated when it changes, or if the platform it held to has been destroyed.
   b3BodyId anchor = m_Anchor;
   if (m_Ground.isHit && b3Body_GetType(m_Ground.body) == b3_kinematicBody) {
      anchor = m_Ground.body;
   }
   const bool isMoverJointValid = b3Joint_IsValid(m_MoverJoint);
   if (!isMoverJointValid || !B3_ID_EQUALS(b3Joint_GetBodyA(m_MoverJoint), anchor)) {
      if (isMoverJointValid) {
         b3DestroyJoint(m_MoverJoint, false);
      }
      CreateMoverJoint(anchor, controller.MaxGroundForce);
   }

   // 4. The target velocity, relative to the anchor. The mover joint drives only the horizontal
   // part; the pogo and gravity own the vertical.
   m_Velocity = b3Sub(b3Body_GetLinearVelocity(m_Body), b3Body_GetLinearVelocity(anchor));

   // Friction. Above s_StopSpeed it takes off a fixed fraction of the speed each second, like
   // damping; below, a fixed amount, so that the character stops promptly rather than creeping.
   if (m_IsOnGround) {
      const float speed = std::hypot(m_Velocity.x, m_Velocity.z);
      if (speed < s_MinSpeed) {
         m_Velocity.x = 0.0f;
         m_Velocity.z = 0.0f;
      } else {
         const float drop = std::max(speed, s_StopSpeed) * controller.Friction * timeStep;
         const float scale = std::max(speed - drop, 0.0f) / speed;
         m_Velocity.x *= scale;
         m_Velocity.z *= scale;
      }
   }

   // Acceleration, towards the desired velocity's direction, until the speed along it reaches
   // the desired speed. Speed across it is left to friction. Quake scales the acceleration by the
   // desired speed; here it is at least s_StopSpeed, so that acceleration always beats friction
   // (with Acceleration >= Friction) and a slow walk reaches its speed rather than settling short.
   const b3Vec3 desired{desiredVelocity.x, 0.0f, desiredVelocity.z};
   float desiredSpeed = 0.0f;
   const b3Vec3 direction = b3GetLengthAndNormalize(&desiredSpeed, desired);
   const float addSpeed = desiredSpeed - b3Dot(m_Velocity, direction);
   if (addSpeed > 0.0f) {
      const float control = IsGrounded() ? 1.0f : controller.AirControl;
      const float accelerateSpeed = std::min(control * controller.Acceleration * std::max(desiredSpeed, s_StopSpeed) * timeStep, addSpeed);
      m_Velocity.x += accelerateSpeed * direction.x;
      m_Velocity.z += accelerateSpeed * direction.z;
   }

   // The force the joint may use: full on walkable ground, fading out while sliding on steep
   // ground (so the character cannot walk up it), and a little in the air.
   float maxForce = controller.MaxAirForce;
   if (m_IsOnGround) {
      maxForce = std::clamp(1.0f - m_TimeSliding / s_SlideDuration, 0.0f, 1.0f) * controller.MaxGroundForce;
   }
   b3MoverJoint_SetMaxVelocityForce(m_MoverJoint, maxForce);
   b3MoverJoint_SetLinearVelocity(m_MoverJoint, m_Velocity);

   // 4b. Step up, if the next riser is in the way.
   if (IsGrounded()) {
      const b3Vec3 anchorVelocity = b3Body_GetLinearVelocity(anchor);
      StepUp(restLength - m_Ground.fraction * reach, b3MulSV(timeStep, b3Vec3{m_Velocity.x + anchorVelocity.x, 0.0f, m_Velocity.z + anchorVelocity.z}));
   }

   // 5. The pogo.
   if (m_Ground.isHit && b3IsNormalized(m_Ground.normal)) {
      UpdatePogo(controller, restLength);
   } else {
      DestroyPogo();
   }
}


// The pogo climbs a step only if it lifts the capsule before the capsule reaches the next riser.
// On a flight of stairs it often cannot: with treads not much deeper than the capsule is wide,
// the capsule's front is at the next riser almost as soon as the pogo ray is over the tread it is
// climbing onto, while the capsule is still as much as a step low. The riser's face then stops the
// body dead, and the character takes several steps to get back up to speed: it stalls at every
// step. (The kinematic mover steps up for the same reason; see KinematicCharacterMover.cpp.)
//
// So, before the simulation moves the body, sweep its capsule along the move it is about to make.
// If something is in the way, sweep it again from lift higher, which is as far as the capsule is
// below its rest height above the ground the pogo stands on. If that gets further, lift the body
// there. At its rest height the capsule passes over anything no taller than StepHeight, which is
// what the pogo would have done given time, and no more: a step that should block still does.
// The body keeps its velocity, and the pogo, finding it at rest, neither pushes nor pulls it.
void
DynamicCharacterMover::StepUp(const float lift, const b3Vec3 move) {
   if (lift < s_StepTolerance || b3LengthSquared(move) < s_StepTolerance * s_StepTolerance) {
      return;
   }
   const b3Pos position = b3Body_GetPosition(m_Body);
   const float fraction = b3World_CastMover(m_World, position, &m_Capsule, move, m_QueryFilter, IsNotCharacter, &m_Body);
   if (fraction >= 1.0f) {
      return;
   }
   const b3Vec3 up = {0.0f, lift, 0.0f};
   const b3Vec3 raise = b3MulSV(b3World_CastMover(m_World, position, &m_Capsule, up, m_QueryFilter, IsNotCharacter, &m_Body), up);
   const b3Pos raised = b3OffsetPos(position, raise);
   const float raisedFraction = b3World_CastMover(m_World, raised, &m_Capsule, move, m_QueryFilter, IsNotCharacter, &m_Body);
   if ((raisedFraction - fraction) * b3Length(move) <= s_StepTolerance) {
      return;
   }

   // Lift only as far as this step needs, so that the pogo still eases the character up the rest
   // of the way and its height climbs smoothly rather than in jumps. Lowering the capsule from the
   // end of the raised move onto what it climbs gives the height the move needs at its end. That
   // is also the most it needs anywhere along the move: the closer the capsule's centre comes to a
   // step's edge, the higher the curve of its lower hemisphere must be to clear it.
   const b3Pos raisedEnd = b3OffsetPos(raised, b3MulSV(raisedFraction, move));
   const float lowered = b3World_CastMover(m_World, raisedEnd, &m_Capsule, b3Neg(raise), m_QueryFilter, IsNotCharacter, &m_Body);
   const float needed = std::min((1.0f - lowered) * raise.y + s_StepClearance, raise.y);
   b3Body_SetTransform(m_Body, b3OffsetPos(position, {0.0f, needed, 0.0f}), b3Quat_identity);
}


void
DynamicCharacterMover::CreateMoverJoint(const b3BodyId anchor, const float maxForce) {
   b3MoverJointDef def = b3DefaultMoverJointDef();
   def.base.bodyIdA = anchor;
   def.base.bodyIdB = m_Body;
   // Joined bodies do not collide by default; the character must still stand on its platform.
   def.base.collideConnected = true;
   def.linearVelocity = m_Velocity;
   def.maxForce = maxForce;
   m_MoverJoint = b3CreateMoverJoint(m_World, &def);
}


void
DynamicCharacterMover::DestroyPogo() {
   if (b3Joint_IsValid(m_PogoJoint)) {
      b3DestroyJoint(m_PogoJoint, false);
   }
   m_PogoJoint = b3_nullJointId;
   m_PogoSurface = b3_nullBodyId;
   m_PogoImpulse = 0.0f;
   m_PogoSpeed = 0.0f;
}


void
DynamicCharacterMover::UpdatePogo(const CharacterController& controller, const float restLength) {
   const float gravity = b3Length(b3World_GetGravity(m_World));
   const float weight = controller.GravityScale * gravity * b3Body_GetMass(m_Body);
   // While jumping, the pogo may still cushion a landing, but not pull the character down.
   const float maxTension = m_IsJumping ? 0.0f : s_PogoTensionScale * weight;
   const float maxCompression = s_PogoCompressionScale * weight;
   // The pogo's ends: the hit point on the ground body, and the ray's origin on the character.
   const b3Vec3 groundPoint = b3Body_GetLocalPoint(m_Ground.body, m_Ground.point);
   const b3Vec3 characterPoint = b3Add(m_Capsule.center1, m_Ground.offset);

   const bool isPogoValid = b3Joint_IsValid(m_PogoJoint);
   if (isPogoValid && B3_ID_EQUALS(m_Ground.body, m_PogoSurface)) {
      // Still on the same body: move the joint's ends rather than recreating it.
      b3Joint_SetLocalFrameA(m_PogoJoint, {.p = groundPoint, .q = b3Quat_identity});
      b3Joint_SetLocalFrameB(m_PogoJoint, {.p = characterPoint, .q = b3Quat_identity});
      b3PogoJoint_SetNormal(m_PogoJoint, m_Ground.normal);
      b3PogoJoint_SetRestLength(m_PogoJoint, restLength);
      b3PogoJoint_SetMaxTensionForce(m_PogoJoint, maxTension);
      b3PogoJoint_SetMaxCompressionForce(m_PogoJoint, maxCompression);
      b3PogoJoint_SetSpringHertz(m_PogoJoint, controller.SpringFrequency);
      b3PogoJoint_SetSpringDampingRatio(m_PogoJoint, controller.SpringDampingRatio);
      return;
   }

   // A new ground body. The old joint's spring state is carried over (warm starting), so that
   // stepping from one body onto another does not jolt the spring.
   if (isPogoValid) {
      m_PogoImpulse = b3PogoJoint_GetImpulse(m_PogoJoint);
      m_PogoSpeed = b3PogoJoint_GetCurrentSpeed(m_PogoJoint);
      b3DestroyJoint(m_PogoJoint, false);
   }
   m_PogoSurface = m_Ground.body;

   b3PogoJointDef def = b3DefaultPogoJointDef();
   def.base.bodyIdA = m_PogoSurface;
   def.base.bodyIdB = m_Body;
   def.base.localFrameA.p = groundPoint;
   def.base.localFrameB.p = characterPoint;
   def.base.collideConnected = true;
   def.normal = m_Ground.normal;
   def.restLength = restLength;
   def.hertz = controller.SpringFrequency;
   def.dampingRatio = controller.SpringDampingRatio;
   def.maxTensionForce = maxTension;
   def.maxCompressionForce = maxCompression;
   def.impulse = m_PogoImpulse;
   def.velocity = m_PogoSpeed;
   m_PogoJoint = b3CreatePogoJoint(m_World, &def);
}

}
