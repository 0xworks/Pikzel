#include "PikzelRun/ScreenshotRenderer.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/RenderQuality.h"
#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/UiContext.h"
#include "Pikzel/UI/UiDrawList.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <exception>
#include <vector>

namespace Pikzel {

namespace {

constexpr Format s_ColorFormat = Format::RGBA8Srgb;
constexpr Format s_DepthFormat = Format::D32Float;
constexpr uint32_t s_BytesPerTexel = 4;
// Each drawing is waited for before the next, so there is only ever one.
constexpr uint32_t s_FramesInFlight = 1;

// Shown where there is no camera to draw the scene from, as in the player.
const Color s_NoCameraColor = Color::FromSrgb(0.05f, 0.05f, 0.06f);


uint32_t
GetRowPitch(const GraphicsDevice& device, const uint32_t width) {
   const uint32_t alignment = device.GetTextureCopyRowAlignment();
   return (width * s_BytesPerTexel + alignment - 1) / alignment * alignment;
}


// Waits until the fonts and textures the UI draws with have loaded: the UI renderer leaves out what
// is still loading. One that fails is left for it to report.
void
LoadUiAssets(AssetManager& assets, const UiDrawList& drawList, std::vector<AssetHandle<FontAsset>>& fonts, std::vector<AssetHandle<TextureAsset>>& textures) {
   const auto wait = [](const auto& handle) {
      try {
         handle.Wait();
      } catch (const std::exception&) {
      }
   };
   for (const UiDrawCommand& command : drawList.GetCommands()) {
      if (command.source == UiTextureSource::Font) {
         wait(fonts.emplace_back(assets.Load<FontAsset>(command.asset)));
      } else if (command.source != UiTextureSource::White) {
         wait(textures.emplace_back(assets.Load<TextureAsset>(command.asset)));
      }
   }
}


void
PlaceView(SceneView& view, const ScreenshotCamera& camera) {
   const rtm::vector4f forward = rtm::vector_normalize3(rtm::vector_sub(camera.target, camera.position));
   // Looking straight down or up, for a plan of a level, the usual up says nothing about which way
   // round the picture is, so -Z is up it.
   const bool isVertical = std::abs(static_cast<float>(rtm::vector_get_y(forward))) > 0.999f;
   view.viewMatrix = CreateLookAtMatrix(camera.position, camera.target, isVertical ? rtm::vector_set(0.0f, 0.0f, -1.0f) : rtm::vector_set(0.0f, 1.0f, 0.0f));
   view.position = camera.position;
   view.forward = forward;
}

}


ScreenshotRenderer::ScreenshotRenderer(AssetManager& assets, const ScreenshotSettings& settings)
: m_Assets(assets)
, m_Settings(settings)
, m_SceneRenderer(m_Device, assets, {.colorFormat = s_ColorFormat, .depthFormat = s_DepthFormat, .framesInFlight = s_FramesInFlight})
, m_UiRenderer(m_Device, assets, s_ColorFormat, s_FramesInFlight)
, m_AutoExposure(m_Device, s_FramesInFlight)
, m_ColorTexture(m_Device, {.width = settings.width, .height = settings.height, .format = s_ColorFormat, .usage = TextureUsage::ColorAttachment})
, m_DepthTexture(m_Device, {.width = settings.width, .height = settings.height, .format = s_DepthFormat, .usage = TextureUsage::DepthAttachment})
, m_RowPitch(GetRowPitch(m_Device, settings.width))
, m_ReadbackBuffer(m_Device, BufferSettings{.size = static_cast<uint64_t>(m_RowPitch) * settings.height, .isHostReadable = true}) {
}


ImageData
ScreenshotRenderer::Capture(const World& world, const std::optional<ScreenshotCamera>& camera) {
   const Scene& scene = world.GetScene();
   const RenderQualitySettings quality = GetRenderQualitySettings(world.GetRenderQuality());
   m_SceneRenderer.SetShadowMapSize(quality.shadowMapSize);
   m_SceneRenderer.SetTextureAnisotropy(quality.textureAnisotropy);
   m_SceneRenderer.RequestMaterials(ListScriptMaterials(scene));
   m_SceneRenderer.LoadAssets(scene);
   const UiDrawList& ui = world.GetUi().GetDrawList();
   // Held until the picture is drawn, so that the manager does not let go of them first.
   std::vector<AssetHandle<FontAsset>> fonts;
   std::vector<AssetHandle<TextureAsset>> textures;
   LoadUiAssets(m_Assets, ui, fonts, textures);

   std::optional<SceneView> view;
   if (const Entity active = world.GetCameras().GetActiveCamera(scene); !active.IsNull()) {
      view = CreateSceneView(scene.Get<Camera>(active), scene.Get<WorldTransform>(active).Matrix);
   } else if (camera) {
      view = CreateSceneView(Camera{}, rtm::matrix_identity());
   } else {
      PKZL_LOG_WARN("The scene has no active camera, so the screenshot shows nothing of it. Add an entity with a Camera, or say where to look from.");
   }
   if (view) {
      if (camera) {
         PlaceView(*view, *camera);
      }
      view->autoExposure = &m_AutoExposure;
      // Each picture stands alone, and must not depend on how long ago the last was taken.
      view->isCameraCut = true;
      ApplyRenderQuality(quality, *view);
   }
   m_AutoExposure.Reset();

   const RenderTarget color = m_ColorTexture.GetRenderTarget();
   const RenderTarget depth = m_DepthTexture.GetRenderTarget();
   // Twice if the exposure is to be measured (see the class).
   const int drawCount = view && view->isAutoExposureEnabled ? 2 : 1;
   for (int i = 0; i < drawCount; ++i) {
      m_Device.RunCommands([&](CommandList& commandList) {
         commandList.TransitionTexture(m_ColorTexture, TextureState::Undefined, TextureState::ColorAttachment);
         commandList.TransitionTexture(m_DepthTexture, TextureState::Undefined, TextureState::DepthAttachment);
         if (view) {
            m_SceneRenderer.BeginFrame(scene, commandList, 0);
            m_SceneRenderer.Render(scene, *view, commandList, color, depth);
         } else {
            commandList.BeginRendering({.colorTarget = &color, .clearColor = s_NoCameraColor});
            commandList.EndRendering();
         }
         m_UiRenderer.Render(ui, commandList, color, 0);
         commandList.TransitionTexture(m_ColorTexture, TextureState::ColorAttachment, TextureState::CopySource);
         commandList.CopyTextureToBuffer(m_ColorTexture, {.width = m_Settings.width, .height = m_Settings.height}, m_ReadbackBuffer, m_RowPitch);
      });
   }

   std::vector<std::byte> rows(static_cast<std::size_t>(m_RowPitch) * m_Settings.height);
   m_ReadbackBuffer.Read(rows);

   // Without the padding between rows, and opaque: what the renderer leaves in alpha is not coverage.
   ImageData image{.name = "Screenshot", .width = m_Settings.width, .height = m_Settings.height, .mipCount = 1};
   const std::size_t rowSize = static_cast<std::size_t>(m_Settings.width) * s_BytesPerTexel;
   image.texels.resize(rowSize * m_Settings.height);
   for (uint32_t y = 0; y < m_Settings.height; ++y) {
      std::memcpy(image.texels.data() + y * rowSize, rows.data() + static_cast<std::size_t>(y) * m_RowPitch, rowSize);
   }
   for (std::size_t i = s_BytesPerTexel - 1; i < image.texels.size(); i += s_BytesPerTexel) {
      image.texels[i] = std::byte{255};
   }
   return image;
}


void
ScreenshotRenderer::ReleaseAssets() {
   m_SceneRenderer.ReleaseAssets();
}

}
