#include "Pikzel/Physics/CollisionLayers.h"

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace Pikzel {

CollisionLayers
CollisionLayers::MakeDefault() {
   CollisionLayers layers;
   layers.names = {"Default", "Static", "Player", "Character", "Trigger", "Debris"};
   for (uint32_t a = 0; a < layers.GetLayerCount(); ++a) {
      for (uint32_t b = 0; b < layers.GetLayerCount(); ++b) {
         layers.SetCollides(a, b, true);
      }
   }
   using namespace CollisionLayer;
   layers.SetCollides(Debris, Player, false);
   layers.SetCollides(Debris, Character, false);
   for (const uint32_t ignored : {Static, Trigger, Debris}) {
      layers.SetCollides(Trigger, ignored, false);
   }
   return layers;
}


uint32_t
CollisionLayers::GetLayerCount() const {
   return static_cast<uint32_t>(std::min<size_t>(names.size(), MaxCollisionLayers));
}


std::string_view
CollisionLayers::GetName(const uint32_t layer) const {
   return layer < GetLayerCount() ? std::string_view(names[layer]) : std::string_view();
}


std::optional<uint32_t>
CollisionLayers::Find(const std::string_view name) const {
   for (uint32_t layer = 0; layer < GetLayerCount(); ++layer) {
      if (names[layer] == name) {
         return layer;
      }
   }
   return std::nullopt;
}


uint32_t
CollisionLayers::Resolve(const uint32_t layer) const {
   return layer < GetLayerCount() ? layer : CollisionLayer::Default;
}


bool
CollisionLayers::DoCollide(const uint32_t a, const uint32_t b) const {
   return (GetCollisionMask(a) & LayerMask(Resolve(b))) != 0;
}


void
CollisionLayers::SetCollides(const uint32_t a, const uint32_t b, const bool isColliding) {
   if (a >= MaxCollisionLayers || b >= MaxCollisionLayers) {
      return;
   }
   if (isColliding) {
      collisionMasks[a] |= LayerMask(b);
      collisionMasks[b] |= LayerMask(a);
   } else {
      collisionMasks[a] &= ~LayerMask(b);
      collisionMasks[b] &= ~LayerMask(a);
   }
}


uint32_t
CollisionLayers::GetCollisionMask(const uint32_t layer) const {
   const uint32_t count = GetLayerCount();
   const uint32_t existing = count >= MaxCollisionLayers ? AllCollisionLayers : (1u << count) - 1u;
   return collisionMasks[Resolve(layer)] & existing;
}


std::optional<uint32_t>
CollisionLayers::AddLayer(std::string name) {
   const uint32_t layer = GetLayerCount();
   if (layer >= MaxCollisionLayers) {
      return std::nullopt;
   }
   names.push_back(std::move(name));
   // Whatever a removed layer in this slot collided with is forgotten.
   collisionMasks[layer] = 0;
   for (uint32_t other = 0; other <= layer; ++other) {
      SetCollides(layer, other, true);
   }
   return layer;
}


void
CollisionLayers::RemoveLastLayer() {
   if (names.size() <= 1) {
      return;
   }
   names.pop_back();
   const uint32_t removed = GetLayerCount();
   for (uint32_t other = 0; other < MaxCollisionLayers; ++other) {
      SetCollides(removed, other, false);
   }
}

}
