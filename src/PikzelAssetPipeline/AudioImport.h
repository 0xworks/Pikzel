#pragma once

#include "Pikzel/Audio/AudioClip.h"

#include <cstddef>
#include <cstdint>
#include <span>

// Decoding sound files into audio clips, for the asset compiler.
namespace Pikzel {

// Decodes a WAV, FLAC or MP3 file held in memory into a clip at sampleRate, with miniaudio's
// decoders. A mono file stays mono and a stereo file stereo; a file with more channels is mixed
// down to stereo. Throws std::runtime_error if the data is not a file of those formats, or is
// empty.
//
// Converting the rate here, once, means the mixer never has to (see AudioClip.h). miniaudio's
// converter filters as it resamples, which the mixer's per-voice interpolation does not.
AudioClip DecodeAudio(std::span<const std::byte> data, uint32_t sampleRate);

}
