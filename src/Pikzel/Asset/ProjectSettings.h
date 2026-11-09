#pragma once

#include <filesystem>
#include <string_view>

// Settings that belong to a whole project rather than to one asset or scene, kept in
// Project.json at the top of the project directory (see AssetDatabase.h for the rest of the
// layout):
//
//    {
//       "format": "Pikzel Project",
//       "version": 1,
//       "startupScene": "Scenes/Main.pkscene"
//    }
//
// The file is kept in version control, like Assets: everyone working on the project should
// start in the same scene. Older projects have no file, and get the defaults.
namespace Pikzel {

inline constexpr std::string_view ProjectSettingsFileName = "Project.json";

struct ProjectSettings {
   // The scene the project opens with, relative to the project's Assets folder, with forward
   // slashes in the file. Empty for none.
   //
   // A path rather than an id, because scenes are not assets the database compiles: they are
   // loaded straight from their files. Moving or renaming the startup scene therefore needs
   // this changing too.
   std::filesystem::path startupScene;
};

// Reads the settings of the project at projectDirectory. A project with no settings file gets
// the defaults. Throws std::runtime_error if the file exists but cannot be read, rather than
// guessing: settings saved over a file that was only misread would lose what was in it.
ProjectSettings LoadProjectSettings(const std::filesystem::path& projectDirectory);

// Writes the settings of the project at projectDirectory, replacing any there. Throws
// std::runtime_error if the file cannot be written.
void SaveProjectSettings(const std::filesystem::path& projectDirectory, const ProjectSettings& settings);

}
