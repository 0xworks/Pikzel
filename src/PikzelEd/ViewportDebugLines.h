#pragma once

#include "Pikzel/Renderer/DebugLine.h"

#include <vector>

namespace Pikzel {

class ScriptSystem;
class ViewportPanel;
class World;

// Adds the lines a viewport draws over its world's scene for the views its toolbar has switched
// on: with the IK view, what each IK node solved, what foot placement's rays found, and jiggle
// chains with their colliders; with the physics view, colliders and ragdolls (see
// PhysicsDebugLines.h); with the AI view, what each Sight sees and where
// each SteeringAgent is going; and with the scripts view, what scripts drew, if scripts is not null.
// Shared by the scene's viewport and the prefab editor's, each with a world of its own.
void AddViewportDebugLines(const ViewportPanel& viewport, World& world, const ScriptSystem* scripts, std::vector<DebugLine>& lines);

}
