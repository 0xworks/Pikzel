#pragma once

#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Scene/Components/Transform.h"

#include <rtm/types.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Pikzel {

class CollisionMeshSystem;
class PhysicsWorld;
class RagdollSystem;
class Scene;
class Skeleton;
struct RagdollDefinition;

// Adds a wireframe of every collider in the scene to lines, for the viewport's physics view: each
// Collider's shape at its entity's world transform, colored by the kind of body it makes (static,
// kinematic or dynamic), each CharacterController's capsule, and each joint's pivot, axis and
// limits. While the scene plays, each character's ground spring too, and the joints as the
// simulation has them, from physics (see PhysicsWorld::InspectGroundProbe and InspectJoint).
//
// The shapes are drawn from the components, sized as PhysicsWorld sizes them, rather than from the
// physics world's bodies. That way they show while the scene is being edited, when there is no
// physics world, and change as a collider's fields are dragged. Convex hulls and meshes are drawn
// from meshes, once loaded. A mesh with a great many triangles is drawn as the box around it.
void AddPhysicsLines(const Scene& scene, const PhysicsWorld& physics, CollisionMeshSystem& meshes, std::vector<DebugLine>& lines);


// A ragdoll placed on a posed skeleton: each bone's frame in the world, as the RagdollSystem places
// the bone's body (its joint's position and rotation, carried through the skeleton's world
// transform, leaving out scale), for drawing the ragdoll and for tools that work on its bones.
struct PlacedRagdoll {
   // By bone, in the definition's order. Their Scale is 1.
   std::vector<Transform> bones;
   // Each bone's rotation relative to its parent bone in the skeleton's rest pose (see
   // RagdollBinding::bindRotations).
   std::vector<rtm::quatf> bindRotations;
   // The largest axis of the skeleton's world scale, which shapes are sized by.
   float scale = 1.0f;
};

// Places definition on skeleton, posed in model space by modelPose (one entry per joint) and in
// the world by skeletonWorld. Nothing if the ragdoll does not suit the skeleton (BindRagdoll), or
// has no bones.
std::optional<PlacedRagdoll> PlaceRagdoll(const RagdollDefinition& definition, const Skeleton& skeleton, std::span<const rtm::vqvf> modelPose, const Transform& skeletonWorld);

// Adds a wireframe of a placed ragdoll to lines: every bone's shape, in its joint's frame, and every
// joint's limits, drawn from the parent bone's side as PhysicsWorld builds them (see "Ragdolls" in
// PhysicsWorld.h). The selected bone, if any, is drawn highlighted.
void AddRagdollLines(const RagdollDefinition& definition, const PlacedRagdoll& placed, std::optional<uint32_t> selectedBone, std::vector<DebugLine>& lines);

// Adds a wireframe of each character's compiled ragdoll to lines, as above. The pose is the
// skeleton's (SkeletonPose::ModelPose, or the rest pose before there is one), so while the ragdoll
// simulates the shapes follow its bodies, through the pose the RagdollSystem writes back.
// Characters whose ragdoll does not suit their skeleton are left out (the RagdollSystem reports
// them). A ragdoll being edited is drawn by its editor's own preview, not here: the scene shows
// only applied assets.
void AddRagdollLines(const Scene& scene, RagdollSystem& ragdolls, std::vector<DebugLine>& lines);

}
