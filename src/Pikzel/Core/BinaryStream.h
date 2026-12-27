#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Writing and reading simple binary data: the building blocks of the engine's compiled
// file formats (see Asset/AssetFile.h).
//
// Values are copied as their bytes in memory, so files are only portable between machines
// with the same byte order and the same layout for the types written. Every platform the
// engine targets is little-endian, which the static_assert below checks, and only
// fixed-size arithmetic types and structs of them should be written. Structs with padding
// would write whatever happens to be in the padding, so formats write fields one at a time
// unless a struct is known to have none (such as MeshVertex).
namespace Pikzel {

static_assert(std::endian::native == std::endian::little, "Binary formats assume a little-endian machine");

// Appends values to a growing byte buffer.
class BinaryWriter {
public:
   template<typename T>
   void Write(const T& value) {
      static_assert(std::is_trivially_copyable_v<T>);
      WriteBytes(std::as_bytes(std::span(&value, 1)));
   }

   void WriteBytes(std::span<const std::byte> bytes);

   // A 32-bit length followed by the characters (UTF-8, not null terminated).
   void WriteString(std::string_view text);

   // A 32-bit element count followed by the elements' bytes.
   template<typename T>
   void WriteVector(const std::vector<T>& values) {
      static_assert(std::is_trivially_copyable_v<T>);
      WriteCount(values.size());
      WriteBytes(std::as_bytes(std::span(values)));
   }

   void WriteCount(std::size_t count);

   const std::vector<std::byte>& GetData() const;
   std::vector<std::byte> TakeData();

private:
   std::vector<std::byte> m_Data;
};


// Reads values back from bytes written by BinaryWriter, in the same order.
//
// Every read checks that the data holds enough bytes and throws std::runtime_error if it
// does not, so a truncated or corrupt file is reported as an error rather than read past
// its end. Counts are also checked against the bytes remaining before anything is
// allocated, so a corrupt count cannot ask for gigabytes of memory.
class BinaryReader {
public:
   explicit BinaryReader(std::span<const std::byte> data);

   template<typename T>
   T Read() {
      static_assert(std::is_trivially_copyable_v<T>);
      T value;
      std::memcpy(&value, ReadBytes(sizeof(T)).data(), sizeof(T));
      return value;
   }

   std::span<const std::byte> ReadBytes(std::size_t size);

   std::string ReadString();

   template<typename T>
   std::vector<T> ReadVector() {
      static_assert(std::is_trivially_copyable_v<T>);
      const uint32_t count = ReadCount(sizeof(T));
      std::vector<T> values(count);
      const std::span<const std::byte> bytes = ReadBytes(std::size_t{count} * sizeof(T));
      // An empty vector's data() may be null, which memcpy does not allow even for no bytes.
      if (!values.empty()) {
         std::memcpy(values.data(), bytes.data(), bytes.size());
      }
      return values;
   }

   // Reads a count written by WriteCount, checking that count elements of elementSize bytes
   // each could still follow.
   uint32_t ReadCount(std::size_t elementSize);

   bool IsAtEnd() const;
   std::size_t GetRemainingSize() const;

private:
   std::span<const std::byte> m_Data;
   std::size_t m_Position = 0;
};

}
