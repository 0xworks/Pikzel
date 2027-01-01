#pragma once

#include <array>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

// A ragdoll's definition: which of a skeleton's joints get a rigid body, the shape of each body,
// and the joint limits holding each body to its parent's. It is authored once per skeleton, in a
// ragdoll file (see PikzelAssetPipeline/RagdollFile.h), and compiled into a RagdollAsset.
//
// It lives in Physics, as plain data, because everything in it is a physics concept: shapes,
// densities, swing and twist limits, friction. But physics knows nothing of skeletons (and must
// not: it would tie the physics world to the animation system and the asset manager), so a
// definition refers to joints by name, as a bone mask does (see Animation/BoneMask.h), and
// places everything in the joint's own space. Turning names into joint indices, and joint
// space into world space from the current pose, is the RagdollSystem's job (Scene), which is
// also where a definition is checked against its skeleton: that a bone's joint exists, and that
// its parent bone's joint is one of its ancestors. A definition is not tied to one skeleton:
// like a bone mask, it suits any skeleton with joints of those names.
//
// Only some joints get bodies, around a dozen for a humanoid. A bone's parent is the nearest
// ancestor joint that has a body, not necessarily the joint's own parent: the joints in between
// ride rigidly with the bone below them.
namespace Pikzel {

enum class RagdollShapeType : uint8_t {
   Capsule,
   Sphere,
   Box,
};

// A bone's collision shape, in its joint's frame: the joint's position and rotation in the bind
// pose, but not its scale, so that sizes are in metres (before any scale on the character).
// Every shape has a center; the other fields apply to some shapes only, and are kept for the
// others, so that switching the type in the editor and back loses nothing.
struct RagdollShape {
   RagdollShapeType type = RagdollShapeType::Capsule;
   std::array<float, 3> center = {0.0f, 0.0f, 0.0f};
   // Capsule: the direction of its segment, a unit vector. The segment runs halfLength either
   // side of center, and the capsule is radius around it, so it is 2 * (halfLength + radius)
   // long in all.
   std::array<float, 3> axis = {0.0f, 1.0f, 0.0f};
   // Capsule and sphere.
   float radius = 0.1f;
   // Capsule.
   float halfLength = 0.1f;
   // Box: half its size along each of its own axes, and its rotation (a unit quaternion, x, y,
   // z, w) from the joint's space.
   std::array<float, 3> halfExtents = {0.1f, 0.1f, 0.1f};
   std::array<float, 4> rotation = {0.0f, 0.0f, 0.0f, 1.0f};
   // kg per cubic metre: the mass is the shape's volume times this, as for a Collider. A body
   // of water is 1000. Human bodies are close to it, but a shape is often fatter than the part it
   // stands for, or overlaps its neighbours, and then needs less to weigh the same (see
   // FitRagdoll).
   float density = 1000.0f;

   bool operator==(const RagdollShape&) const = default;
};

// The volume of a bone's shape, in cubic metres. Times its density, it is the bone's mass.
float GetVolume(const RagdollShape& shape);

enum class RagdollJointType : uint8_t {
   // Swings within a cone about axis, and twists about it within a range: hips, spine,
   // shoulders, neck. Box3D's spherical joint.
   Ball,
   // Turns about axis within a range: knees and elbows. Box3D's revolute joint.
   Hinge,
};

// How a bone is held to its parent bone. The joint sits at the bone's joint, with its axis in the
// bone's joint frame (see RagdollShape). Angles are in radians, measured from the skeleton's bind
// pose: the parent's side of the joint is the same frame carried into the parent bone's space in
// the bind pose, so a ragdoll in its bind pose has every joint at zero twist and angle, and at zero
// swing unless coneAxis moves the cone. Ranges are Box3D's own (see CheckRagdollDefinition).
struct RagdollJoint {
   RagdollJointType type = RagdollJointType::Ball;
   // A unit vector: the ball's twist axis, or the hinge's axle. It turns with the bone.
   std::array<float, 3> axis = {0.0f, 1.0f, 0.0f};
   // Ball: how far the axis may swing from the center of the cone, in any direction, from 0 to
   // pi / 2, and how far the bone may twist about it either way.
   float coneAngle = 0.5f;
   // Ball: the center of the cone, a unit vector in the bone's joint frame as it is in the bind
   // pose, but fixed to the parent: the parent's side of the joint is the bone's frame turned by
   // the shortest rotation from axis to coneAxis, then carried into the parent's space in the bind
   // pose. Box3D's cone is at most pi / 2 wide, which is less than a shoulder or hip swings from
   // the limb's bind direction, so aiming the cone between the limb's extremes, rather than at
   // its bind direction, lets one cone cover the range. None for a cone centered on axis, where
   // it is in the bind pose. The angle between axis and coneAxis must be within coneAngle, so the
   // bind pose is inside the cone.
   std::optional<std::array<float, 3>> coneAxis;
   float lowerTwistAngle = -0.3f;
   float upperTwistAngle = 0.3f;
   // Hinge: the range of its angle, turning right-handed about the axis.
   float lowerAngle = 0.0f;
   float upperAngle = 2.0f;

