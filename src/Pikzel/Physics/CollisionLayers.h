#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Collision layers: which colliders collide with which.
//
// Every Collider and CharacterController is on one layer, chosen by index (Collider::Layer). The
// project names its layers, and says, for each pair of layers, whether their colliders collide:
// a symmetric matrix of yes and no. A character on Player walks through Debris; a sensor on
// Trigger notices Player and Character, but not the Static floor it sits on.
//
// Layers are project settings (see Asset/ProjectSettings.h), not part of a scene: every scene of a
// game shares one set, as it shares one set of input actions, so a layer means the same thing in
// each. Components save the layer's index, not its name, so renaming a layer keeps every collider
// on it. Removing a layer from the end leaves colliders that were on it on the Default layer.
//
// Queries (PhysicsWorld::CastRay and the others) take a mask of the layers they may hit: bit i
// set for layer i. LayerMask makes one for a single layer.
//
// Why at most 32 layers? Box3D filters by 64-bit category and mask bits, one bit per kind of
// shape. The physics world uses one bit per layer for what a shape is, and keeps a bit of its own
// to tell sensors apart (see Physics/CollisionFilters.h, which is where layers become Box3D's
// bits). 32 keeps masks in a uint32_t, the common size in engines (Unity and Godot both have 32),
// and is more than games use.
namespace Pikzel {

inline constexpr uint32_t MaxCollisionLayers = 32;
inline constexpr uint32_t AllCollisionLayers = 0xFFFFFFFFu;

// The layers every project starts with, by index. A project may rename them or add more, but the
// engine's own defaults (the layer a new Collider or CharacterController is on) use these.
namespace CollisionLayer {
inline constexpr uint32_t Default = 0;
inline constexpr uint32_t Static = 1;
inline constexpr uint32_t Player = 2;
inline constexpr uint32_t Character = 3;
inline constexpr uint32_t Trigger = 4;
inline constexpr uint32_t Debris = 5;
}

// The mask of a single layer, for a query.
constexpr uint32_t
LayerMask(const uint32_t layer) {
   return layer < MaxCollisionLayers ? 1u << layer : 0u;
}

// The layers that hold what a level is built of, as opposed to what moves about in it: what blocks
// a view, and what something flying steers round.
inline constexpr uint32_t SceneryLayers = LayerMask(CollisionLayer::Default) | LayerMask(CollisionLayer::Static);

// A project's collision layers: their names, and which pairs collide.
struct CollisionLayers {
   // Each layer's name, by index. There is always at least one layer (Default), and at most
   // MaxCollisionLayers.
   std::vector<std::string> names;
   // For each layer, the layers it collides with: bit j of collisionMasks[i] says whether layer i
   // collides with layer j. Kept symmetric by SetCollides: Box3D only lets two shapes collide
   // when each accepts the other, so a one-sided entry would do nothing.
   std::array<uint32_t, MaxCollisionLayers> collisionMasks = {};

   // The layers a new project has: Default, Static, Player, Character, Trigger and Debris.
   // Everything collides with everything, except that Debris does not block Player or Character
   // (scattered rubble should not trip a character up), and Trigger notices only what moves of
   // its own accord: Default, Player and Character.
   static CollisionLayers MakeDefault();

   uint32_t GetLayerCount() const;
   // The layer's name, or an empty view for a layer the project does not have.
   std::string_view GetName(uint32_t layer) const;
   // The index of the layer with the name, if there is one.
   std::optional<uint32_t> Find(std::string_view name) const;

   // A layer the project does not have is taken as Default, so that a collider is never left out
   // of collision because a layer was removed.
   uint32_t Resolve(uint32_t layer) const;

   // Whether colliders on the two layers collide.
   bool DoCollide(uint32_t a, uint32_t b) const;
   // Sets whether colliders on the two layers collide, both ways round.
   void SetCollides(uint32_t a, uint32_t b, bool isColliding);
   // The layers that layer collides with, among those the project has.
   uint32_t GetCollisionMask(uint32_t layer) const;

   // Adds a layer, colliding with every other, and returns its index; or nothing if there are
   // already MaxCollisionLayers.
   std::optional<uint32_t> AddLayer(std::string name);
   // Removes the last layer, unless it is the only one.
   void RemoveLastLayer();

   bool operator==(const CollisionLayers&) const = default;
};

}
