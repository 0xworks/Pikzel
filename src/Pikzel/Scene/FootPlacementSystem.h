#pragma once

#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/Components/Transform.h"

#include <rtm/types.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Pikzel {

class AnimationSystem;
class JobPool;
class PhysicsWorld;
class RagdollSystem;
class Scene;
struct FootPlacement;
struct SkeletonAsset;
struct SkeletonPose;

// What one foot's ray found in the last update, in world space, for tools that draw it.
struct FootPlacementRay {
   rtm::vector4f origin;
   rtm::vector4f end;
   // Where the ray hit the ground, and the ground's normal there, if it did.
   std::optional<rtm::vector4f> hit;
   rtm::vector4f normal;
};

// One girdle, for fitting the body to the ground (FitBodyPlane): where its root is across the
// character, on the character's X and Z axes, and how far it should move along the character's
// up to keep its lowest foot within reach.
struct GirdleSample {
   float x = 0.0f;
   float z = 0.0f;
   float offset = 0.0f;
};

// The plane the body is fitted to: offset + slopeX·(x − centre x) + slopeZ·(z − centre z), where
// the centre is the girdles' mean position. So offset is how far the body moves at the middle of
// its girdles, and the slopes how much it rises per metre along the character's X and Z.
struct BodyPlane {
   float offset = 0.0f;
   float slopeX = 0.0f;
   float slopeZ = 0.0f;
};

// Fits a plane to the girdles' offsets by least squares (see "The body" in FootPlacementSystem).
// One girdle gives a level plane at its offset; two give the line through both, level across
// it; three or more the plane nearest them all. No girdles give a level plane at 0.
BodyPlane FitBodyPlane(std::span<const GirdleSample> girdles);

