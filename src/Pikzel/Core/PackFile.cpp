#include "Pikzel/Core/PackFile.h"
#include "Pikzel/Core/BinaryStream.h"
#include "Pikzel/Core/Filesystem.h"

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace Pikzel {

namespace {

constexpr std::array<char, 8> s_Magic = {'P', 'K', 'Z', 'L', 'P', 'A', 'C', 'K'};
constexpr uint32_t s_Version = 1;
constexpr uint64_t s_HeaderSize = 24;
constexpr uint64_t s_EntrySize = 24;
constexpr uint64_t s_DataAlignment = 16;


uint64_t
AlignUp(const uint64_t value, const uint64_t alignment) {
   return (value + alignment - 1) / alignment * alignment;
}


// An entry of the table of contents, as it is in the file.
struct TableEntry {
   uint64_t offset = 0;
   uint64_t size = 0;
   uint32_t nameOffset = 0;
   uint32_t nameSize = 0;
};


// The header, table of contents and names of a pack of entries, which must be sorted, with their
// data's sizes. Fills in each entry's offset.
std::vector<std::byte>
WriteContents(const std::vector<PackFileEntry>& entries, std::vector<TableEntry>& table) {
   uint64_t namesSize = 0;
   for (std::size_t i = 0; i < entries.size(); ++i) {
      table[i].nameOffset = static_cast<uint32_t>(namesSize);
      table[i].nameSize = static_cast<uint32_t>(entries[i].name.size());
      namesSize += entries[i].name.size();
      if (namesSize > std::numeric_limits<uint32_t>::max()) {
         throw std::runtime_error("The entries' names are too long for a pack");
      }
   }
   uint64_t offset = s_HeaderSize + s_EntrySize * entries.size() + namesSize;
   for (TableEntry& entry : table) {
      offset = AlignUp(offset, s_DataAlignment);
      entry.offset = offset;
      offset += entry.size;
   }

   BinaryWriter writer;
   writer.WriteBytes(std::as_bytes(std::span(s_Magic)));
   writer.Write(s_Version);
   writer.Write(static_cast<uint32_t>(entries.size()));
   writer.Write(namesSize);
   for (const TableEntry& entry : table) {
      writer.Write(entry.offset);
      writer.Write(entry.size);
      writer.Write(entry.nameOffset);
      writer.Write(entry.nameSize);
   }
   for (const PackFileEntry& entry : entries) {
      writer.WriteBytes(std::as_bytes(std::span(entry.name)));
   }
   return writer.TakeData();
}


void
WritePadding(std::ofstream& file, const uint64_t from, const uint64_t to) {
   constexpr std::array<char, s_DataAlignment> zeros{};
   file.write(zeros.data(), static_cast<std::streamsize>(to - from));
}

}


void
WritePackFile(const std::filesystem::path& path, std::vector<PackFileEntry> entries) {
   if (entries.size() > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error("Too many entries for a pack");
   }
   std::ranges::sort(entries, {}, &PackFileEntry::name);
   if (const auto duplicate = std::ranges::adjacent_find(entries, {}, &PackFileEntry::name); duplicate != entries.end()) {
      throw std::runtime_error(std::format("Two files would be named '{}' in the pack '{}'", duplicate->name, Filesystem::ToUtf8(path)));
   }

   // The table of contents comes first and holds every entry's size, so the sizes are found before
   // anything is read. Each file is then read in turn, so that only one is ever in memory.
   std::vector<TableEntry> table(entries.size());
   for (std::size_t i = 0; i < entries.size(); ++i) {
      std::error_code error;
      table[i].size = std::filesystem::file_size(entries[i].file, error);
      if (error) {
         throw std::runtime_error(std::format("Failed to read '{}' for the pack '{}': {}", Filesystem::ToUtf8(entries[i].file), Filesystem::ToUtf8(path), error.message()));
      }
   }
   const std::vector<std::byte> contents = WriteContents(entries, table);

   std::filesystem::path temporaryPath = path;
   temporaryPath += ".tmp";
   try {
      std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
      if (!file) {
         throw std::runtime_error(std::format("Failed to create '{}'", Filesystem::ToUtf8(temporaryPath)));
      }
      file.write(reinterpret_cast<const char*>(contents.data()), static_cast<std::streamsize>(contents.size()));
      uint64_t position = contents.size();
      for (std::size_t i = 0; i < entries.size(); ++i) {
         WritePadding(file, position, table[i].offset);
         const std::vector<std::byte> data = Filesystem::ReadBinaryFile(entries[i].file);
         if (data.size() != table[i].size) {
            throw std::runtime_error(std::format("'{}' changed while it was being packed", Filesystem::ToUtf8(entries[i].file)));
         }
         file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
         position = table[i].offset + table[i].size;
      }
      // Closing flushes, and a failed flush is a failed write, so it is checked too.
      file.close();
      if (!file) {
         throw std::runtime_error(std::format("Failed to write '{}'", Filesystem::ToUtf8(temporaryPath)));
      }
      std::error_code error;
      std::filesystem::rename(temporaryPath, path, error);
      if (error) {
         throw std::runtime_error(std::format("Failed to replace '{}': {}", Filesystem::ToUtf8(path), error.message()));
      }
   } catch (...) {
      std::error_code ignored;
      std::filesystem::remove(temporaryPath, ignored);
      throw;
   }
}


PackFile::PackFile(const std::filesystem::path& path)
: m_Path(path)
, m_File(path) {
   try {
      const std::span<const std::byte> data = m_File.GetData();
      BinaryReader reader(data);
      if (!std::ranges::equal(reader.ReadBytes(s_Magic.size()), std::as_bytes(std::span(s_Magic)))) {
         throw std::runtime_error("it is not a pack");
      }
      if (const uint32_t version = reader.Read<uint32_t>(); version != s_Version) {
         throw std::runtime_error(std::format("version {} is not supported (this engine reads version {})", version, s_Version));
      }
      const uint32_t entryCount = reader.Read<uint32_t>();
      const uint64_t namesSize = reader.Read<uint64_t>();
      // Checked before anything is allocated, so that a corrupt count cannot ask for gigabytes.
      if (entryCount > reader.GetRemainingSize() / s_EntrySize) {
         throw std::runtime_error("it is truncated: its table of contents is cut short");
      }
      std::vector<TableEntry> table(entryCount);
      for (TableEntry& entry : table) {
         entry.offset = reader.Read<uint64_t>();
         entry.size = reader.Read<uint64_t>();
         entry.nameOffset = reader.Read<uint32_t>();
         entry.nameSize = reader.Read<uint32_t>();
      }
      if (namesSize > reader.GetRemainingSize()) {
         throw std::runtime_error("it is truncated: its names are cut short");
      }
      const std::span<const std::byte> names = reader.ReadBytes(static_cast<std::size_t>(namesSize));

      m_Entries.reserve(entryCount);
      for (const TableEntry& entry : table) {
         if (uint64_t{entry.nameOffset} + entry.nameSize > namesSize) {
            throw std::runtime_error("an entry's name is outside the names");
         }
         if (entry.offset > data.size() || entry.size > data.size() - entry.offset) {
            throw std::runtime_error("an entry's data is outside the file (is it truncated?)");
         }
         const std::string_view name(reinterpret_cast<const char*>(names.data()) + entry.nameOffset, entry.nameSize);
         // Sorted and unique, which is what makes Find's binary search correct.
         if (!m_Entries.empty() && m_Entries.back().name >= name) {
            throw std::runtime_error("its table of contents is not sorted by name");
         }
         m_Entries.push_back({.name = name, .data = data.subspan(static_cast<std::size_t>(entry.offset), static_cast<std::size_t>(entry.size))});
      }
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the pack '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


std::optional<std::span<const std::byte>>
PackFile::Find(const std::string_view name) const {
   const auto found = std::ranges::lower_bound(m_Entries, name, {}, &Entry::name);
   if (found == m_Entries.end() || found->name != name) {
      return std::nullopt;
   }
   return found->data;
}


std::size_t
PackFile::GetEntryCount() const {
   return m_Entries.size();
}


std::string_view
PackFile::GetEntryName(const std::size_t index) const {
   return m_Entries[index].name;
}


const std::filesystem::path&
PackFile::GetPath() const {
   return m_Path;
}

}
