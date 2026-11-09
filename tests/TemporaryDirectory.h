#pragma once

#include <filesystem>
#include <string_view>
#include <system_error>

// A directory of its own under the system temporary directory, emptied when created and
// removed afterwards, for tests that need files.
class TemporaryDirectory {
public:
   explicit TemporaryDirectory(const std::string_view name)
   : m_Path(std::filesystem::temp_directory_path() / "PikzelTests" / name) {
      std::filesystem::remove_all(m_Path);
      std::filesystem::create_directories(m_Path);
   }

   ~TemporaryDirectory() {
      std::error_code error;
      std::filesystem::remove_all(m_Path, error);
   }

   TemporaryDirectory(const TemporaryDirectory&) = delete;
   TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

   const std::filesystem::path& GetPath() const {
      return m_Path;
   }

private:
   std::filesystem::path m_Path;
};
