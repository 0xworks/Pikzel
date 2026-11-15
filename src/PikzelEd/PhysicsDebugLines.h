#pragma once

#include "Pikzel/Renderer/DebugLine.h"

#include <vector>

namespace Pikzel {

class PhysicsWorld;
class Scene;

// Adds a wireframe of every collider in the scene to lines, for the viewport's physics view: each
// Collider's shape at its entity's world transform, colored by the kind of body it makes (static,
// kinematic or dynamic), and each CharacterController's capsule. While the scene plays, each
// character's ground spring too, from physics (see PhysicsWorld::InspectGroundProbe).
//
// The shapes are drawn from the components, sized as PhysicsWorld sizes them, rather than from the
// physics world's bodies. That way they show while the scene is being edited, when there is no
// physics world, and change as a collider's fields are dragged.
void AddPhysicsLines(const Scene& scene, const PhysicsWorld& physics, std::vector<DebugLine>& lines);

}
