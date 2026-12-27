#pragma once

#include "Pikzel/Scene/Entity.h"

#include <rtm/matrix4x4f.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

// Icons that the viewport draws over the scene for entities that draw no mesh, such as lights, so that
// they can be seen, clicked and box selected like the others.
//
// The icons are drawn over the image, and nothing in the scene hides them, so where an icon is and
// whether the mouse is on it is a matter of projecting a point: it is worked out here, on the CPU. They
// could instead be drawn into the texture of entity ids that picking reads (see
// SceneRenderer::RenderEntityIds), but then the runtime's renderer would have to know of them, and they
// would be drawn twice, in two ways that would have to agree.
namespace Pikzel {

class Scene;

enum class EntityIconKind {
   Camera,
   DirectionalLight,
   PointLight,
   SpotLight,
   SkyLight,
   AudioEmitter,
   AudioListener,
};

// The icon for an entity, or nothing if it needs none: it draws a mesh, which can be clicked itself, or
// has nothing there is an icon for. An entity with several such components gets the icon of the
// first, in the order of EntityIconKind: a camera that is also the listener looks like a camera.
std::optional<EntityIconKind> GetEntityIconKind(const Scene& scene, Entity entity);

// How the viewport sees the scene. Lengths on the image may be in any unit, as long as all are in the
// same one.
struct EntityIconView {
   rtm::matrix4x4f viewProjection = rtm::matrix_identity();
   float verticalFov = 1.0f;
   float nearDistance = 0.01f;
   float width = 1.0f;
   float height = 1.0f;
   // Limits on an icon's radius on the image. Between them it is as if the icon were a disc in the scene,
   // so that nearby ones stand out, and distant ones do not hide the scene. Limited, all of them can
   // be seen and clicked, whatever the scene's scale.
   float minRadius = 8.0f;
   float maxRadius = 13.0f;
};

struct EntityIcon {
   Entity entity;
   EntityIconKind kind = EntityIconKind::Camera;
   // Its middle, from the image's top-left corner.
   std::array<float, 2> center = {0.0f, 0.0f};
   float radius = 0.0f;
   // How far in front of the camera it is.
   float distance = 0.0f;
};

// The icons that can be seen in view, the furthest first: the order to draw them in, so that the nearest
// of several that overlap is on top. Takes entities where their Transforms put them now (see
// Scene::ComputeWorldTransform).
std::vector<EntityIcon> FindEntityIcons(const Scene& scene, const EntityIconView& view);

// The entity whose icon is seen at point, which is the top one if several are there. Null if none is.
// icons are in FindEntityIcons' order.
Entity FindIconAt(std::span<const EntityIcon> icons, const std::array<float, 2>& point);

// Adds to ids the entities whose icons the rectangle between two opposite corners touches, whichever
// way round they are, as SceneRenderer::RenderEntityIds would write them. A box selects a mesh if any
// of it is in the box, so touching an icon is enough too.
void CollectIconIds(std::span<const EntityIcon> icons, const std::array<float, 2>& from, const std::array<float, 2>& to, std::unordered_set<uint32_t>& ids);

}
