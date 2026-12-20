#pragma once

#include "Pikzel/Audio/AudioBus.h"
#include "PikzelEd/Panels/Panel.h"

#include <array>
#include <functional>

namespace Pikzel {

class AudioSystem;
class Mixer;

// The game's sound as it plays: each bus's volume and level (see Audio/AudioBus.h), and the voices
// playing, with what each is, where it comes from, and whether it can be heard.
//
// The volumes are the project's, so edits are not recorded for undo: each is handed to the editor
// (the onChange given to the constructor), which has the scene use it at once and, when the drag
// ends, saves the project's settings. Muting is for listening while working, and is not saved: it
// is the game's own mute, which a script may also set, and is forgotten when play stops.
class MixerPanel final : public Panel {
public:
   // isFinished is false while a volume is being dragged, and true when it is let go.
   using ChangeFunction = std::function<void(const AudioMix& mix, bool isFinished)>;

   // All must outlive the panel. mix is the project's.
   MixerPanel(AudioSystem& audio, Mixer& mixer, const AudioMix& mix, ChangeFunction onChange);

protected:
   void OnImGui(EditorContext& context) override;

private:
   void DrawBuses(bool isPlaying);
   void DrawVoices(EditorContext& context);

   AudioSystem& m_Audio;
   Mixer& m_Mixer;
   const AudioMix& m_Mix;
   ChangeFunction m_OnChange;
   // What the meters show, left and right, in decibels: the mixer's peaks, falling back slowly.
   std::array<std::array<float, 2>, AudioBusCount> m_Levels;
};

}