// Plants characters' feet on the ground (see FootPlacement): a post-process applied to the pose
// once animation, physics and ragdolls have had their say, so that it sees where the character
// really is, after its CharacterController has walked it up a step, and so that its rays see the
// world as simulated this frame. It runs as a step of World::Update (see World.h).
//
// Everything is measured along the character's up, its local Y axis in world space, rather than
// the world's: the animation's flat ground is the plane through the character's origin
// perpendicular to it. An upright character behaves exactly as if it were world up; one turned
// onto a wall or a ceiling (by gameplay, or a character controller that walks on them) places its
// feet on that wall.
//
// The algorithm, for each character, in world space:
//
//  1. Under each foot, as the animation posed it, cast a ray along −up. The ground's height above
//     the character's feet (its origin) is how far that foot should move: the animation was
//     authored on flat ground through the origin, so an ankle 8 cm above the origin in the clip
//     belongs 8 cm above the ground under it. On a slope the sole tilts with the ground, and an
//     ankle h above the sole is h / cos(slope) above the ground straight below it.
//  2. Move the body (see below) so that the legs reaching down can reach: legs cannot stretch, so
//     without this a foot over lower ground hangs in the air.
//  3. Solve each leg by IK to put its foot where step 1 says, keeping the knee bending the way the
//     animation bent it, and turn the foot by the ground's tilt, so that it lies flat on it (up to
//     MaxFootAngle). A leg with a toe joint then has its toes kept out of higher ground (see Toes).
//
// The body
// --------
// Legs that share a root joint are a girdle: a biped has one, the pelvis; a quadruped two, the
// pelvis and the chest. Each girdle wants to be lowered by its lowest foot's offset, as a biped's
// pelvis is. With one girdle that is all there is. With two, a quadruped standing across a slope
// or a step wants its front lower or higher than its back: the body should pitch, not just
// move.
//
// So the girdles' wishes are fitted with a plane, offset = a + b·x + c·z, over where each girdle
// is across the character (FitBodyPlane). Least squares, with x and z measured from the girdles'
// mean position, splits into a = the mean of the offsets, and a 2×2 system for the slopes:
//
//    | Σxx  Σxz | |b|   |Σx·offset|
//    | Σxz  Σzz | |c| = |Σz·offset|
//
// With one girdle, or two (whose positions lie on a line, so the matrix is singular), the system
// has no unique answer. A tiny amount added to the diagonal (ridge regression) gives the answer
// with the least slope: none for one girdle, and for two the slope along the line between them
// and none across it. Three or more (a hexapod's) give the plane nearest them all.
//
// The body joint (the lowest joint above every girdle; for most rigs the pelvis, which the spine
// and chest hang from) and everything below it is then moved by a along up, and turned by the
// plane's slope (atan b about Z, atan c about X, each at most MaxBodyTilt) about the girdles'
// middle. A girdle at distance d along a slope s then moves by about d·sin(atan s) ≈ d·s: near
// enough, as the legs' IK takes up the difference. The offset is clamped to MaxBodyDrop and
// MaxBodyRaise; the tilt is not limited by MaxBodyRaise, as a girdle tilted up still has its own
// feet to reach, which are higher still.
//
// For a biped (one girdle) this is exactly the old rule: the pelvis lowered by the lower foot,
// never turned.
//
// Legs of more than two bones
// ---------------------------
// Two-bone IK suits a leg of two bones: its answer is exact and costs no iterations. A
// digitigrade leg (a dog's or a horse's: thigh, shin and a long foot bone standing on the toes)
// has three, and an insect's more. These are solved by FABRIK (see IK/Fabrik.h), starting from
// the animated pose. The correction is small (a few centimetres, usually), and FABRIK moves each
// joint only as far as it must and keeps the pose's twist, so the leg keeps the shape the
// animator gave it. CCD would curl the leg at its foot end first, and damped least squares costs a
// Jacobian per iteration for the same result; both earn their keep with joint limits, which a
// leg that starts from a good animated pose and moves a little does not need.
//
// The offsets, normals, body offset and tilt are smoothed over time (exponentially, at
// BodySpeed and FootSpeed), so a foot passing over the edge of a step eases up rather than
// snapping, and blended by the component's Weight and, for a character with a ragdoll, by how
// much of its legs is not the ragdoll's.
//
// Ragdolls
// --------
// Foot placement must not move a leg that physics has already placed. So it fades out for a
// ragdoll, and fades back in as the ragdoll blends out. It asks RagdollSystem::GetJointWeight about
// each foot:
//
// - A limp ragdoll has every joint, so placement always gives way to it.
// - A powered ragdoll has only the bones in its mask. With an upper-body mask, the legs still
// belong to the animation, so a character that reels from a hit keeps its feet on the ground, and
// gameplay can make it step while it reels. The upper body hangs from the pelvis, so it follows
// wherever placement moves that.
// - If even one leg is simulated, placement gives way for the whole character, because it moves the
// body that both legs hang from.
//
// Toes
// ----
// One ray under the ankle knows nothing of what is under the toes. A foot that stops just short
// of a step stands on the floor with its toes inside the step; on the clips' way past one, a toe
// dips into the riser for a few frames. A leg with a Toe joint casts a second ray, under the toe,
// and after the foot is placed, compares the toe's height above that ground with the height the
// animation had it above the flat. If it is lower by p, the foot is turned up about its heel (the
// point on the sole straight below the ankle, which stays on its ground) until the toe rises by p:
// with the toe at horizontal distance d and height y from the heel (y < 0, the toe being lower),
// at distance R = √(d² + y²) and angle α = atan2(y, d), turning by φ puts it at height
// R·sin(α + φ), so φ = asin((y + p) / R) − α. The turn stops at MaxFootAngle; whatever is still
// missing then lifts the whole foot. Toes over lower ground (over the edge of a drop) are left
// alone: hanging in the air is how a foot stands on an edge.
//
// The floor limit
// ---------------
// A foot is placed as far above its ground as the animation had it above the flat, so one that the
// animation has below the flat would be placed in the ground. Clips dip a little, and gameplay
// makes it worse by turning the whole skeleton: a character leaning into a sprint has the leg
// reaching ahead of it pushed down. So neither the ankle nor the toe is placed lower above its
// ground than it is in the skeleton's rest pose, which stands on the floor. A foot that would be is
// lifted by whichever of the two is lower by more, keeping its rotation, and the leg's IK bends the
// knee. It takes hold from nothing, as a foot comes down to that height, so needs no smoothing.
//
// The heights are taken along the rest pose's own up, from the skeleton's origin, and so do not
// change as the skeleton is leaned. A skeleton whose origin is not at its feet (at its hips, say)
// has its feet at rest below that origin, which limits nothing.
//
// Planted feet
// ------------
// The steps above move a foot up and down, never across the ground, so a foot slides whenever the
// character moves at another speed than its clip, turns on the spot, or blends between clips
// whose feet disagree. A leg with a PlantCurve is held still instead. The curve comes from the
// clips, blended as they are (see Animation/Curves.h), and is 1 while the animation has the foot
// down and 0 while it swings:
//
//  - When the curve rises past PlantThreshold, the foot is planted: where it is now, as shown, is
//    kept in world space. So planting it moves nothing.
//  - While planted, the foot is moved across the ground (perpendicular to up) from where the
//    animation has it to where it was planted. Its height is still the animation's and the
//    ground's, so its heel can rise before it leaves.
//  - When the curve falls past ReleaseThreshold, the foot is let go, and what is left of that move
//    is smoothed away at FootSpeed, so it swings free without a jump. The thresholds are apart so
//    that a curve hovering about one of them does not plant and release a foot in turn.
//  - If the animation takes the foot further than MaxPlantDistance from where it was planted, it is
//    let go as well, and not planted again until the curve has fallen. A leg can only stretch so
//    far, and a foot dragged and caught over and over looks worse than one that slides.
//
// The foot's tilt onto a slope does follow the curve's value, as a foot in its swing is not on the
// ground beneath it.
//
// Where the foot is held is decided by thresholds, not by the curve as a weight. A weight would drag it
// back towards the ground it left as it starts to swing, and jump wherever the curve does, as it
// does on an inertialized transition. Easing the move away does neither.
//
// The foot's rays are cast where it is held, so it stands on the ground that is there. The place is
// kept in the world, not on what is stood on: a foot on a moving platform is left behind until it
// is let go. Leave PlantCurve empty for a character that rides one.
//
// Gameplay targets
// ----------------
// Gameplay may plant a foot itself (FootPlacementLeg::TargetPosition and TargetRotation, by
// TargetWeight), as procedural stepping does. The target is exact, in world space: the foot is
// not lifted by the ground under it, as an animated foot is, nor tilted to it; gameplay has
// already chosen where on the ground it goes. It is blended in after the foot is placed, and its
// ray is cast under the blended foot, so the ground found there (for the toe, and for the
// smoothed offset shown) is the target's. The body treats a target like any foot: its leg wants
// the body lowered by how far below the animated foot the target is, so that it can reach.
//
// Why here and not in the animation graph, which has IK nodes? A graph node solves the leg on the
// animation's flat floor, before this system lifts the foot onto the ground under it. A foot meant
// for a step 15 cm up has to be asked for on the flat (or it would be lifted twice), and on the
// flat a foot far enough ahead to be on the step can be out of reach, so the node leaves it short
// and high, and it is lifted short and high. Here the leg is solved once, against the real pose.
//
// Gameplay lowering
// -----------------
// BodyLowering moves the body joint down by that much more, and the legs' IK, aimed at where the
// animation put the feet, bends the knees to keep them there. That is how a landing or a jump's
// anticipation compresses a character whatever its legs are doing (mid-stride included), where a
// crouch pose blended in would bend legs that were already bent. It is applied even at zero
// Weight, as in the air, where the feet are simply held where the animation has them.
//
// Threading
// ---------
// Physics queries are not safe from several threads at once (see PhysicsWorld.h), and each
// character needs only a ray per leg, so Update runs in two steps: a serial gather, which
// resolves the joints, casts every character's rays and records what they hit, then a
// ParallelFor that smooths and solves each character, writing only its own FootPlacement and
// SkeletonPose. As in the animation system, each character depends on its own state alone, so
// the result is the same whatever the number of threads.
class FootPlacementSystem {
public:
   // Characters are solved on jobs, which must outlive the system.
   explicit FootPlacementSystem(JobPool& jobs);

