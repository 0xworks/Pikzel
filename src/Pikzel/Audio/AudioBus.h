#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Buses: the groups that sounds are mixed in, each with a volume of its own, so that all the music
// can be turned down without touching every emitter that plays some.
//
// Every voice plays into one bus. Music, Effects, Voice and Interface are then added together into
// the Master, which is what is heard, so the Master's volume applies to everything. A voice may
// also play into the Master directly, for a sound that is none of the four.
//
// The set is fixed, rather than a project's to define as its collision layers are: these four are
// what games' options screens offer, and with them fixed, code and scripts can name a bus without
// looking it up, and the mixer can hold them in arrays. Buses within buses (weapons and footsteps,
// within Effects) would want a project's own, when a game needs them.
//
// A bus has two volumes, which multiply:
//
//  - The project's (AudioMix), set in the editor's Mixer panel: how the game's designer balances
//    the buses against each other.
//  - The game's (AudioSystem::SetBusVolume), set while it plays, such as by its options screen. It
//    starts at 1, so a player's slider at full is the mix as designed, and neither has to know the
//    other's value.
namespace Pikzel {

// Saved by name, in scenes and project settings. The values index arrays.
enum class AudioBus : uint32_t {
   Master,
   Music,
   Effects,
   // Speech.
   Voice,
   // The interface's own sounds, which play on while the world is paused.
   Interface,
};

inline constexpr std::size_t AudioBusCount = 5;
inline constexpr std::array<std::string_view, AudioBusCount> AudioBusNames = {"Master", "Music", "Effects", "Voice", "Interface"};

constexpr std::size_t
GetBusIndex(const AudioBus bus) {
   return static_cast<std::size_t>(bus);
}

// The highest volume a project can give a bus: 4 is 12 dB louder than recorded.
inline constexpr float MaxAudioBusVolume = 4.0f;

// The project's volume for each bus (see above), kept in its settings (see Asset/ProjectSettings.h).
struct AudioMix {
   // Linear factors, by bus: 1 leaves the bus as its voices play it.
   std::array<float, AudioBusCount> volumes = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};

   bool operator==(const AudioMix&) const = default;
};

}
