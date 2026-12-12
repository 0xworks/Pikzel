#pragma once

#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/UI/UiDrawList.h"

#include <string>

namespace Pikzel {

// What the player shows while a game loads: the game's name over a bar that sweeps back and forth
// to show that something is happening, and, discreetly in the bottom right corner, the Pikzel mark
// with "Made with Pikzel Engine".
//
// It is drawn with the game UI's renderer (see Renderer/UiRenderer.h), from a draw list of its own
// rather than through a UiContext: it has no widgets and no input, only a handful of shapes and
// two lines of text, placed directly in pixels. Its text is in the engine's default font, which
// every game has (see UI/DefaultFont.h). The mark is drawn from its geometry, as polygons, as the
// editor draws it (see docs/branding/README.md), so it is sharp at any size and needs no image.
//
// The bar does not show how much is left: the scene renderer only finds out which materials and
// textures a scene needs as it loads the meshes that use them, so the total grows as loading goes
// on, and a bar measuring it would jump backwards.
class LoadingScreen {
public:
   // title is the game's name, as its window shows it.
   LoadingScreen(AssetManager& assets, std::string title);

   // The colour to clear the target to beneath the screen.
   static Color GetBackgroundColor();

   // Lays the screen out for a target of width by height pixels, at time seconds since it was
   // first shown (which moves the bar), with everything but the background faded to opacity.
   // The list is valid until the next call.
   const UiDrawList& Draw(float width, float height, float time, float opacity);

private:
   std::string m_Title;
   // Null, or failed, if the default font could not be loaded: then the screen has no text.
   AssetHandle<FontAsset> m_Font;
   UiDrawList m_DrawList;
};

}
