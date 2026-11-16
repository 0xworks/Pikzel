#pragma once

namespace Pikzel {

class ComponentRegistry;
class World;

// The engine's own gameplay: components that make a scene playable without writing code, and the
// systems that run them (see Scene/GameplaySystem.h).
//
//  - PlayerCharacter: a character steered by the move input, relative to the camera.
//  - ThirdPersonCamera: a camera that orbits a character, turned by the look input.
//  - Pickup and KillZone: trigger volumes that a character collects, or that remove what falls
//    in (see Triggers.h).
//
// Every program that runs scenes, the editor and a game alike, registers these components and
// adds these systems, so that a scene saved with them plays the same in each. A game built on the
// engine adds its own components and systems the same way, after these.

// Registers the components with the registry, after the scene's own (see SceneComponents.h).
void RegisterGameplayComponents(ComponentRegistry& registry);

// Adds the systems to the world, in the order they run: characters are steered before the
// cameras that follow them are placed.
void AddGameplaySystems(World& world);

}
