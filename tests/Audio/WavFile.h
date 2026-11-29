#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

// Writes a 16-bit PCM WAV file in memory, for tests that need sound files without keeping any in
// the repository. A WAV file is a RIFF container: a "fmt " chunk describing the samples, then a
// "data" chunk holding them.
inline std::vector<std::byte>
MakeWav(const uint32_t sampleRate, const uint16_t channelCount, const std::span<const int16_t> samples) {
   std::vector<std::byte> file;
   const auto append = [&file](const auto value) {
      const std::size_t offset = file.size();
      file.resize(offset + sizeof(value));
      std::memcpy(file.data() + offset, &value, sizeof(value));
   };
   const auto appendTag = [&file](const char (&tag)[5]) {
      for (int i = 0; i < 4; ++i) {
         file.push_back(static_cast<std::byte>(tag[i]));
      }
   };
   const uint32_t dataSize = static_cast<uint32_t>(samples.size_bytes());
   appendTag("RIFF");
   append(uint32_t{36 + dataSize});
   appendTag("WAVE");
   appendTag("fmt ");
   append(uint32_t{16});
   append(uint16_t{1}); // PCM
   append(channelCount);
   append(sampleRate);
   append(uint32_t{sampleRate * channelCount * 2}); // bytes per second
   append(uint16_t(channelCount * 2));              // bytes per frame
   append(uint16_t{16});                            // bits per sample
   appendTag("data");
   append(dataSize);
   for (const int16_t sample : samples) {
      append(sample);
   }
   return file;
}
