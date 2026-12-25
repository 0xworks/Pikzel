#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Audio/AudioBus.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Physics/CollisionLayers.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Settings that belong to a whole project rather than to one asset or scene, kept in
// Project.json at the top of the project directory (see AssetDatabase.h for the rest of the
// layout):
//
//    {
//       "format": "Pikzel Project",
//       "version": 2,
//       "startupScene": "9d41c7a0e2b34f6a8c15d3e07b92a6f1",
//       "fixedUpdateRate": 50,
//       "inputActions": [ ... ],
//       "collisionLayers": [
//          { "name": "Default", "collidesWith": ["Default", "Static", "Player"] },
//          ...
//       ],
//       "audioBuses": { "Music": 0.7 },
//       "window": { "title": "My Game", "width": 1920, "height": 1080, "isFullscreen": false }
//    }
//
// "startupScene" is the id of the scene the editor opens the project with: a scene is an asset,
// with its id in its .meta file, so moving or renaming it does not lose the setting. Version 1
// files named it by path, relative to the Assets folder, from before scenes had ids; such a path is
// read into formerStartupScene, for the editor to look up once the scene has a .meta file, and the
// file is saved as version 2 from then on.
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
// "audioBuses" is the volume of each audio bus, by name, between 0 and MaxAudioBusVolume (see
// Audio/AudioBus.h). Buses at 1, the default, are left out, and the whole object while all are.
//
// "window" is how the game's window opens when it is played outside the editor (see
// GameWindowSettings): its title, its size, and whether it fills the screen. Each field is left
// out while it is the default, and the whole object while every field is. The editor's own window
// does not use it.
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

// How the game's window opens when it is played outside the editor (see "window" above). It is
// the project's rather than the player's, so that every build of a game opens the same way. Kept
// apart from Platform's WindowSettings, which the player makes from it, so that project settings
// can be read where there is no window, such as by the asset compiler.
struct GameWindowSettings {
   // The window's title. Empty for the game's name: its project folder's, or its package's.
   std::string title;
   // The size of the drawable area at 100% display scale, as WindowSettings has it, when the
   // window is not full screen. Between 1 and MaxGameWindowSize.
   uint32_t width = 1280;
   uint32_t height = 720;
   // Fill the primary monitor, at its current resolution, rather than open a window.
   bool isFullscreen = false;

   bool operator==(const GameWindowSettings&) const = default;
};

inline constexpr uint32_t MaxGameWindowSize = 16384;

struct ProjectSettings {
   // The scene source the project opens with, by id. Null for none.
   AssetId startupScene;
   // The startup scene of a version 1 file, by path relative to the Assets folder, for the editor
   // to turn into an id (see above). Empty otherwise, and never written.
   std::filesystem::path formerStartupScene;

   // How many fixed steps gameplay takes a second (see above). The world takes its reciprocal
   // (World::SetFixedDeltaTime).
   float fixedUpdateRate = DefaultFixedUpdateRate;

   // The game's input actions: what InputMap is built from when the game is played.
   std::vector<InputAction> inputActions;

   // The game's collision layers: what the physics world filters collisions by.
   CollisionLayers collisionLayers = CollisionLayers::MakeDefault();

   // The balance of the game's audio buses, which the game's own volumes multiply.
   AudioMix audioMix;

   // How the game's window opens outside the editor.
   GameWindowSettings window;
};

// Reads the settings of the project at projectDirectory. A project with no settings file gets
// the defaults. Throws std::runtime_error if the file exists but cannot be read, rather than
// guessing: settings saved over a file that was only misread would lose what was in it.
ProjectSettings LoadProjectSettings(const std::filesystem::path& projectDirectory);

// Writes the settings of the project at projectDirectory, replacing any there. Throws
// std::runtime_error if the file cannot be written, or if there is one that cannot be read, which is
// left as it is for whoever made the mistake in it to correct.
void SaveProjectSettings(const std::filesystem::path& projectDirectory, const ProjectSettings& settings);

}
