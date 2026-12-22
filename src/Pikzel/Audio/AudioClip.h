#pragma once

#include <cstdint>
#include <vector>

// A recorded sound, ready for the mixer to play: decoded samples at the mixer's rate.
//
// Source files come in many formats, rates and channel layouts. The asset compiler decodes them
// (see PikzelAssetPipeline/AudioImport.h) into this one form, so that playing a clip is reading memory: no
// decoding, and no rate conversion, on the audio thread. Converting to the mixer's rate when
// compiling means the mixer only ever resamples to change pitch.
//
// Samples are 16-bit integers, interleaved by channel (left, right, left, right... for stereo).
// 16 bits is what almost all recordings are delivered at, and half the size of the mixer's 32-bit
// floats, which matters for clips that stay in memory. The mixer converts them as it reads them.
// Long sounds such as music will be streamed in a compressed form instead (see docs/Audio.md).
namespace Pikzel {

struct AudioClip {
   // The mixer's rate (Mixer::SampleRate) for a compiled clip.
   uint32_t sampleRate = 48000;
   // 1 (mono) or 2 (stereo). Sources with more channels are mixed down to stereo when compiled.
   uint32_t channelCount = 1;
   // channelCount samples per frame, interleaved.
   std::vector<int16_t> samples;

   uint64_t GetFrameCount() const {
      return channelCount != 0 ? samples.size() / channelCount : 0;
   }
};

}
