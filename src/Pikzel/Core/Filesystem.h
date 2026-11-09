#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Small filesystem helpers that the standard library does not provide directly.
namespace Pikzel::Filesystem {

// Returns the directory containing the running executable.
//
// Files produced by the build (such as compiled shaders) are placed next to the
// executable, so they are located relative to it rather than to the current working
// directory, which depends on how the program was launched.
std::filesystem::path GetExecutableDirectory();

// Reads an entire file into memory. Throws std::runtime_error if the file cannot be read.
std::vector<std::byte> ReadBinaryFile(const std::filesystem::path& path);

// Writes contents to a file, replacing it if it exists. Throws std::runtime_error if the
// file cannot be written.
//
// The contents are written to a temporary file next to the destination, which is then
// renamed over it. A rename within a directory replaces the file in one step, so if writing
// fails part way (a full disk, a crash), the existing file is left as it was rather than
// truncated. That matters for files people save their work in, such as scenes.
void WriteFile(const std::filesystem::path& path, std::span<const std::byte> contents);


// A path as UTF-8 text, for showing to people, logging, and writing to text files.
// path::string() would convert to the system's narrow encoding instead, which on Windows
// is often not UTF-8, and cannot represent every file name.
std::string ToUtf8(const std::filesystem::path& path);

// A path from UTF-8 text, the reverse of ToUtf8.
std::filesystem::path FromUtf8(std::string_view text);

}
