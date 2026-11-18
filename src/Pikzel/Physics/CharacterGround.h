#pragma once

#include <box3d/id.h>
#include <box3d/math_functions.h>
#include <box3d/types.h>

// Finding the ground under a character: the ray its spring stands on, shared by both character
// movers (KinematicCharacterMover.h and DynamicCharacterMover.h). Internal to src/Pikzel/Physics.
//
// The spring hangs from the centre of the capsule's lower hemisphere, along a ray cast straight
// down. One ray is not always enough. With the character's centre just past the edge of a ledge,
// or balanced on a rail thinner than the capsule, the ray misses, though the capsule is mostly
// over solid ground; the character would drop until its rounded bottom caught the edge, and then
// slide off it. Near the foot of a slope too steep to stand on, the ray hits the slope, though
// level ground is a few centimetres away.
//
// So when the central ray finds nothing walkable, eight more are cast from a ring at the capsule's
// radius around it: a skirt. Of the walkable hits, the one needing the least spring movement (the
// one nearest the rest length) is used, so the character stays as level as it can. With none, the
// central hit, if any, is kept, and the character slides off the steep ground it found. The ring
// is turned to face the way the character is heading, so that of two equally good hits the one in
// front wins.
//
// The skirt is Box3D's idea, from the dynamic mover in its samples. Its cost is the visual one of
// a character standing with up to its radius hanging over an edge, and hovering that much
// further when walking off one before it falls.
namespace Pikzel {

// What the ground ray, or the skirt ray chosen, found.
struct CharacterGround {
   // Where the ray that found it starts, in world space, and how far that is from the central
   // ray's start: zero unless a skirt ray was chosen.
   b3Pos origin = {};
   b3Vec3 offset = {0.0f, 0.0f, 0.0f};
   // Whether it hit anything, and if so where, the surface's normal there, the body it belongs
   // to, and how far along the ray's reach (0 to 1).
   bool isHit = false;
   b3Pos point = {};
   b3Vec3 normal = {0.0f, 1.0f, 0.0f};
   b3BodyId body = b3_nullBodyId;
   float fraction = 1.0f;
   // Whether what it hit is gentle enough to stand on.
   bool isWalkable = false;
};

// The ground spring's ray as it was last cast, kept for tools to show (see
// PhysicsWorld::InspectGroundProbe).
struct GroundProbe {
   // Where the ray starts, in world space: the centre of the capsule's lower hemisphere, or a
   // point on the skirt around it.
   b3Pos origin;
   // How far down the ray reaches, and how far down the ground is at the spring's rest length:
   // where the feet are when the spring is neither squashed nor stretched.
   float reach = 0.0f;
   float restLength = 0.0f;
   // Whether the ray hit anything, how far along its reach (0 to 1), the surface's normal there
   // (up if it hit nothing), and whether what it hit is walkable (not steeper than MaxSlopeAngle).
   bool isHit = false;
   float fraction = 1.0f;
   b3Vec3 normal = {0.0f, 1.0f, 0.0f};
   bool isWalkable = false;
};

// Casts the ground ray down from origin, reach metres long, and the skirt around it at radius if
// the ray finds no walkable ground (see above). restLength is the spring's, for choosing between
// skirt hits. heading is the way the character is going, along the ground; if it has no length,
// the ring is not turned. Ground is walkable if its normal's Y is at least minGroundNormalY (the
// cosine of the steepest slope). The rays hit what filter lets them (the character's collision
// layer, see CollisionFilters.h), which never includes sensors. The ignored body's shapes are
// passed through: a dynamic character's own capsule, which the rays start inside.
CharacterGround FindCharacterGround(b3WorldId world, b3Pos origin, float reach, float restLength, float radius, b3Vec3 heading, float minGroundNormalY, b3QueryFilter filter, b3BodyId ignored = b3_nullBodyId);

}
