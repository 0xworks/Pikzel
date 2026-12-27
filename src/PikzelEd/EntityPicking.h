#pragma once

#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Scene/Entity.h"

#include <array>
#include <cstdint>
#include <span>
#include <unordered_set>
#include <vector>

namespace Pikzel {

class Scene;

// The steps of picking entities in the viewport that need no GPU or mouse: which pixels to look at,
// and which entities the ids found there stand for. ViewportPanel does the rest (see "Picking" in
// ViewportPanel.h).

// The pixels of a width by height image that the rectangle between two opposite corners touches,
// whichever way round they are. Corners are in pixels from the image's top-left, and may be outside
// it, as when a drag ends beyond its edge. The result is always inside the image, and never empty:
// two corners in the same place, as for a click, give the one pixel there.
ScissorRect GetPickRegion(const std::array<float, 2>& from, const std::array<float, 2>& to, uint32_t width, uint32_t height);

// The id that stands for entity in a pick: what SceneRenderer::RenderEntityIds draws it as.
uint32_t GetPickId(Entity entity);

// Adds the ids in pixels, as SceneRenderer::RenderEntityIds drew them, to ids, leaving out 0, which
// is empty space.
void CollectEntityIds(std::span<const uint32_t> pixels, std::unordered_set<uint32_t>& ids);

// The entities that ids stand for, in hierarchy order. Those destroyed since the ids were drawn are
// left out. Must not be called while the scene is being iterated.
std::vector<Entity> FindPickedEntities(const Scene& scene, const std::unordered_set<uint32_t>& ids);

}
