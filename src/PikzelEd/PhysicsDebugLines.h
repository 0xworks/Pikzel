#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "Pikzel/Scene/Entity.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace Pikzel {

class PhysicsWorld;
class RagdollSystem;
class Scene;
struct RagdollDefinition;

// Adds a wireframe of every collider in the scene to lines, for the viewport's physics view: each
// Collider's shape at its entity's world transform, colored by the kind of body it makes (static,
// kinematic or dynamic), each CharacterController's capsule, and each joint's pivot, axis and
// limits. While the scene plays, each character's ground spring too, and the joints as the
// simulation has them, from physics (see PhysicsWorld::InspectGroundProbe and InspectJoint).
//
// The shapes are drawn from the components, sized as PhysicsWorld sizes them, rather than from the
// physics world's bodies. That way they show while the scene is being edited, when there is no
// physics world, and change as a collider's fields are dragged.
void AddPhysicsLines(const Scene& scene, const PhysicsWorld& physics, std::vector<DebugLine>& lines);


// A ragdoll being edited (see RagdollEditorPanel), drawn in place of its compiled asset so that
// changes show before they are applied: on every character whose Ragdoll uses the asset, and on
// character, the one being previewed on, whether or not it has a Ragdoll.
struct RagdollPreview {
   AssetId ragdoll;
   const RagdollDefinition* definition = nullptr;
   Entity character;
   // The bone selected in the editor, drawn highlighted. None for no selection.
   std::optional<uint32_t> selectedBone;
};

// Adds a wireframe of each character's ragdoll to lines: every bone's shape, in its joint's frame
// as the character is posed, and every joint's limits, drawn from the parent bone's side as
// PhysicsWorld builds them (see "Ragdolls" in PhysicsWorld.h). The pose is the skeleton's
// (SkeletonPose::ModelPose, or the rest pose before there is one), so while the ragdoll simulates
// the shapes follow its bodies, through the pose the RagdollSystem writes back. preview, if not
// null, replaces one asset's definition (see RagdollPreview). Characters whose ragdoll does not
// suit their skeleton are left out (the RagdollSystem reports them).
void AddRagdollLines(const Scene& scene, RagdollSystem& ragdolls, const RagdollPreview* preview, std::vector<DebugLine>& lines);

}
