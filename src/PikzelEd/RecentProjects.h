#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <vector>

namespace Pikzel {

struct RecentProject {
   // Absolute and normalised, so the same project is never listed twice under two spellings.
   std::filesystem::path path;
   std::chrono::system_clock::time_point lastOpened;
};

// The projects the editor has opened, most recent first, as the project launcher lists them.
//
// They are kept in a small JSON file:
//
//    {
//       "format": "PikzelEd Recent Projects",
//       "version": 1,
//       "projects": [
//          {"path": "D:/Games/Robots", "lastOpened": 1794268800}
//       ]
//    }
//
// lastOpened is in seconds since the Unix epoch. Paths are UTF-8, with forward slashes.
//
// The list is a convenience, so problems with the file never stop the editor: a file that is
// missing or cannot be read gives an empty list (with a warning for one that cannot be read),
// and a failure to save is logged. Projects that no longer exist stay in the list until the
// user removes them: a project on a drive that is not plugged in should not be forgotten.
class RecentProjects {
public:
   static constexpr std::size_t MaxCount = 20;

   // The list saved in file, which need not exist yet.
   explicit RecentProjects(std::filesystem::path file);

   const std::vector<RecentProject>& Get() const;

   // Moves path to the top of the list, opened now, adding it if it is not there, and drops
   // the oldest past MaxCount. Saves the list.
   void Add(const std::filesystem::path& path);

   // Takes path off the list, if it is there, and saves the list.
   void Remove(const std::filesystem::path& path);

private:
   void Load();
   void Save() const;

   std::filesystem::path m_File;
   std::vector<RecentProject> m_Projects;
};

}
