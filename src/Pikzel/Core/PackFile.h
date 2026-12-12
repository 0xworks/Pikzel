#pragma once

#include "Pikzel/Core/MappedFile.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Packing many files into one, for shipping.
//
// A packaged game's compiled assets, and the player's shaders, are each one pack file rather than
// a folder of hundreds of small ones (see docs/Player.md). Opening a file is one of the slower
// things a game does when it loads: the operating system checks the path and permissions every
// time, and on Windows an antivirus scanner may inspect the file before the open returns. A pack
// is opened once, when the game starts, and after that finding a file in it is a binary search in
// memory.
//
// The format
// ----------
// All numbers are little-endian (see Core/BinaryStream.h):
//
//    Header, 24 bytes
//       char[8]   magic "PKZLPACK"
//       uint32    format version (1)
//       uint32    entry count
//       uint64    size of the names, in bytes
//    Table of contents, 24 bytes an entry, sorted by name
//       uint64    offset of the entry's data, from the start of the file
//       uint64    size of the entry's data
//       uint32    offset of the entry's name, from the start of the names
//       uint32    size of the entry's name
//    Names: UTF-8, one after another, without terminators
//    Data: each entry's bytes, starting at a multiple of 16 bytes from the start of the file
//
// The table is sorted by name, compared byte by byte, so finding an entry needs no hash table: a
// binary search of the table as it is. Names are unique.
//
// Entries are stored as they were, uncompressed. Each starts 16-byte aligned, so data read in place
// from the mapping is aligned for any type the engine reads from it. What is in an entry is no
// business of the pack's: the engine's compiled asset files already carry their own header, type
// and version (see Asset/AssetFile.h), which are checked as they are read, wherever they are read
// from.
//
// Reading
// -------
// A PackFile maps the file into memory (see MappedFile.h) and reads the header and table of
// contents. Entries are spans into the mapping, read by the operating system as they are touched,
// so opening even a large pack reads almost nothing. A PackFile never changes once opened, so any
// number of threads may look up and read entries at once.
//
// Every offset and size in the header and table is checked when the pack is opened, against the
// file's size, so that a truncated or corrupt pack is refused there rather than read out of
// bounds later.

namespace Pikzel {

// One file to put in a pack: its name in the pack, and the file on disk to read it from.
struct PackFileEntry {
   std::string name;
   std::filesystem::path file;
};

// Writes a pack holding entries, in any order, to path, replacing any file there. The pack is
// written to a temporary file beside path and renamed over it, so a failure part way leaves no
// half-written pack behind. Throws std::runtime_error if two entries have the same name, or a file
// cannot be read, or the pack cannot be written.
void WritePackFile(const std::filesystem::path& path, std::vector<PackFileEntry> entries);


class PackFile {
public:
   // Opens the pack at path. Throws std::runtime_error, with the reason, if it cannot be read or is
   // not a pack of this version, or is truncated or corrupt.
   explicit PackFile(const std::filesystem::path& path);

   // Entries are spans into the mapping, which a move keeps where it is.
   PackFile(PackFile&&) noexcept = default;
   PackFile& operator=(PackFile&&) noexcept = default;

   // The data of the entry named name, valid for as long as the pack exists, or nothing if the pack
   // has no such entry.
   std::optional<std::span<const std::byte>> Find(std::string_view name) const;

   // The entries' names, in order.
   std::size_t GetEntryCount() const;
   std::string_view GetEntryName(std::size_t index) const;

   const std::filesystem::path& GetPath() const;

private:
   struct Entry {
      std::string_view name;
      std::span<const std::byte> data;
   };

   std::filesystem::path m_Path;
   MappedFile m_File;
   // Sorted by name, as in the file.
   std::vector<Entry> m_Entries;
};

}
