#pragma once

namespace Pikzel {

class ComponentRegistry;
class World;

// The engine's AI: components that work out what gameplay needs to know to decide something, and
// the systems that run them (see docs/AI.md).
//
//  - Sight: whether an entity can see a target.
//  - SteeringAgent: flying to a goal without going through walls.
//
// The engine reports facts, and the game decides what to do about them, in C# scripts or in
// gameplay systems of its own.
//
// Every program that runs scenes registers these components and adds these systems, as it does the
// engine's gameplay (see Gameplay/GameplaySystems.h).

// Registers the components with the registry, after the gameplay components.
void RegisterAiComponents(ComponentRegistry& registry);

// Adds the systems to the world, in the order they run: agents move first, so that sight is from
// where they now are. Called before AddGameplaySystems, and before the script system is
// added, so that everything that decides reads this frame's results, and the AI sees the scene as
// the last frame left it, not half way through being moved by gameplay.
void AddAiSystems(World& world);

}
