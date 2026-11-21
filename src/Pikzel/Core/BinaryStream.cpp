#include "Pikzel/Core/BinaryStream.h"

#include <format>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Pikzel {

void
BinaryWriter::WriteBytes(const std::span<const std::byte> bytes) {
   m_Data.insert(m_Data.end(), bytes.begin(), bytes.end());
}


void
BinaryWriter::WriteString(const std::string_view text) {
   WriteCount(text.size());
   WriteBytes(std::as_bytes(std::span(text)));
}


void
BinaryWriter::WriteCount(const std::size_t count) {
   if (count > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error(std::format("Too many elements to write: {}", count));
   }
   Write(static_cast<uint32_t>(count));
}


const std::vector<std::byte>&
BinaryWriter::GetData() const {
   return m_Data;
}


std::vector<std::byte>
BinaryWriter::TakeData() {
   return std::exchange(m_Data, {});
}


BinaryReader::BinaryReader(const std::span<const std::byte> data)
: m_Data(data) {}


std::span<const std::byte>
BinaryReader::ReadBytes(const std::size_t size) {
   if (size > GetRemainingSize()) {
      throw std::runtime_error(std::format("Unexpected end of data: needed {} bytes at offset {}, but only {} remain", size, m_Position, GetRemainingSize()));
   }
   const std::span<const std::byte> bytes = m_Data.subspan(m_Position, size);
   m_Position += size;
   return bytes;
}


std::string
BinaryReader::ReadString() {
   const uint32_t length = ReadCount(1);
   const std::span<const std::byte> bytes = ReadBytes(length);
   return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}


uint32_t
BinaryReader::ReadCount(const std::size_t elementSize) {
   const auto count = Read<uint32_t>();
   if (elementSize != 0 && count > GetRemainingSize() / elementSize) {
      throw std::runtime_error(std::format("Corrupt data: a count of {} elements of {} bytes at offset {}, but only {} bytes remain", count, elementSize, m_Position, GetRemainingSize()));
   }
   return count;
}


bool
BinaryReader::IsAtEnd() const {
   return m_Position == m_Data.size();
}


std::size_t
BinaryReader::GetRemainingSize() const {
   return m_Data.size() - m_Position;
}

}
