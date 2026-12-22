#include "PikzelAssetPipeline/AudioImport.h"

#include <miniaudio.h>

#include <algorithm>
#include <format>
#include <stdexcept>

namespace Pikzel {

AudioClip
DecodeAudio(const std::span<const std::byte> data, const uint32_t sampleRate) {
   if (data.empty()) {
      throw std::runtime_error("The file is empty");
   }

   // Opened once with the file's own format, to find how many channels it has, so that the clip
   // keeps a mono file mono: spatial sounds are mono (see docs/Audio.md), and a mono clip is half
   // the size.
   ma_decoder probe;
   if (const ma_result result = ma_decoder_init_memory(data.data(), data.size(), nullptr, &probe); result != MA_SUCCESS) {
      throw std::runtime_error(std::format("Not a WAV, FLAC or MP3 file that can be decoded ({})", ma_result_description(result)));
   }
   const ma_uint32 sourceChannels = probe.outputChannels;
   ma_decoder_uninit(&probe);

   // Then again, asking miniaudio to convert to 16-bit samples, the mixer's rate, and at most two
   // channels as it decodes.
   AudioClip clip{.sampleRate = sampleRate, .channelCount = std::min<uint32_t>(sourceChannels, 2)};
   const ma_decoder_config config = ma_decoder_config_init(ma_format_s16, clip.channelCount, sampleRate);
   ma_decoder decoder;
   if (const ma_result result = ma_decoder_init_memory(data.data(), data.size(), &config, &decoder); result != MA_SUCCESS) {
      throw std::runtime_error(std::format("Failed to decode the file ({})", ma_result_description(result)));
   }

   // The length is not known in advance for every format (an MP3 without a header saying so), so
   // the file is read in blocks until it ends.
   constexpr ma_uint64 blockFrames = 4096;
   ma_result result = MA_SUCCESS;
   while (true) {
      const std::size_t start = clip.samples.size();
      clip.samples.resize(start + blockFrames * clip.channelCount);
      ma_uint64 framesRead = 0;
      result = ma_decoder_read_pcm_frames(&decoder, clip.samples.data() + start, blockFrames, &framesRead);
      clip.samples.resize(start + framesRead * clip.channelCount);
      if (result != MA_SUCCESS || framesRead < blockFrames) {
         break;
      }
   }
   ma_decoder_uninit(&decoder);

   if (result != MA_SUCCESS && result != MA_AT_END) {
      throw std::runtime_error(std::format("Failed to decode the file ({})", ma_result_description(result)));
   }
   if (clip.samples.empty()) {
      throw std::runtime_error("The file holds no sound");
   }
   clip.samples.shrink_to_fit();
   return clip;
}

}
