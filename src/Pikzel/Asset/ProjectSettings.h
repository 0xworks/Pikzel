#pragma once

#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Physics/CollisionLayers.h"

#include <filesystem>
#include <string_view>
#include <vector>

// Settings that belong to a whole project rather than to one asset or scene, kept in
// Project.json at the top of the project directory (see AssetDatabase.h for the rest of the
// layout):
//
//    {
//       "format": "Pikzel Project",
//       "version": 1,
//       "startupScene": "Scenes/Main.pkscene",
//       "fixedUpdateRate": 50,
//       "inputActions": [ ... ],
//       "collisionLayers": [
//          { "name": "Default", "collidesWith": ["Default", "Static", "Player"] },
//          ...
//       ]
//    }
//
// "inputActions" lists the game's input actions and their bindings (see Input/InputMap.h, and
// Input/InputSerialization.h for their format). They belong to the project rather than to a
// scene because every scene of a game is played with the same controls.
//
// "fixedUpdateRate" is how many fixed steps gameplay takes a second (see "The fixed step" in
// Scene/World.h): what scripts' OnFixedUpdate runs at. It is left out while it is the default,
// physics' own rate, and must be between 1 and 1000.
//
// "collisionLayers" lists the collision layers in order, each with the layers it collides with,
// by name so that the file can be read and edited by hand (see Physics/CollisionLayers.h). A pair
// collides if either layer lists the other, since collision goes both ways. It is left out while
// the layers are the defaults.
//
// The file is kept in version control, like Assets: everyone working on the project should
// start in the same scene. Older projects have no file, and get the defaults.
namespace Pikzel {

inline constexpr std::string_view ProjectSettingsFileName = "Project.json";

// The fixed update rate a project has unless it chooses its own, in steps a second: physics'
// rate (PhysicsWorld::FixedDeltaTime), at which gameplay's steps and physics' fall alike.
inline constexpr float DefaultFixedUpdateRate = 60.0f;
inline constexpr float MinFixedUpdateRate = 1.0f;
inline constexpr float MaxFixedUpdateRate = 1000.0f;

struct ProjectSettings {
   // The scene the project opens with, relative to the project's Assets folder, with forward
   // slashes in the file. Empty for none.
   //
   // A path rather than an id, because scenes are not assets the database compiles: they are
   // loaded straight from their files. Moving or renaming the startup scene therefore needs
   // this changing too.
   std::filesystem::path startupScene;

   // How many fixed steps gameplay takes a second (see above). The world takes its reciprocal
   // (World::SetFixedDeltaTime).
   float fixedUpdateRate = DefaultFixedUpdateRate;

   // The game's input actions: what InputMap is built from when the game is played.
   std::vector<InputAction> inputActions;

   // The game's collision layers: what the physics world filters collisions by.
   CollisionLayers collisionLayers = CollisionLayers::MakeDefault();
};

// Reads the settings of the project at projectDirectory. A project with no settings file gets
// the defaults. Throws std::runtime_error if the file exists but cannot be read, rather than
// guessing: settings saved over a file that was only misread would lose what was in it.
ProjectSettings LoadProjectSettings(const std::filesystem::path& projectDirectory);

// Writes the settings of the project at projectDirectory, replacing any there. Throws
// std::runtime_error if the file cannot be written.
void SaveProjectSettings(const std::filesystem::path& projectDirectory, const ProjectSettings& settings);

}
