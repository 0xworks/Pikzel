#include "PikzelEd/Autosave.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <span>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace Pikzel {

namespace {

constexpr std::string_view s_UntitledName = "Untitled";

}


Autosave::Autosave(const std::filesystem::path& projectDirectory)
: m_Directory(projectDirectory / "Library" / "Autosave") {}


std::filesystem::path
Autosave::GetPath(const AssetId sourceId, const std::string_view extension) const {
   std::filesystem::path path = m_Directory / (sourceId.IsNull() ? std::string(s_UntitledName) : std::format("{}", sourceId));
   path += extension;
   return path;
}


void
Autosave::Write(const AssetId sourceId, const std::string_view extension, const std::string_view text) const {
   std::error_code error;
   std::filesystem::create_directories(m_Directory, error);
   if (error) {
      throw std::runtime_error(std::format("Failed to create '{}': {}", Filesystem::ToUtf8(m_Directory), error.message()));
   }
   Filesystem::WriteFile(GetPath(sourceId, extension), std::as_bytes(std::span(text)));
}


void
Autosave::Remove(const AssetId sourceId, const std::string_view extension) const {
   const std::filesystem::path path = GetPath(sourceId, extension);
   std::error_code error;
   std::filesystem::remove(path, error);
   if (error) {
      PKZL_LOG_WARN("Failed to remove the auto-saved copy '{}': {}", Filesystem::ToUtf8(path), error.message());
   }
}


std::optional<std::string>
Autosave::Read(const AssetId sourceId, const std::string_view extension, const std::filesystem::path& file) const {
   const std::filesystem::path path = GetPath(sourceId, extension);
   std::error_code error;
   const auto writeTime = std::filesystem::last_write_time(path, error);
   if (error) {
      return std::nullopt;
   }
   if (!sourceId.IsNull()) {
      // A file that cannot be read is left for opening it to report; its copy is kept.
      if (const auto fileWriteTime = std::filesystem::last_write_time(file, error); !error && fileWriteTime > writeTime) {
         PKZL_LOG_INFO("Ignored the auto-saved copy of '{}', which is older than the file", Filesystem::ToUtf8(file.filename()));
         Remove(sourceId, extension);
         return std::nullopt;
      }
   }
   const std::vector<std::byte> contents = Filesystem::ReadBinaryFile(path);
   return std::string(reinterpret_cast<const char*>(contents.data()), contents.size());
}


std::vector<AssetId>
Autosave::Find(const std::string_view extension) const {
   std::vector<std::pair<std::filesystem::file_time_type, AssetId>> found;
   std::error_code error;
   for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(m_Directory, error)) {
      const std::filesystem::path& path = entry.path();
      if (path.extension() != extension) {
         continue;
      }
      const std::string stem = Filesystem::ToUtf8(path.stem());
      const std::optional<AssetId> id = stem == s_UntitledName ? std::optional(AssetId()) : ParseGuid(stem);
      std::error_code timeError;
      const auto writeTime = entry.last_write_time(timeError);
      if (id && !timeError) {
         found.emplace_back(writeTime, *id);
      }
   }
   std::ranges::sort(found, std::ranges::greater(), &std::pair<std::filesystem::file_time_type, AssetId>::first);
   std::vector<AssetId> ids;
   ids.reserve(found.size());
   for (const auto& [time, id] : found) {
      ids.push_back(id);
   }
   return ids;
}


AutosaveCopy::AutosaveCopy(const Autosave& autosave, const std::string_view extension)
: m_Autosave(autosave)
, m_Extension(extension) {}


void
AutosaveCopy::Write(const AssetId sourceId, std::string text) {
   if (m_SourceId == sourceId && text == m_Text) {
      return;
   }
   m_Autosave.Write(sourceId, m_Extension, text);
   // Only once the new file is written, so that failing to write it does not lose the old one.
   if (m_SourceId && *m_SourceId != sourceId) {
      Remove();
   }
   m_SourceId = sourceId;
   m_Text = std::move(text);
}


void
AutosaveCopy::Remove() {
   if (const std::optional<AssetId> sourceId = std::exchange(m_SourceId, std::nullopt)) {
      m_Autosave.Remove(*sourceId, m_Extension);
   }
   m_Text.clear();
}


std::optional<std::string>
AutosaveCopy::Read(const AssetId sourceId, const std::filesystem::path& file) const {
   return m_Autosave.Read(sourceId, m_Extension, file);
}


void
AutosaveCopy::Adopt(const AssetId sourceId, std::string text) {
   m_SourceId = sourceId;
   m_Text = std::move(text);
}


std::filesystem::path
AutosaveCopy::GetPath(const AssetId sourceId) const {
   return m_Autosave.GetPath(sourceId, m_Extension);
}

}
