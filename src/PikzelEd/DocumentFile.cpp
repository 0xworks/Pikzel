#include "PikzelEd/DocumentFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "PikzelAssetPipeline/AssetDatabase.h"

#include <cstddef>
#include <exception>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

std::string
ReadText(const std::filesystem::path& path) {
   const std::vector<std::byte> contents = Filesystem::ReadBinaryFile(path);
   std::string text(reinterpret_cast<const char*>(contents.data()), contents.size());
   std::erase(text, '\r');
   return text;
}

}


void
DocumentFile::Load(const std::filesystem::path& path, const Parse& parse) {
   std::string text;
   try {
      text = ReadText(path);
      parse(text);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
   m_Text = std::move(text);
   m_Change = FileChange::None;
   m_Problem.clear();
}


void
DocumentFile::Write(const std::filesystem::path& path, std::string text) {
   // If the folder cannot be created, writing the file fails, and says so.
   std::error_code error;
   std::filesystem::create_directories(path.parent_path(), error);
   Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
   std::erase(text, '\r');
   m_Text = std::move(text);
   m_Change = FileChange::None;
   m_Problem.clear();
}


FileChange
DocumentFile::Check(const std::filesystem::path& path, const bool hasUnsavedEdits, const Parse& parse) {
   m_Problem.clear();
   std::error_code error;
   if (!std::filesystem::exists(path, error) && !error) {
      return m_Change = FileChange::Missing;
   }
   try {
      std::string text = ReadText(path);
      if (text == m_Text) {
         return m_Change = FileChange::None;
      }
      parse(text);
      if (hasUnsavedEdits) {
         return m_Change = FileChange::Conflict;
      }
      m_Text = std::move(text);
      m_Change = FileChange::None;
      return FileChange::Reload;
   } catch (const std::exception& e) {
      m_Problem = e.what();
      return m_Change = FileChange::Unreadable;
   }
}


FileChange
DocumentFile::GetChange() const {
   return m_Change;
}


const std::string&
DocumentFile::GetProblem() const {
   return m_Problem;
}


void
FollowMovedFile(const AssetDatabase& database, const AssetId sourceId, std::filesystem::path& path) {
   const std::optional<std::filesystem::path> found = database.FindSourceFile(sourceId);
   if (!found) {
      return;
   }
   // Equivalent if only the case of its name was changed, where case does not matter.
   std::error_code error;
   if (!std::filesystem::exists(path, error) || std::filesystem::equivalent(path, *found, error)) {
      path = *found;
   }
}

}
