#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Scene/Entity.h"

#include <functional>
#include <optional>
#include <span>

namespace Pikzel {

class Scene;

// The world space box around an entity's own mesh, or nothing if it draws none. The viewport asks its
// renderer (SceneRenderer::ComputeBounds), which has the meshes as they are posed now.
using MeshBoundsLookup = std::function<std::optional<BoundingBox>(Entity)>;

// The world space box to point the camera at to see entities, with their descendants, or nothing if
// there are none.
//
// For each entity it is the box around the meshes it and its descendants draw. If there are none, as
// for a light, or an empty entity that groups several, it is a box one metre wide around the position
// of each of them, which leaves room to see an entity's surroundings, and what the editor draws for it.
// Uses WorldTransforms as they are.
std::optional<BoundingBox> ComputeFramingBounds(const Scene& scene, std::span<const Entity> entities, const MeshBoundsLookup& getMeshBounds);

}
