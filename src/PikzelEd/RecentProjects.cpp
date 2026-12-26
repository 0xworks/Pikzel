#include "PikzelEd/RecentProjects.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JsonText.h"
#include "Pikzel/Core/Log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

using Json = nlohmann::ordered_json;

constexpr std::string_view s_Format = "PikzelEd Recent Projects";
constexpr int64_t s_Version = 1;


// "D:/Games/Robots/" and "D:/Games/Tools/../Robots" are the same project as "D:/Games/Robots".
std::filesystem::path
Normalise(const std::filesystem::path& path) {
   std::filesystem::path normal = std::filesystem::absolute(path).lexically_normal();
   if (!normal.has_filename() && normal.has_relative_path()) {
      normal = normal.parent_path();
   }
   return normal;
}

}


RecentProjects::RecentProjects(std::filesystem::path file)
: m_File(std::move(file)) {
   Load();
}


const std::vector<RecentProject>&
RecentProjects::Get() const {
   return m_Projects;
}


void
RecentProjects::Add(const std::filesystem::path& path) {
   const std::filesystem::path normal = Normalise(path);
   std::erase_if(m_Projects, [&](const RecentProject& project) {
      return project.path == normal;
   });
   m_Projects.insert(m_Projects.begin(), {.path = normal, .lastOpened = std::chrono::system_clock::now()});
   if (m_Projects.size() > MaxCount) {
      m_Projects.resize(MaxCount);
   }
   Save();
}


void
RecentProjects::Remove(const std::filesystem::path& path) {
   const std::filesystem::path normal = Normalise(path);
   const auto isPath = [&](const RecentProject& project) {
      return project.path == normal;
   };
   if (std::erase_if(m_Projects, isPath) > 0) {
      Save();
   }
}


void
RecentProjects::Load() {
   if (!std::filesystem::exists(m_File)) {
      return;
   }
   try {
      const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(m_File);
      const Json json = Json::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
      if (json.at("format").get<std::string>() != s_Format || json.at("version").get<int64_t>() != s_Version) {
         PKZL_LOG_WARN("'{}' is not a recent projects file this editor can read", Filesystem::ToUtf8(m_File));
         return;
      }
      for (const Json& entry : json.at("projects")) {
         const std::chrono::seconds lastOpened(entry.at("lastOpened").get<int64_t>());
         m_Projects.push_back({
            // Normalised as Add does, which on Windows also turns the file's forward slashes
            // back into backslashes, so that the same project compares equal.
            .path = Normalise(Filesystem::FromUtf8(entry.at("path").get<std::string>())),
            .lastOpened = std::chrono::system_clock::time_point(lastOpened),
         });
      }
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Failed to read the recent projects from '{}': {}", Filesystem::ToUtf8(m_File), e.what());
      m_Projects.clear();
   }
}


void
RecentProjects::Save() const {
   Json projects = Json::array();
   for (const RecentProject& project : m_Projects) {
      const auto lastOpened = std::chrono::duration_cast<std::chrono::seconds>(project.lastOpened.time_since_epoch());
      projects.push_back({
         {"path", Filesystem::ToUtf8(project.path.generic_u8string())},
         {"lastOpened", lastOpened.count()},
      });
   }
   const Json json = {
      {"format", s_Format},
      {"version", s_Version},
      {"projects", std::move(projects)},
   };
   const std::string text = WriteJsonText(json);
   try {
      Filesystem::WriteFile(m_File, std::as_bytes(std::span(text)));
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Failed to save the recent projects: {}", e.what());
   }
}

}