   // Places every FootPlacement character's feet on the ground physics finds, smoothing over
   // deltaTime seconds. Skeletons are found through animation, which must have posed them this
   // frame. ragdolls says which legs physics has placed, so it must have written its poses first.
   // Returns whether any pose changed, so that sockets can follow (see
   // AnimationSystem::UpdateSockets).
   bool Update(Scene& scene, AnimationSystem& animation, const RagdollSystem& ragdolls, const PhysicsWorld& physics, float deltaTime);

   // Forgets every character's resolved joints and rays, for when the scene is replaced or the
   // simulation stops.
   void Clear();

   // Forgets the legs resolved on the given skeletons, for after they have been recompiled: a
   // joint may have another index in the new one, or be gone.
   void InvalidateAssets(std::span<const AssetId> ids);

   // The rays the character on entity cast in the last update, one per leg in the component's
   // order, then one per leg with a toe, in the same order, for tools that draw them. Empty for an
   // entity that placed no feet.
   std::vector<FootPlacementRay> Inspect(const Scene& scene, Entity entity) const;

private:
   // One leg resolved on a skeleton.
   struct ResolvedLeg {
      ResolvedIKChain chain;
      // The toe joint, if the leg names one.
      std::optional<uint16_t> toe;
      // Where the foot and the toe are in the skeleton's rest pose, in model space, for the floor
      // limit.
      rtm::vector4f restFoot;
      rtm::vector4f restToe;
      // Which of the character's girdles the leg hangs from.
      std::size_t girdle = 0;
      bool isTwoBone = true;
   };

