#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/PackFile.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

std::filesystem::path
WriteText(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   pk::Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
   return path;
}


std::string_view
AsText(const std::span<const std::byte> data) {
   return {reinterpret_cast<const char*>(data.data()), data.size()};
}


// Overwrites the bytes of the file at path from offset with value's.
template<typename T>
void
Patch(const std::filesystem::path& path, const std::size_t offset, const T& value) {
   std::vector<std::byte> bytes = pk::Filesystem::ReadBinaryFile(path);
   std::memcpy(bytes.data() + offset, &value, sizeof(T));
   pk::Filesystem::WriteFile(path, bytes);
}

}


TEST_CASE("A pack holds its files under their names, sorted, each aligned", "[core][pack]") {
   const TemporaryDirectory directory("PackFileRoundTrip");
   const std::filesystem::path root = directory.GetPath();
   const std::filesystem::path path = root / "Test.pak";
   pk::WritePackFile(path, {
                              {.name = "b.spv", .file = WriteText(root / "b.txt", "second")},
                              {.name = "a.spv", .file = WriteText(root / "a.txt", "first, and longer")},
                              {.name = "empty", .file = WriteText(root / "empty.txt", "")},
                           });

   const pk::PackFile pack(path);
   REQUIRE(pack.GetEntryCount() == 3);
   CHECK(pack.GetEntryName(0) == "a.spv");
   CHECK(pack.GetEntryName(1) == "b.spv");
   CHECK(pack.GetEntryName(2) == "empty");

   const std::optional<std::span<const std::byte>> a = pack.Find("a.spv");
   const std::optional<std::span<const std::byte>> b = pack.Find("b.spv");
   REQUIRE(a);
   REQUIRE(b);
   CHECK(AsText(*a) == "first, and longer");
   CHECK(AsText(*b) == "second");
   CHECK(reinterpret_cast<std::uintptr_t>(a->data()) % 16 == 0);
   CHECK(reinterpret_cast<std::uintptr_t>(b->data()) % 16 == 0);
   REQUIRE(pack.Find("empty"));
   CHECK(pack.Find("empty")->empty());
   CHECK_FALSE(pack.Find("c.spv"));
   CHECK_FALSE(pack.Find(""));
   CHECK_FALSE(pack.Find("a"));

   // Moving keeps the data where it is.
   pk::PackFile original(path);
   const pk::PackFile moved(std::move(original));
   CHECK(AsText(*moved.Find("b.spv")) == "second");
}


TEST_CASE("An empty pack has no entries", "[core][pack]") {
   const TemporaryDirectory directory("PackFileEmpty");
   const std::filesystem::path path = directory.GetPath() / "Empty.pak";
   pk::WritePackFile(path, {});

   const pk::PackFile pack(path);
   CHECK(pack.GetEntryCount() == 0);
   CHECK_FALSE(pack.Find("anything"));
}


TEST_CASE("A pack is not written with two files of one name, or a missing file", "[core][pack]") {
   const TemporaryDirectory directory("PackFileWriteErrors");
   const std::filesystem::path root = directory.GetPath();
   const std::filesystem::path file = WriteText(root / "a.txt", "a");
   const std::filesystem::path path = root / "Test.pak";

   CHECK_THROWS_AS(pk::WritePackFile(path, {{.name = "a", .file = file}, {.name = "a", .file = file}}), std::runtime_error);
   CHECK_THROWS_AS(pk::WritePackFile(path, {{.name = "a", .file = file}, {.name = "b", .file = root / "Missing.txt"}}), std::runtime_error);
   CHECK_FALSE(std::filesystem::exists(path));
   CHECK_FALSE(std::filesystem::exists(root / "Test.pak.tmp"));
}


TEST_CASE("A pack that is not one, or is corrupt, is refused when it is opened", "[core][pack]") {
   const TemporaryDirectory directory("PackFileCorrupt");
   const std::filesystem::path root = directory.GetPath();
   const std::filesystem::path path = root / "Test.pak";
   const auto writePack = [&] {
      pk::WritePackFile(path, {
                                 {.name = "a", .file = WriteText(root / "a.txt", "first")},
                                 {.name = "b", .file = WriteText(root / "b.txt", "second")},
                              });
   };
   // Where the parts of the header and the first entry of the table of contents are (see
   // PackFile.h).
   constexpr std::size_t versionOffset = 8;
   constexpr std::size_t countOffset = 12;
   constexpr std::size_t namesSizeOffset = 16;
   constexpr std::size_t firstEntry = 24;
   constexpr std::size_t secondEntry = 48;

   CHECK_THROWS_AS(pk::PackFile(root / "Missing.pak"), std::runtime_error);
   CHECK_THROWS_AS(pk::PackFile(WriteText(root / "Text.pak", "not a pack at all, but long enough")), std::runtime_error);
   CHECK_THROWS_AS(pk::PackFile(WriteText(root / "Short.pak", "PKZL")), std::runtime_error);
   CHECK_THROWS_AS(pk::PackFile(WriteText(root / "Zero.pak", "")), std::runtime_error);

   writePack();
   REQUIRE_NOTHROW(pk::PackFile(path));

   SECTION("from a future version") {
      Patch(path, versionOffset, uint32_t{2});
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
   }
   SECTION("with more entries than its table holds") {
      Patch(path, countOffset, uint32_t{0x7fffffff});
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
   }
   SECTION("with more names than the file holds") {
      Patch(path, namesSizeOffset, uint64_t{1} << 40);
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
   }
   SECTION("with data past its end") {
      Patch(path, firstEntry, uint64_t{1} << 40);
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
      writePack();
      // A size that would wrap around added to the offset.
      Patch(path, firstEntry + 8, ~uint64_t{0});
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
   }
   SECTION("with a name outside the names") {
      Patch(path, secondEntry + 16, uint32_t{100});
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
   }
   SECTION("truncated") {
      std::vector<std::byte> bytes = pk::Filesystem::ReadBinaryFile(path);
      bytes.resize(bytes.size() - 1);
      pk::Filesystem::WriteFile(path, bytes);
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
   }
   SECTION("not sorted") {
      // Both names are one byte long, so swapping their offsets swaps the names.
      Patch(path, firstEntry + 16, uint32_t{1});
      Patch(path, secondEntry + 16, uint32_t{0});
      CHECK_THROWS_AS(pk::PackFile(path), std::runtime_error);
   }
}
