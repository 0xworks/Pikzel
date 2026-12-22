#pragma once

#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/UI/UiDrawList.h"

#include <cstdint>
#include <string>

namespace Pikzel {

struct InputFrame;

// The player's frame rate counter: frames a second, and the average and longest frame time, in the
// top left corner over the game's UI. Hidden until Ctrl+Shift+F11 is pressed, a combination
// unlikely to be one of a game's own controls, so that any game's performance can be read on any
// machine, with no profiler.
//
// The numbers are for the last half second, and change that often: every frame they would be too
// quick to read. The longest frame is there because an average hides a stutter.
class FrameRateCounter {
public:
   explicit FrameRateCounter(AssetManager& assets);

   // Counts a frame that took deltaTime seconds, and shows or hides the counter if its keys were
   // pressed in input. Frames are counted while it is hidden too, so it has numbers at once.
   void Update(const InputFrame& input, float deltaTime);

   bool IsVisible() const;

   // Adds the counter to drawList, for a target height pixels tall.
   void Draw(UiDrawList& drawList, float height) const;

private:
   // Null, or failed, if the default font could not be loaded: then nothing is drawn.
   AssetHandle<FontAsset> m_Font;
   bool m_IsVisible = false;
   std::string m_Text;

   // The frames since the text last changed.
   uint32_t m_FrameCount = 0;
   float m_Time = 0.0f;
   float m_LongestFrame = 0.0f;
};

}
