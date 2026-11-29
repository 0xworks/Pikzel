#pragma once

#include <memory>

// The audio output device: the platform's speakers or headphones, through miniaudio.
//
// The platform asks for samples from a thread of its own, every few milliseconds, and the device
// answers by calling Mixer::Render (see Mixer.h). This is the only part of the audio subsystem
// that talks to the platform, and the only part that is optional: a program running headless
// makes no device, and the mixer simply is not rendered (see "Headless and tests" in
// docs/Audio.md).
//
// miniaudio's types are kept out of this header, as NRI's are kept out of the renderer's, so that
// the engine's headers do not include miniaudio.h.
namespace Pikzel {

class Mixer;

class AudioDevice {
public:
   // Opens the system's default output device and starts it rendering mixer, which must outlive
   // the device. Throws std::runtime_error if there is no device, or it cannot be opened, as on a
   // machine with no audio hardware; a program can carry on without sound.
   explicit AudioDevice(Mixer& mixer);
   // Stops the device, waiting for a Render in progress to return, so that the mixer can then be
   // destroyed.
   ~AudioDevice();

   AudioDevice(const AudioDevice&) = delete;
   AudioDevice& operator=(const AudioDevice&) = delete;

private:
   struct Impl;
   std::unique_ptr<Impl> m_Impl;
};

}