   // A character's legs resolved on its skeleton, kept while its skeleton and legs stay the same,
   // and what its rays found in the last update.
   struct Body {
      AssetId skeleton;
      // The legs as named when resolved, to notice when they change: foot, root and toe, and bone
      // count.
      std::vector<std::string> legNames;
      std::vector<uint32_t> boneCounts;
      // Empty if the legs could not be resolved.
      std::vector<ResolvedLeg> legs;
      // Each girdle's root joint, and the joint the whole body is moved by: the lowest above
      // every girdle.
      std::vector<uint16_t> girdles;
      uint16_t bodyJoint = 0;
      // One per leg: what its ray found, as a ray for tools, and as the height the foot should
      // move by (or nothing where there was no ground) and the ground's normal there.
      std::vector<FootPlacementRay> rays;
      std::vector<std::optional<float>> offsets;
      std::vector<rtm::vector4f> normals;
      // The same for each leg's toe, for the legs that have one.
      std::vector<FootPlacementRay> toeRays;
      std::vector<std::optional<float>> toeOffsets;
      // Working space for solving, kept so that a character allocates only when its legs change.
      // Only the job solving this character touches it.
      std::vector<GirdleSample> girdleSamples;
      std::vector<rtm::vector4f> girdleCentres;
      std::vector<rtm::vqvf> animatedFeet;
      std::vector<rtm::vqvf> animatedToes;
      std::vector<rtm::vqvf> chainBefore;
      std::vector<rtm::vqvf> chainSolved;
      uint64_t lastUpdate = 0;
   };

   // One character to solve in the parallel step, gathered in the serial one.
   struct Character {
      FootPlacement* placement = nullptr;
      SkeletonPose* pose = nullptr;
      Body* body = nullptr;
      std::span<const uint16_t> parents;
      Transform skeletonWorld;
      // The character's origin and rotation, in world space. Its up is its rotation's Y axis.
      rtm::vector4f origin;
      rtm::quatf rotation;
      float weight = 0.0f;
      // How far gameplay lowers the body (FootPlacement::BodyLowering), less a ragdoll's share.
      float lowering = 0.0f;
   };

   void Resolve(Body& body, const FootPlacement& placement, const SkeletonAsset& skeletonAsset, Id id);
   static void Solve(const Character& character, float deltaTime);

   JobPool& m_Jobs;
   std::unordered_map<Id, Body> m_Bodies;
   // Characters whose joints cannot be found, each reported once.
   std::unordered_set<Id> m_Reported;
   std::vector<Character> m_Characters;
   uint64_t m_UpdateCount = 0;
};

}
