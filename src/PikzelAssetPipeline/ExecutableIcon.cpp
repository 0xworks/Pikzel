#include "PikzelAssetPipeline/ExecutableIcon.h"

#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"

#if defined(_WIN32)
   #include <windows.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace Pikzel {

namespace {

// Both directories start with three 16-bit numbers: zero, the type, and the number of images. The
// numbers in them are little-endian, as is every platform the engine runs on.
constexpr std::size_t s_HeaderSize = 6;
constexpr uint16_t s_IconType = 1;
// In a file, each image's entry is its description and then a 32-bit offset.
constexpr std::size_t s_DescriptionSize = 12;
constexpr std::size_t s_FileEntrySize = s_DescriptionSize + sizeof(uint32_t);
// Where in the description the image's size in bytes is.
constexpr std::size_t s_DataSizeOffset = 8;


template<typename T>
T
ReadNumber(const std::span<const std::byte> bytes, const std::size_t offset) {
   T value;
   std::memcpy(&value, bytes.data() + offset, sizeof(T));
   return value;
}


#if defined(_WIN32)

void
AppendNumber(std::vector<std::byte>& bytes, const uint16_t value) {
   const auto* data = reinterpret_cast<const std::byte*>(&value);
   bytes.insert(bytes.end(), data, data + sizeof(value));
}


[[noreturn]] void
ThrowIconError(const std::filesystem::path& executable, const DWORD errorCode) {
   throw std::runtime_error(std::format("Failed to give '{}' its icon: {}", Filesystem::ToUtf8(executable), std::system_category().message(static_cast<int>(errorCode))));
}

#endif

}


std::vector<IconImage>
ReadIconImages(const std::span<const std::byte> file) {
   if (file.size() < s_HeaderSize || ReadNumber<uint16_t>(file, 0) != 0 || ReadNumber<uint16_t>(file, 2) != s_IconType) {
      throw std::runtime_error("It is not a .ico file");
   }
   const std::size_t count = ReadNumber<uint16_t>(file, 4);
   if (count == 0) {
      throw std::runtime_error("It has no images");
   }
   if (file.size() < s_HeaderSize + count * s_FileEntrySize) {
      throw std::runtime_error("It is cut short");
   }
   std::vector<IconImage> images(count);
   for (std::size_t i = 0; i < count; ++i) {
      const std::span<const std::byte> entry = file.subspan(s_HeaderSize + i * s_FileEntrySize, s_FileEntrySize);
      const std::size_t size = ReadNumber<uint32_t>(entry, s_DataSizeOffset);
      const std::size_t offset = ReadNumber<uint32_t>(entry, s_DescriptionSize);
      if (size == 0 || offset > file.size() || size > file.size() - offset) {
         throw std::runtime_error("It is cut short");
      }
      std::ranges::copy(entry.first(s_DescriptionSize), images[i].description.begin());
      const std::span<const std::byte> data = file.subspan(offset, size);
      images[i].data.assign(data.begin(), data.end());
   }
   return images;
}


#if defined(_WIN32)

void
SetExecutableIcon(const std::filesystem::path& executable, const std::span<const IconImage> images) {
   if (images.empty() || images.size() > std::numeric_limits<uint16_t>::max()) {
      throw std::runtime_error("An icon needs between 1 and 65535 images");
   }
   std::vector<std::byte> directory;
   AppendNumber(directory, 0);
   AppendNumber(directory, s_IconType);
   AppendNumber(directory, static_cast<uint16_t>(images.size()));

   // The changes are gathered, and only written to the file by EndUpdateResource. The resources
   // already there, such as the manifest, are kept.
   const HANDLE update = BeginUpdateResourceW(executable.c_str(), FALSE);
   if (update == nullptr) {
      ThrowIconError(executable, GetLastError());
   }
   constexpr WORD language = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
   // The RT_ constants are narrow strings unless UNICODE is defined, but only stand for numbers.
   const auto add = [&](const LPCSTR type, const LPCWSTR name, const std::span<const std::byte> data) {
      // Not written through, although the parameter is not const.
      if (!UpdateResourceW(update, reinterpret_cast<LPCWSTR>(type), name, language, const_cast<std::byte*>(data.data()), static_cast<DWORD>(data.size()))) {
         const DWORD errorCode = GetLastError();
         EndUpdateResourceW(update, TRUE);
         ThrowIconError(executable, errorCode);
      }
   };
   // The player has no icon of its own, so no images whose ids these could take.
   uint16_t id = 1;
   for (const IconImage& image : images) {
      add(RT_ICON, MAKEINTRESOURCEW(id), image.data);
      directory.insert(directory.end(), image.description.begin(), image.description.end());
      AppendNumber(directory, id);
      ++id;
   }
   // GLFW gives every window the icon of this name. Explorer shows the first icon there is,
   // whatever its name.
   add(RT_GROUP_ICON, L"GLFW_ICON", directory);
   if (!EndUpdateResourceW(update, FALSE)) {
      ThrowIconError(executable, GetLastError());
   }
}

#else

void
SetExecutableIcon(const std::filesystem::path& executable, const std::span<const IconImage>) {
   PKZL_LOG_WARN("'{}' has no icon: only Windows executables hold one", Filesystem::ToUtf8(executable));
}

#endif

}
