#pragma once

#include "Pikzel/Physics/KinematicCharacterMover.h"
#include "Pikzel/Physics/PhysicsComponents.h"

#include <box3d/id.h>
#include <box3d/math_functions.h>
#include <box3d/types.h>

#include <optional>

// A character that is a rigid body in the simulation: the algorithm behind CharacterController
// with CharacterMovement::Dynamic. Internal to src/Pikzel/Physics (it works on Box3D types);
// PhysicsWorld steps it once per fixed step, before Box3D's.
//
// The kinematic mover (KinematicCharacterMover.h) moves a capsule that is not in the simulation, so the
// simulation cannot touch it. This one makes the capsule a dynamic body, so it collides with,
// pushes and is pushed by everything else, and lets two joints steer it:
//
//  - A mover joint, between the body and an anchor (a static body of its own, or the moving
//    platform it stands on), drives the body's velocity towards a target, using no more than a
//    given force. That limit is what makes the character physical: a heavy ball rolling into it
//    takes more force than the joint has, and knocks it aside; a crate the joint can push, it
//    pushes.
//  - A pogo joint holds the capsule above the ground, along a ray cast down from its lower
//    hemisphere, as the kinematic mover's spring does. It is a velocity constraint whose target
//    speed comes from a spring: the body is held up rigidly against gravity (so it does not sag
//    into the ground as a plain spring would), and eases to its rest height. Its force is
//    limited too, so a character standing on a seesaw pushes its end down with its weight.
//
// The capsule's rotation is locked (b3MotionLocks), so it stays upright whatever hits it. The
// entity faces whichever way gameplay turns it; only its position is simulated.
//
// Each step:
//
//  1. Cast the pogo ray. While grounded it reaches StepHeight further than the rest height, so
//     the character steps down onto lower ground rather than launching off it. If the ray misses,
//     or hits ground too steep to stand on, eight more rays are cast in a ring ("skirt") around the
//     capsule's edge, and the walkable hit needing the least spring movement is used: that lets
//     the character stand on a ledge with its centre over the edge, or on a thin rail (see
//     CharacterGround.h, shared with the kinematic mover).
//  2. Decide whether the character is on the ground, and whether that ground is walkable.
//  3. Pick the mover joint's anchor: the body under the ray if it is kinematic (a moving
//     platform), so that the target velocity is relative to the platform and the character rides
//     it; otherwise the character's own static anchor.
//  4. Work out the target velocity with the Quake movement model (see Step), and the force the
//     joint may use to reach it: less in the air, and fading out while sliding on steep ground.
//  5. Create or update the pogo joint to hold the capsule above the ground the ray found. Box3D's
//     pogo joint is attached to the ground body at the hit point, so it is recreated when the
//     ground body changes, carrying its spring's state over to keep it smooth.
//
// This follows the dynamic mover in Box3D's samples (samples/dynamic_mover.cpp), which in turn
// follows Tom Waterson's GDC talk on physics-driven characters. The changes are: the target speed
// comes from gameplay (the Transform's move) rather than raw input, moving platforms are any
// kinematic body rather than one marked with a material, and the capsule's origin is the
// character's feet.
namespace Pikzel {

class DynamicCharacterMover {
public:
   // Creates the character's body and anchor in world, with its feet at position. The capsule is
   // made from shapeDef, which says its user data (how queries find the entity), collision filter
   // and events; the mover sets its density and material. The ground rays hit what queryFilter
   // lets them (see CollisionFilters.h).
   void Create(b3WorldId world, const CharacterController& controller, b3Pos position, b3ShapeDef shapeDef, b3QueryFilter queryFilter);

   // Destroys the body and anchor, and the joints with them. Not needed if the world itself is
   // being destroyed, which takes everything in it along.
   void Destroy();

   b3BodyId GetBodyId() const {
      return m_Body;
   }

   // Puts the character's feet at position, at rest, as when it is dragged in an editor.
   void Teleport(b3Pos position);

   // Sets the body's upward speed, in metres per second, as for a jump. A positive speed launches
   // the character: the pogo stops holding it to the ground until it comes back down. The speed
   // is relative to the ground, so a character jumping off a rising platform gets the platform's
   // speed as well.
   void SetVerticalSpeed(float speed);

   // Stops the pogo pulling the character back to the ground until it lands, so that an upward
   // push (an explosion, a launch pad) carries it into the air. Otherwise the pogo holds the
   // character down, with up to many times its weight (s_PogoTensionScale in the .cpp).
   void Launch();

   // Advances the mover by one fixed step (see above), towards desiredVelocity: the horizontal
   // velocity gameplay asks for, in metres per second, relative to the ground. Call it before
   // each b3World_Step.
   void Step(const CharacterController& controller, b3Vec3 desiredVelocity, float timeStep);

   // The body's velocity less that of the ground under it, where the pogo stands on it: how fast
   // the character is moving over the ground, not counting a platform carrying it. In the air,
   // the body's velocity.
   b3Vec3 GetGroundVelocity() const;

   // Whether the character stood on walkable ground at the last step, and is not jumping.
   bool IsGrounded() const {
      return m_IsOnGround && m_IsWalkable;
   }

   // The ray the pogo used at the last step, for tools to show. None before the first step.
   const std::optional<GroundProbe>& GetProbe() const {
      return m_Probe;
   }

private:
   void CreateMoverJoint(b3BodyId anchor, float maxForce);
   void DestroyPogo();
   void UpdatePogo(const CharacterController& controller, float restLength);
   // Lifts the body by up to lift if that lets it make move, this step's horizontal move, where
   // its capsule would otherwise be stopped (a stair's riser).
   void StepUp(float lift, b3Vec3 move);

   b3WorldId m_World = b3_nullWorldId;
   b3QueryFilter m_QueryFilter = {};
   // The static body the mover joint holds to when the character is not on a moving platform.
   b3BodyId m_Anchor = b3_nullBodyId;
   b3BodyId m_Body = b3_nullBodyId;
   b3JointId m_MoverJoint = b3_nullJointId;
   b3JointId m_PogoJoint = b3_nullJointId;
   // The body the pogo joint is attached to.
   b3BodyId m_PogoSurface = b3_nullBodyId;
   // The capsule, relative to the feet, as it was built.
   b3Capsule m_Capsule = {};

   // What the pogo stands on, as of the last step.
   CharacterGround m_Ground;
   // The target velocity given to the mover joint at the last step, relative to its anchor.
   b3Vec3 m_Velocity = {0.0f, 0.0f, 0.0f};
   // How long the character has been on ground too steep to stand on, up to s_SlideDuration: the
   // mover's force fades out over that time, so the character slides off.
   float m_TimeSliding = 0.0f;
   // On ground: the pogo ray hit something and the character is not jumping. Walkable: what it
   // hit is not too steep.
   bool m_IsOnGround = false;
   bool m_IsWalkable = false;
   // Jumping, or launched: the pogo may push the character up but not pull it down, until it
   // comes back towards the ground. Counts the steps since, so that the ray, which still reaches
   // the ground for a step or two after a jump, does not end the jump at once.
   bool m_IsJumping = false;
   int m_JumpSteps = 0;
   // The pogo joint's spring state, carried across the joint being recreated.
   float m_PogoImpulse = 0.0f;
   float m_PogoSpeed = 0.0f;

   std::optional<GroundProbe> m_Probe;
};

}
