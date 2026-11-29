#include "Pikzel/Audio/AudioDevice.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/Log.h"

#include <miniaudio.h>

#include <format>
#include <span>
#include <stdexcept>

namespace Pikzel {

struct AudioDevice::Impl {
   ma_device device{};
};


namespace {

// Called by miniaudio on the platform's audio thread. The device was opened with the mixer's
// format, rate and channel count, so the buffer is the mixer's output exactly, and miniaudio
// converts nothing.
void
RenderCallback(ma_device* device, void* output, const void* /*input*/, const ma_uint32 frameCount) {
   auto& mixer = *static_cast<Mixer*>(device->pUserData);
   mixer.Render(std::span(static_cast<float*>(output), std::size_t{frameCount} * Mixer::ChannelCount));
}

}


AudioDevice::AudioDevice(Mixer& mixer)
: m_Impl(std::make_unique<Impl>()) {
   ma_device_config config = ma_device_config_init(ma_device_type_playback);
   config.playback.format = ma_format_f32;
   config.playback.channels = Mixer::ChannelCount;
   config.sampleRate = Mixer::SampleRate;
   config.dataCallback = RenderCallback;
   config.pUserData = &mixer;
   // The callback overwrites the whole buffer, so miniaudio need not clear it first.
   config.noPreSilencedOutputBuffer = MA_TRUE;
   // Clamping is the mixer's job (see Mixer::Render).
   config.noClip = MA_TRUE;

   if (const ma_result result = ma_device_init(nullptr, &config, &m_Impl->device); result != MA_SUCCESS) {
      throw std::runtime_error(std::format("Failed to open the audio device: {}", ma_result_description(result)));
   }
   if (const ma_result result = ma_device_start(&m_Impl->device); result != MA_SUCCESS) {
      ma_device_uninit(&m_Impl->device);
      throw std::runtime_error(std::format("Failed to start the audio device: {}", ma_result_description(result)));
   }
   PKZL_CORE_LOG_INFO("Audio device: {} ({} Hz, {} channels, {})", m_Impl->device.playback.name, m_Impl->device.sampleRate, m_Impl->device.playback.channels, ma_get_backend_name(m_Impl->device.pContext->backend));
}


AudioDevice::~AudioDevice() {
   // ma_device_uninit stops the device first, and returns once the callback can no longer run.
   ma_device_uninit(&m_Impl->device);
}

}
