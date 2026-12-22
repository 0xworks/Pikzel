#include "Pikzel/Core/Filesystem.h"
#include "PikzelAssetPipeline/ExecutableIcon.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#if defined(_WIN32)
   #include <windows.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

void
Append(std::vector<std::byte>& bytes, const uint32_t value, const std::size_t size) {
   for (std::size_t i = 0; i < size; ++i) {
      bytes.push_back(static_cast<std::byte>(value >> (8 * i)));
   }
}


// A .ico file of 16 and 32 pixel images, whose data is only text: nothing here decodes it.
std::vector<std::byte>
MakeIconFile() {
   constexpr std::string_view small = "small";
   constexpr std::string_view large = "larger";
   std::vector<std::byte> file;
   Append(file, 0, 2);
   Append(file, 1, 2);
   Append(file, 2, 2);
   uint32_t offset = 6 + 2 * 16;
   for (const auto& [width, data] : {std::pair(16u, small), std::pair(32u, large)}) {
      Append(file, width, 1);
      Append(file, width, 1);
      Append(file, 0, 2);
      Append(file, 1, 2);
      Append(file, 32, 2);
      Append(file, static_cast<uint32_t>(data.size()), 4);
      Append(file, offset, 4);
      offset += static_cast<uint32_t>(data.size());
   }
   for (const std::string_view data : {small, large}) {
      std::ranges::copy(std::as_bytes(std::span(data)), std::back_inserter(file));
   }
   return file;
}


std::string_view
AsText(const std::span<const std::byte> bytes) {
   return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}


#if defined(_WIN32)

// The contents of a resource of module, or none if it has no such resource. The RT_ constants are
// narrow strings unless UNICODE is defined, but only stand for numbers.
std::span<const std::byte>
FindResourceBytes(const HMODULE module, const LPCSTR type, const LPCWSTR name) {
   const HRSRC resource = FindResourceW(module, name, reinterpret_cast<LPCWSTR>(type));
   if (resource == nullptr) {
      return {};
   }
   const void* data = LockResource(LoadResource(module, resource));
   return {static_cast<const std::byte*>(data), SizeofResource(module, resource)};
}

#endif

}


TEST_CASE("The images of a .ico file are read", "[asset][icon]") {
   const std::vector<pk::IconImage> images = pk::ReadIconImages(MakeIconFile());
   REQUIRE(images.size() == 2);
   CHECK(images[0].description[0] == std::byte{16});
   CHECK(AsText(images[0].data) == "small");
   CHECK(images[1].description[0] == std::byte{32});
   CHECK(AsText(images[1].data) == "larger");
}


TEST_CASE("A file that is not a whole .ico is refused", "[asset][icon]") {
   const std::vector<std::byte> file = MakeIconFile();
   // However much of it is missing, including none of the header.
   for (std::size_t size = 0; size < file.size(); ++size) {
      CHECK_THROWS_AS(pk::ReadIconImages(std::span(file).first(size)), std::runtime_error);
   }

   // A cursor file differs only in its type.
   std::vector<std::byte> cursor = file;
   cursor[2] = std::byte{2};
   CHECK_THROWS_AS(pk::ReadIconImages(cursor), std::runtime_error);

   std::vector<std::byte> empty = file;
   empty[4] = std::byte{0};
   CHECK_THROWS_AS(pk::ReadIconImages(empty), std::runtime_error);
}


#if defined(_WIN32)

TEST_CASE("An executable is given an icon, and keeps its other resources", "[asset][icon]") {
   const TemporaryDirectory directory("ExecutableIcon");
   // Any real executable does, and this program is one.
   const std::filesystem::path executable = directory.GetPath() / "Game.exe";
   std::filesystem::copy_file(pk::Filesystem::GetExecutablePath(), executable);
   pk::SetExecutableIcon(executable, pk::ReadIconImages(MakeIconFile()));

   const HMODULE module = LoadLibraryExW(executable.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
   REQUIRE(module != nullptr);
   // By the name GLFW looks for.
   const std::span<const std::byte> group = FindResourceBytes(module, RT_GROUP_ICON, L"GLFW_ICON");
   CHECK(group.size() == 6 + 2 * 14);
   if (!group.empty()) {
      // Windows picks an image from the directory by size, and finds it by the id there.
      auto* const bytes = reinterpret_cast<BYTE*>(const_cast<std::byte*>(group.data()));
      const int smallId = LookupIconIdFromDirectoryEx(bytes, TRUE, 16, 16, LR_DEFAULTCOLOR);
      const int largeId = LookupIconIdFromDirectoryEx(bytes, TRUE, 32, 32, LR_DEFAULTCOLOR);
      CHECK(AsText(FindResourceBytes(module, RT_ICON, MAKEINTRESOURCEW(smallId))) == "small");
      CHECK(AsText(FindResourceBytes(module, RT_ICON, MAKEINTRESOURCEW(largeId))) == "larger");
   }
   // The manifest the linker embeds.
   CHECK_FALSE(FindResourceBytes(module, RT_MANIFEST, MAKEINTRESOURCEW(1)).empty());
   FreeLibrary(module);
}


TEST_CASE("A file that is not an executable cannot be given an icon", "[asset][icon]") {
   const TemporaryDirectory directory("ExecutableIconNotExecutable");
   const std::filesystem::path file = directory.GetPath() / "Game.exe";
   pk::Filesystem::WriteFile(file, std::as_bytes(std::span(std::string_view("not an executable"))));
   CHECK_THROWS_AS(pk::SetExecutableIcon(file, pk::ReadIconImages(MakeIconFile())), std::runtime_error);
}

#endif
