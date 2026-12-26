#include "Pikzel/Core/Filesystem.h"

#include <format>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

#if defined(_WIN32)
   #include <windows.h>

   #include <shlobj.h>
#endif

#include <cstdint>
#include <cstdlib>

namespace Pikzel::Filesystem {

std::filesystem::path
GetExecutableDirectory() {
   return GetExecutablePath().parent_path();
}


std::filesystem::path
GetExecutablePath() {
#if defined(_WIN32)
   // GetModuleFileNameW truncates silently if the buffer is too small, so grow it until
   // the returned length is less than the buffer size.
   std::wstring buffer(MAX_PATH, L'\0');
   while (true) {
      const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
      if (length == 0) {
         throw std::runtime_error("GetModuleFileNameW failed");
      }
      if (length < buffer.size()) {
         buffer.resize(length);
         break;
      }
      buffer.resize(buffer.size() * 2);
   }
   return std::filesystem::path(buffer);
#elif defined(__linux__)
   return std::filesystem::canonical("/proc/self/exe");
#else
   #error "GetExecutablePath() is not implemented for this platform"
#endif
}


std::filesystem::path
GetUserDataDirectory() {
#if defined(_WIN32)
   // The known folder, rather than the LOCALAPPDATA environment variable, which a parent process
   // may have changed or removed.
   PWSTR path = nullptr;
   const HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &path);
   std::filesystem::path directory;
   if (SUCCEEDED(result)) {
      directory = path;
   }
   // Freed even on failure, as the function's documentation asks.
   CoTaskMemFree(path);
   if (!SUCCEEDED(result)) {
      throw std::runtime_error(std::format("The local application data folder was not found (0x{:08x})", static_cast<uint32_t>(result)));
   }
   return directory;
#else
   if (const char* dataHome = std::getenv("XDG_DATA_HOME"); dataHome && *dataHome) {
      return std::filesystem::path(dataHome);
   }
   if (const char* home = std::getenv("HOME"); home && *home) {
      return std::filesystem::path(home) / ".local" / "share";
   }
   throw std::runtime_error("Neither XDG_DATA_HOME nor HOME is set, so there is no folder for the user's data");
#endif
}


std::vector<std::byte>
ReadBinaryFile(const std::filesystem::path& path) {
   std::ifstream file(path, std::ios::binary | std::ios::ate);
   // Linux opens a directory as if it were a file, with a meaningless size.
   std::error_code error;
   if (!file || std::filesystem::is_directory(path, error)) {
      throw std::runtime_error(std::format("Failed to open file '{}'", ToUtf8(path)));
   }

   const auto size = static_cast<std::size_t>(file.tellg());
   std::vector<std::byte> data(size);
   file.seekg(0);
   if (!file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
      throw std::runtime_error(std::format("Failed to read file '{}'", ToUtf8(path)));
   }
   return data;
}


void
WriteFile(const std::filesystem::path& path, const std::span<const std::byte> contents) {
   std::filesystem::path temporaryPath = path;
   temporaryPath += ".tmp";

   {
      std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
      if (!file) {
         throw std::runtime_error(std::format("Failed to create file '{}'", ToUtf8(temporaryPath)));
      }
      file.write(reinterpret_cast<const char*>(contents.data()), static_cast<std::streamsize>(contents.size()));
      // Closing flushes, and a failed flush is a failed write, so it is checked too.
      file.close();
      if (!file) {
         std::error_code ignored;
         std::filesystem::remove(temporaryPath, ignored);
         throw std::runtime_error(std::format("Failed to write file '{}'", ToUtf8(temporaryPath)));
      }
   }

   std::error_code error;
   std::filesystem::rename(temporaryPath, path, error);
   if (error) {
      std::error_code ignored;
      std::filesystem::remove(temporaryPath, ignored);
      throw std::runtime_error(std::format("Failed to replace file '{}': {}", ToUtf8(path), error.message()));
   }
}


std::string
ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.u8string();
   return {text.begin(), text.end()};
}


std::filesystem::path
FromUtf8(const std::string_view text) {
   return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

}
