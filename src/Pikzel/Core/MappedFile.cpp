#include "Pikzel/Core/MappedFile.h"
#include "Pikzel/Core/Filesystem.h"

#include <format>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#if defined(_WIN32)
   #include <windows.h>
#else
   #include <cerrno>

   #include <fcntl.h>
   #include <sys/mman.h>
   #include <sys/stat.h>
   #include <unistd.h>
#endif

namespace Pikzel {

namespace {

[[noreturn]] void
ThrowMapError(const std::filesystem::path& path, const std::string_view what, const int errorCode) {
   throw std::runtime_error(std::format("Failed to {} '{}': {}", what, Filesystem::ToUtf8(path), std::system_category().message(errorCode)));
}

}


#if defined(_WIN32)

MappedFile::MappedFile(const std::filesystem::path& path) {
   // Others may read the file meanwhile, but not write or delete it, which would change what is
   // mapped underneath the program.
   const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
   if (file == INVALID_HANDLE_VALUE) {
      ThrowMapError(path, "open", static_cast<int>(GetLastError()));
   }
   LARGE_INTEGER size{};
   if (!GetFileSizeEx(file, &size)) {
      const DWORD error = GetLastError();
      CloseHandle(file);
      ThrowMapError(path, "read the size of", static_cast<int>(error));
   }
   // An empty file cannot be mapped: there is nothing to map.
   if (size.QuadPart == 0) {
      CloseHandle(file);
      return;
   }
   const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
   const DWORD mappingError = GetLastError();
   // The mapping keeps the file open, and the view keeps the mapping, so neither handle is needed
   // once the view exists: unmapping the view releases everything.
   CloseHandle(file);
   if (mapping == nullptr) {
      ThrowMapError(path, "map", static_cast<int>(mappingError));
   }
   const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
   const DWORD viewError = GetLastError();
   CloseHandle(mapping);
   if (view == nullptr) {
      ThrowMapError(path, "map", static_cast<int>(viewError));
   }
   m_Data = static_cast<const std::byte*>(view);
   m_Size = static_cast<std::size_t>(size.QuadPart);
}


void
MappedFile::Unmap() {
   if (m_Data) {
      UnmapViewOfFile(m_Data);
   }
   m_Data = nullptr;
   m_Size = 0;
}

#else

MappedFile::MappedFile(const std::filesystem::path& path) {
   const int file = open(path.c_str(), O_RDONLY | O_CLOEXEC);
   if (file < 0) {
      ThrowMapError(path, "open", errno);
   }
   struct stat status{};
   if (fstat(file, &status) != 0) {
      const int error = errno;
      close(file);
      ThrowMapError(path, "read the size of", error);
   }
   if (status.st_size == 0) {
      close(file);
      return;
   }
   void* view = mmap(nullptr, static_cast<std::size_t>(status.st_size), PROT_READ, MAP_PRIVATE, file, 0);
   const int error = errno;
   // The mapping keeps its own reference to the file.
   close(file);
   if (view == MAP_FAILED) {
      ThrowMapError(path, "map", error);
   }
   m_Data = static_cast<const std::byte*>(view);
   m_Size = static_cast<std::size_t>(status.st_size);
}


void
MappedFile::Unmap() {
   if (m_Data) {
      munmap(const_cast<std::byte*>(m_Data), m_Size);
   }
   m_Data = nullptr;
   m_Size = 0;
}

#endif


MappedFile::~MappedFile() {
   Unmap();
}


MappedFile::MappedFile(MappedFile&& other) noexcept
: m_Data(std::exchange(other.m_Data, nullptr))
, m_Size(std::exchange(other.m_Size, 0)) {}


MappedFile&
MappedFile::operator=(MappedFile&& other) noexcept {
   if (this != &other) {
      Unmap();
      m_Data = std::exchange(other.m_Data, nullptr);
      m_Size = std::exchange(other.m_Size, 0);
   }
   return *this;
}

}
