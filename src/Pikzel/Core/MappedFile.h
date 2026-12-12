#pragma once

#include <cstddef>
#include <filesystem>
#include <span>

namespace Pikzel {

// A file mapped read-only into memory.
//
// Mapping a file asks the operating system to make its contents appear at an address range in the
// process, and to read the pages from disk as they are first touched. Nothing is read up front, no
// copy is made into a buffer of the program's own, and pages that have been read stay in the
// system's file cache, shared with any other process that maps the same file. For a large file
// that is read in pieces, by several threads, in no particular order (a pack of assets, see
// PackFile.h), that is simpler and cheaper than seeking and reading: any thread may read any part
// of the mapping at any time, without locking, as it is never written.
//
// The standard library has no way to map a file, so this is the engine's one wrapper around the
// platform's calls (CreateFileMapping and MapViewOfFile on Windows, mmap elsewhere).
//
// On Windows a mapped file cannot be deleted or replaced until it is unmapped, so the file stays
// in use for as long as the MappedFile exists.
class MappedFile {
public:
   // Maps the whole of the file at path. Throws std::runtime_error if it cannot be opened or
   // mapped. An empty file maps to an empty span.
   explicit MappedFile(const std::filesystem::path& path);
   ~MappedFile();

   MappedFile(const MappedFile&) = delete;
   MappedFile& operator=(const MappedFile&) = delete;
   // Moving keeps the mapping where it is, so spans into it stay valid.
   MappedFile(MappedFile&& other) noexcept;
   MappedFile& operator=(MappedFile&& other) noexcept;

   std::span<const std::byte> GetData() const {
      return {m_Data, m_Size};
   }

private:
   void Unmap();

   const std::byte* m_Data = nullptr;
   std::size_t m_Size = 0;
};

}
