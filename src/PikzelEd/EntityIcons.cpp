#include "PikzelEd/EntityIcons.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/AudioListener.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EntityPicking.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <ranges>

namespace Pikzel {

namespace {

// An icon's radius as a disc in the scene, in metres (see EntityIconView::minRadius).
constexpr float s_WorldRadius = 0.25f;

}


std::optional<EntityIconKind>
GetEntityIconKind(const Scene& scene, const Entity entity) {
   if (const MeshInstance* mesh = scene.TryGet<MeshInstance>(entity); mesh != nullptr && !mesh->Mesh.IsNull()) {
      return std::nullopt;
   }
   if (scene.Has<Camera>(entity)) {
      return EntityIconKind::Camera;
   }
   if (const Light* light = scene.TryGet<Light>(entity)) {
      switch (light->Type) {
         case LightType::Directional:
            return EntityIconKind::DirectionalLight;
         case LightType::Point:
            return EntityIconKind::PointLight;
         case LightType::Spot:
            return EntityIconKind::SpotLight;
      }
   }
   if (scene.Has<SkyLight>(entity)) {
      return EntityIconKind::SkyLight;
   }
   if (scene.Has<AudioEmitter>(entity)) {
      return EntityIconKind::AudioEmitter;
   }
   if (scene.Has<AudioListener>(entity)) {
      return EntityIconKind::AudioListener;
   }
   return std::nullopt;
}


std::vector<EntityIcon>
FindEntityIcons(const Scene& scene, const EntityIconView& view) {
   // Few entities have any of these, so looking through each component is quicker than looking at every
   // entity. One that has several is found more than once.
   std::vector<Entity> entities;
   const auto add = [&entities](const Entity entity, const auto&...) {
      entities.push_back(entity);
   };
   scene.Each<const Camera>(add);
   scene.Each<const Light>(add);
   scene.Each<const SkyLight>(add);
   scene.Each<const AudioEmitter>(add);
   scene.Each<const AudioListener>(add);
   // A lambda, as GCC's optimised build gives a false array bounds warning for &Entity::GetHandle here.
   std::ranges::sort(entities, {}, [](const Entity entity) { return entity.GetHandle(); });
   const auto repeated = std::ranges::unique(entities);
   entities.erase(repeated.begin(), repeated.end());

   // The size on the image of something one metre across, one metre away.
   const float imageScale = 0.5f * view.height / std::tan(0.5f * view.verticalFov);
   std::vector<EntityIcon> icons;
   for (const Entity entity : entities) {
      const std::optional<EntityIconKind> kind = GetEntityIconKind(scene, entity);
      if (!kind) {
         continue;
      }
      const rtm::vector4f position = rtm::vector_set_w(scene.ComputeWorldTransform(entity).Translation, 1.0f);
      const rtm::vector4f clip = rtm::matrix_mul_vector(position, view.viewProjection);
      // w is the distance in front of the camera.
      const float distance = rtm::vector_get_w(clip);
      if (!(distance > view.nearDistance)) {
         continue;
      }
      const float x = (0.5f + 0.5f * static_cast<float>(rtm::vector_get_x(clip)) / distance) * view.width;
      const float y = (0.5f - 0.5f * static_cast<float>(rtm::vector_get_y(clip)) / distance) * view.height;
      const float radius = std::clamp(s_WorldRadius * imageScale / distance, view.minRadius, view.maxRadius);
      if (x < -radius || y < -radius || x > view.width + radius || y > view.height + radius) {
         continue;
      }
      icons.push_back({.entity = entity, .kind = *kind, .center = {x, y}, .radius = radius, .distance = distance});
   }
   // Those as far away as each other, such as several at one point, stay in the order of their handles, so
   // that which of them is on top does not flicker.
   std::ranges::stable_sort(icons, std::greater{}, &EntityIcon::distance);
   return icons;
}


Entity
FindIconAt(const std::span<const EntityIcon> icons, const std::array<float, 2>& point) {
   for (const EntityIcon& icon : icons | std::views::reverse) {
      if (std::hypot(point[0] - icon.center[0], point[1] - icon.center[1]) <= icon.radius) {
         return icon.entity;
      }
   }
   return {};
}


void
CollectIconIds(const std::span<const EntityIcon> icons, const std::array<float, 2>& from, const std::array<float, 2>& to, std::unordered_set<uint32_t>& ids) {
   const auto [left, right] = std::minmax(from[0], to[0]);
   const auto [top, bottom] = std::minmax(from[1], to[1]);
   for (const EntityIcon& icon : icons) {
      // The point of the rectangle nearest to the icon's middle.
      const float x = std::clamp(icon.center[0], left, right);
      const float y = std::clamp(icon.center[1], top, bottom);
      if (std::hypot(x - icon.center[0], y - icon.center[1]) <= icon.radius) {
         ids.insert(GetPickId(icon.entity));
      }
   }
}

}
