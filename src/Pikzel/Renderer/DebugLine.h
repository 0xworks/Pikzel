#pragma once

#include <rtm/vector4f.h>

#include <array>

namespace Pikzel {

// A line drawn over the scene in world space, for tools to show what has no geometry of its own:
// IK chains and their targets, say (see SceneView::debugLines). Lines are drawn on top of
// everything, ignoring depth, in linear color with alpha.
struct DebugLine {
   rtm::vector4f from = rtm::vector_zero();
   rtm::vector4f to = rtm::vector_zero();
   std::array<float, 4> color = {1.0f, 1.0f, 1.0f, 1.0f};
};

}
