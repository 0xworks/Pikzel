#pragma once

#include "Pikzel/Asset/Image.h"
#include "Pikzel/Renderer/AutoExposure.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Renderer/UiRenderer.h"

#include <rtm/vector4f.h>

#include <cstdint>
#include <optional>

namespace Pikzel {

class AssetManager;
class World;

struct ScreenshotSettings {
   uint32_t width = 1280;
   uint32_t height = 720;
};

// Where to take a screenshot from, in place of the game's own camera.
struct ScreenshotCamera {
   rtm::vector4f position = rtm::vector_zero();
   rtm::vector4f target = rtm::vector_zero();
};

// Draws pictures of a running world as the player shows it, its UI included, with no window: into a
// texture, which is read back. It needs a GPU, so it is made only for a run that takes screenshots.
//
// A picture is whole, and depends only on the world as it is, not on which frames were drawn before
// it, since usually none were:
//
//  - What the scene and the UI use is loaded and waited for, where the player lets it stream in.
//  - Automatic exposure is measured afresh. The scene is drawn twice, the second time with the
//    exposure measured from the first, so a picture shows a scene as eyes used to it see it, where
//    the player's would still be adapting after a sudden change of light.
class ScreenshotRenderer {
public:
   // Throws std::runtime_error if there is no GPU to draw with. assets must outlive the renderer.
   ScreenshotRenderer(AssetManager& assets, const ScreenshotSettings& settings);

   ScreenshotRenderer(const ScreenshotRenderer&) = delete;
   ScreenshotRenderer& operator=(const ScreenshotRenderer&) = delete;

   // Draws world as it is after an Update, from its active camera, or from camera if given. A given
   // camera keeps the active one's lens and exposure. An RGBA8 image, sRGB, one mip level.
   ImageData Capture(const World& world, const std::optional<ScreenshotCamera>& camera = std::nullopt);

   // Lets go of the last scene's assets, for when the world has changed to another.
   void ReleaseAssets();

private:
   AssetManager& m_Assets;
   ScreenshotSettings m_Settings;
   // Before everything made from it.
   GraphicsDevice m_Device;
   SceneRenderer m_SceneRenderer;
   UiRenderer m_UiRenderer;
   AutoExposure m_AutoExposure;
   Texture m_ColorTexture;
   Texture m_DepthTexture;
   uint32_t m_RowPitch = 0;
   Buffer m_ReadbackBuffer;
};

}