   bool operator==(const RagdollJoint&) const = default;
};

struct RagdollBone {
   // The skeleton joint that the bone's body moves.
   std::string joint;
   // The bone this one hangs from, by its joint's name: a bone declared earlier in the
   // definition. Empty for the root bone, the first, which has no joint.
   std::string parent;
   RagdollShape shape;
   // Unused for the root bone.
   RagdollJoint constraint;
   // The rotation the bone relaxes towards, relative to its parent, as a change from the bind
   // pose: a unit quaternion (x, y, z, w) in the bone's joint frame, applied after the bind pose's
   // rotation of the bone relative to its parent. Identity is the bind pose. A weak spring at each
   // joint pulls the bone towards it while the ragdoll is limp, standing in for muscles at rest
   // (see relaxedHertz). Unused for the root bone.
   std::array<float, 4> relaxedRotation = {0.0f, 0.0f, 0.0f, 1.0f};
   // How strong the bone's muscles are, as a share of the definition's muscleHertz: 0.5 is half the
   // frequency, a quarter as stiff. Lower for a loose neck or arms, higher for a stiff spine. Unused
   // for the root bone.
   float muscleStrength = 1.0f;
   // Whether the bone collides with the ragdoll's other bones, apart from those it is joined to: for
   // a forearm or a hand, which reaches the trunk whatever the joint limits. Off, it passes through
   // them. The bones' shapes should then not overlap in the poses the ragdoll starts from, or they
   // are pushed apart.
   bool isSelfColliding = false;

   bool operator==(const RagdollBone&) const = default;
};

struct RagdollDefinition {
   // Parents before their children, so that walking the bones in order meets every bone after
   // its parent, and the first bone is the root.
   std::vector<RagdollBone> bones;
   // The torque, in newton metres, that every joint resists turning with. A little keeps a limp
   // ragdoll from flopping like a sack of loose limbs, but the relaxed spring cannot move a joint
   // until it pulls harder than this, and a forearm weighs so little that even 5 N m holds it
   // still: the relaxed spring's damping is the better way to slow a joint.
   float jointFriction = 5.0f;
   // The spring pulling each bone towards its relaxed rotation while the character is limp: its
   // frequency, in hertz, and its damping ratio (1 for critical damping). A frequency of 0 turns
   // the spring off. As for the muscles below, the frequency is that of the bone and everything
   // hanging from it. Keep it under 1 Hz or so: gravity should win, and the body not be held up
   // (see "Weight and tension" in docs/Physics.md).
   float relaxedHertz = 0.0f;
   float relaxedDampingRatio = 1.0f;
   // Soft limits: within softLimitAngle of a limit, a joint's friction rises from jointFriction to
   // limitFriction at the limit (newton metres), so the joint slows as it nears the limit, as
   // ligaments do, rather than stopping dead at it. Only a joint closing on its limit is slowed,
   // not one leaving it or at rest. A softLimitAngle of 0 turns them off, leaving
   // only Box3D's hard limits.
   float limitFriction = 0.0f;
   float softLimitAngle = 0.0f;
   // The muscles: a spring at each joint that pulls its bone towards the animated pose, while the
   // character is powered or bracing in a fall (see "The three modes" in docs/Physics.md). These are
   // its frequency at full strength, in hertz, and its damping ratio. The frequency is that of the bone and everything hanging from it, swinging
   // about its joint: the RagdollSystem raises each joint's spring for the load it carries (see
   // FindMuscleLoadFactors), so a spine holding up the arms and head and a hand holding nothing
   // follow alike. Higher follows the animation more closely, and shrugs off hits more.
   float muscleHertz = 30.0f;
   float muscleDampingRatio = 1.0f;

   bool operator==(const RagdollDefinition&) const = default;
};

// Box3D's limits on joint angles. A cone wider than pi / 2 is not supported by its spherical
// joint, and twist and hinge angles are clamped to just short of a half turn either way.
inline constexpr float MaxRagdollConeAngle = std::numbers::pi_v<float> / 2.0f;
inline constexpr float MaxRagdollJointAngle = 0.99f * std::numbers::pi_v<float>;

// Throws std::invalid_argument, naming the bone, if the definition is not one that the physics
// world can build: two bones for one joint, a parent not declared before its child (which also
// rules out cycles), more than one root, an axis or rotation that is not of unit length, a size or
// density that is not positive, a negative friction, spring setting, muscle strength or soft
// limit angle, a limit outside Box3D's ranges or with its lower end above its upper, or a cone that leaves the bind
// pose outside it. It cannot check the joints
// against a skeleton, which it does not know (see above).
void CheckRagdollDefinition(const RagdollDefinition& definition);

}
