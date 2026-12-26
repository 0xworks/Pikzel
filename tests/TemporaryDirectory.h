#pragma once

#include <filesystem>
#include <format>
#include <string_view>
#include <system_error>

#if defined(_WIN32)
   #include <process.h>
#else
   #include <unistd.h>
#endif

// A directory of its own under the system temporary directory, emptied when created and
// removed afterwards, for tests that need files.
//
// Its name ends in the process's id. CTest runs each test in a process of its own, many at once
// with -j, and tests share names (a fixture's, for example), so without it one test would empty the
// directory another is using.
//
// Its path is canonical because the system's may be a short name on Windows, such as
// C:/Users/RUNNER~1/AppData/Local/Temp, where other programs (dotnet, for one) report the long name.
class TemporaryDirectory {
public:
   explicit TemporaryDirectory(const std::string_view name)
   : m_Path(std::filesystem::canonical(std::filesystem::temp_directory_path()) / "PikzelTests" / std::format("{}-{}", name, GetProcessId())) {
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
   static int GetProcessId() {
#if defined(_WIN32)
      return _getpid();
#else
      return getpid();
#endif
   }

   std::filesystem::path m_Path;
};
